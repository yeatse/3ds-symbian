// hid:USER: the shared memory carries pad and touch samples from host input
// at the 3DS rate. Accelerometer and gyroscope are enabled on request but
// never sampled.

#include "hle/ipc.h"
#include "host_thread.h"
#include "input.h"
#include "runtime.h"

namespace oot3d {

namespace {

constexpr uint32_t kSharedSize = 0x1000;
constexpr TInt kPadUs = 16667;  // 60 Hz polling avoids 234 Hz kernel lock wakeups
constexpr uint32_t kEntries = 8;

// Shared memory layout (3dbrew "HID Shared Memory").
constexpr uint32_t kPad = 0x00;
constexpr uint32_t kPadEntries = kPad + 0x28;  // 0x10 bytes each
constexpr uint32_t kTouch = 0xA8;
constexpr uint32_t kTouchEntries = kTouch + 0x20;  // 8 bytes each

enum Event { kPadOrTouch1, kPadOrTouch2, kAccelerometer, kGyroscope,
             kDebugPad, kEventCount };

class Hid : public Service {
 public:
  Hid() : Service("hid:USER") {}

  void Handle(uint32_t* cmd) override {
    const uint32_t id = cmd[0] >> 16;
    switch (id) {
      case 0x000A:  // GetIPCHandles
        Start();
        cmd[0] = Header(0xA, 1, 7);
        cmd[1] = kResultSuccess;
        cmd[2] = kEventCount << 26;  // copy kEventCount + 1 handles
        cmd[3] = CreateHandle(block_);
        for (int i = 0; i < kEventCount; ++i) {
          cmd[4 + i] = CreateHandle(events_[i]);
        }
        return;
      case 0x0011:  // EnableAccelerometer
      case 0x0012:  // DisableAccelerometer
      case 0x0013:  // EnableGyroscopeLow
      case 0x0014:  // DisableGyroscopeLow
        cmd[0] = Header(id, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0015: {  // GetGyroscopeLowRawToDpsCoefficient
        const float coefficient = 14.375f;
        cmd[0] = Header(0x15, 2, 0);
        cmd[1] = kResultSuccess;
        Mem::Copy(&cmd[2], &coefficient, sizeof coefficient);
        return;
      }
      case 0x0016:  // GetGyroscopeLowCalibrateParam: zero offsets, unit scale
        cmd[0] = Header(0x16, 6, 0);
        cmd[1] = kResultSuccess;
        for (int axis = 0; axis < 3; ++axis) {
          // {s16 zero, s16 positive, s16 negative} per axis
          reinterpret_cast<int16_t*>(&cmd[2])[axis * 3 + 0] = 0;
          reinterpret_cast<int16_t*>(&cmd[2])[axis * 3 + 1] = 6700;
          reinterpret_cast<int16_t*>(&cmd[2])[axis * 3 + 2] = -6700;
        }
        return;
      case 0x0017:  // GetSoundVolume
        cmd[0] = Header(0x17, 2, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = 0x3F;
        return;
      default:
        Unknown(cmd);
    }
  }

 private:
  void Start() {
    if (block_) {
      return;
    }
    block_ = new KMemoryBlock(kSharedSize);
    block_->AddRef();
    for (auto& event : events_) {
      event = new KEvent(KEvent::kOneShot);
      event->AddRef();
    }
    _LIT(KName, "hid-pad");
    StartHostThread(KName, PadThread, this);
  }

  // Called with the kernel lock held; the block may not be mapped yet.
  void Sample() {
    uint8_t* mem = block_->host;
    if (!mem) {
      return;
    }
    const uint64_t ticks = SystemTicks();
    const input::State in = input::Snapshot();
    const uint32_t state = in.buttons | Directions(in.circle_x, in.circle_y);
    pad_index_ = (pad_index_ + 1) % kEntries;
    uint8_t* entry = mem + kPadEntries + 0x10 * pad_index_;
    Write32(entry, state);
    Write32(entry + 4, state & ~pad_state_);
    Write32(entry + 8, pad_state_ & ~state);
    Write32(entry + 12, static_cast<uint16_t>(in.circle_x) |
                            static_cast<uint32_t>(static_cast<uint16_t>(in.circle_y)) << 16);
    pad_state_ = state;
    Write32(mem + kPad + 0x1C, state);
    Write32(mem + kPad + 0x10, pad_index_);
    if (pad_index_ == 0) {
      StampReset(mem + kPad, ticks);
    }
    uint8_t* touch = mem + kTouchEntries + 8 * pad_index_;
    Write32(touch, in.touch ? static_cast<uint32_t>(in.touch_x) | in.touch_y << 16 : 0);
    Write32(touch + 4, in.touch ? 1 : 0);
    Write32(mem + kTouch + 0x10, pad_index_);
    if (pad_index_ == 0) {
      StampReset(mem + kTouch, ticks);
    }
    events_[kPadOrTouch1]->Signal();
    events_[kPadOrTouch2]->Signal();
  }

  // Circle pad direction bits 28-31 (right, left, up, down), with the
  // hardware's 30/60 degree sectors and dead zone.
  static uint32_t Directions(int x, int y) {
    if (x * x + y * y <= 40 * 40) {
      return 0;
    }
    const int ax = x < 0 ? -x : x;
    const int ay = y < 0 ? -y : y;
    uint32_t bits = 0;
    // tan 60 = 1.732, tan 30 = 0.577
    if (x != 0 && ay * 1000 < ax * 1732) {
      bits |= x > 0 ? 1u << 28 : 1u << 29;
    }
    if (y != 0 && (x == 0 || ay * 1000 > ax * 577)) {
      bits |= y > 0 ? 1u << 30 : 1u << 31;
    }
    return bits;
  }

  static void Write32(uint8_t* at, uint32_t value) {
    Mem::Copy(at, &value, sizeof value);
  }

  static void StampReset(uint8_t* section, uint64_t ticks) {
    Mem::Copy(section + 8, section, 8);
    Mem::Copy(section, &ticks, 8);
  }

  static TInt PadThread(TAny* self) {
    auto* hid = static_cast<Hid*>(self);
    for (;;) {
      User::AfterHighRes(kPadUs);
      Lock();
      hid->Sample();
      Unlock();
    }
  }

  KMemoryBlock* block_ = nullptr;
  KEvent* events_[kEventCount] = {};
  uint32_t pad_index_ = kEntries - 1;
  uint32_t pad_state_ = 0;
};

}  // namespace

Service* NewHidService() { return new Hid; }

}  // namespace oot3d
