// APT:U. The application is started and woken the way the 3DS home menu
// does it. The software keyboard is the only library applet: it returns the
// default player name at once, as if confirmed.

#include <e32debug.h>

#include <cstring>

#include "game.h"
#include "hle/ipc.h"
#include "runtime.h"
#include "stack_tls.h"

namespace ctr {

namespace {

constexpr uint32_t kHomeMenuId = 0x101;
constexpr uint32_t kApplicationId = 0x300;
constexpr uint32_t kSoftwareKeyboardId = 0x401;
constexpr uint32_t kAppletNotFound = 0xC880CFFA;
constexpr uint64_t kSoftwareKeyboardTitle = 0x000400300000D802;  // China

enum Signal : uint32_t {
  kSignalWakeup = 0x1,
  kSignalRequest = 0x2,
  kSignalResponse = 0x3,
  kSignalWakeupByExit = 0xA,
};

// SoftwareKeyboardConfig (0x400 bytes, as in Citra/Azahar's swkbd.h).
constexpr uint32_t kSwkbdConfigSize = 0x400;
constexpr uint32_t kSwkbdButtons = 0x04;  // number of buttons minus one
constexpr uint32_t kSwkbdFilters = 0x18;
constexpr uint32_t kSwkbdMaxLength = 0x20;  // u16
constexpr uint32_t kSwkbdReturnCode = 0x138;
constexpr uint32_t kSwkbdTextOffset = 0x144;
constexpr uint32_t kSwkbdTextLength = 0x148;  // u16
constexpr uint32_t kSwkbdFilterCallback = 1u << 5;

const char16_t kPlayerName[] = u"Link";

class Apt : public Service {
 public:
  Apt() : Service("APT:U") {
    lock_ = Keep(new KMutex);
    notification_ = Keep(new KEvent(KEvent::kOneShot));
    parameter_ = Keep(new KEvent(KEvent::kOneShot));
  }

  void Handle(uint32_t* cmd) override {
    switch (cmd[0] >> 16) {
      case 0x0001:  // GetLockHandle(flags)
        cmd[0] = Header(0x1, 3, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = 0;  // applet attributes
        cmd[3] = 0;  // power button state
        cmd[4] = kCopyHandleDesc;
        cmd[5] = CreateHandle(lock_);
        return;
      case 0x0002:  // Initialize(app id, attributes)
        cmd[0] = Header(0x2, 1, 3);
        cmd[1] = kResultSuccess;
        cmd[2] = 1u << 26;  // copy two handles
        cmd[3] = CreateHandle(notification_);
        cmd[4] = CreateHandle(parameter_);
        return;
      case 0x0003:  // Enable(attributes): the home menu sends Wakeup
        Send(kHomeMenuId, kSignalWakeup, nullptr, 0, nullptr);
        cmd[0] = Header(0x3, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0009:  // IsRegistered(app id)
        cmd[2] = cmd[1] == kApplicationId || cmd[1] == kHomeMenuId ||
                 (library_ && cmd[1] == library_);
        cmd[0] = Header(0x9, 2, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0006:  // GetAppletInfo(app id): only an applet still loaded is found
        if (!library_ || cmd[1] != library_) {
          cmd[0] = Header(0x6, 1, 0);
          cmd[1] = kAppletNotFound;
          return;
        }
        cmd[0] = Header(0x6, 7, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = static_cast<uint32_t>(kSoftwareKeyboardTitle);
        cmd[3] = static_cast<uint32_t>(kSoftwareKeyboardTitle >> 32);
        cmd[4] = 0;  // NAND
        cmd[5] = 1;  // registered
        cmd[6] = 1;  // loaded
        cmd[7] = 0;  // attributes
        return;
      case 0x000C:  // SendParameter(src, dst, signal, size, handle, buffer)
        SendParameter(cmd);
        return;
      case 0x0016:  // PreloadLibraryApplet(app id)
      case 0x0018:  // PrepareToStartLibraryApplet(app id)
        if (cmd[1] != kSoftwareKeyboardId) {
          Fatal("unsupported library applet", cmd[1]);
        }
        library_ = cmd[1];
        cmd[0] = Header(cmd[0] >> 16, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0017:  // FinishPreloadingLibraryApplet(app id)
        cmd[0] = Header(0x17, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0040:  // SendCaptureBufferInfo(size, buffer): applets draw nothing
        cmd[0] = Header(0x40, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x001E:  // StartLibraryApplet(app id, size, handle, buffer)
        StartLibraryApplet(cmd);
        return;
      case 0x004B: {  // AppletUtility(id, input size, output size, input)
        // Every utility the game uses gets zeros and applet result 0, as the
        // home menu gives a plain application.
        const uint32_t output_size = cmd[3];
        const uint32_t* receive = IpcBuffer() + 0x40;  // TLS + 0x180
        if ((receive[0] & 0xF) != 2 || (receive[0] >> 14) < output_size) {
          Fatal("AppletUtility without a receive buffer", receive[0]);
        }
        Mem::FillZ(reinterpret_cast<TAny*>(receive[1]), output_size);
        cmd[0] = Header(0x4B, 2, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = 0;  // applet result
        cmd[3] = output_size << 14 | 2;
        cmd[4] = receive[1];
        return;
      }
      case 0x0043:  // NotifyToWait(app id)
        cmd[0] = Header(0x43, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x003E:  // ReplySleepQuery(app id, reply): nothing ever sleeps
        cmd[0] = Header(0x3E, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x004F:  // SetApplicationCpuTimeLimit(1, percent)
        cpu_time_limit_ = cmd[2];
        cmd[0] = Header(0x4F, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0050:  // GetApplicationCpuTimeLimit(1)
        cmd[0] = Header(0x50, 2, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = cpu_time_limit_;
        return;
      case 0x000D:    // ReceiveParameter(app id, size)
      case 0x000E: {  // GlanceParameter(app id, size)
        const uint32_t id = cmd[0] >> 16;
        if (!pending_.present) {
          Fatal("APT parameter requested with none pending", id);
        }
        const uint32_t* receive = IpcBuffer() + 0x40;  // TLS + 0x180
        const uint32_t size = pending_.size < cmd[2] ? pending_.size : cmd[2];
        if (size && ((receive[0] & 0xF) != 2 || (receive[0] >> 14) < size)) {
          Fatal("APT parameter without a receive buffer", receive[0]);
        }
        Mem::Copy(reinterpret_cast<TAny*>(receive[1]), pending_.data, size);
        cmd[0] = Header(id, 4, 4);
        cmd[1] = kResultSuccess;
        cmd[2] = pending_.sender;
        cmd[3] = pending_.signal;
        cmd[4] = size;
        cmd[5] = kMoveHandleDesc;
        cmd[6] = pending_.object ? CreateHandle(pending_.object) : 0;
        cmd[7] = size << 14 | 2;
        cmd[8] = receive[1];
        if (id == 0x000D) {
          if (pending_.object) {
            pending_.object->Release();
          }
          pending_ = {};
        }
        return;
      }
      default:
        Unknown(cmd);
    }
  }

 private:
  struct Parameter {
    bool present = false;
    uint32_t sender = 0;
    uint32_t signal = 0;
    uint32_t size = 0;
    uint8_t data[kSwkbdConfigSize] = {};
    KObject* object = nullptr;  // referenced while pending
  };

  template <typename T>
  static T* Keep(T* object) {
    object->AddRef();
    return object;
  }

  // Queues a parameter for the application and signals its event.
  void Send(uint32_t sender, uint32_t signal, const void* data, uint32_t size,
            KObject* object) {
    if (pending_.present) {
      Fatal("APT parameter sent over a pending one", signal);
    }
    if (size > sizeof(pending_.data)) {
      Fatal("APT parameter too large", size);
    }
    pending_.present = true;
    pending_.sender = sender;
    pending_.signal = signal;
    pending_.size = size;
    if (size) {
      Mem::Copy(pending_.data, data, size);
    }
    pending_.object = object;
    if (object) {
      object->AddRef();
    }
    parameter_->Signal();
  }

  // The only message the application sends an applet is its capture buffer
  // request; the answer is the shared memory the applet would draw into,
  // empty when the application asks for no capture.
  void SendParameter(uint32_t* cmd) {
    const uint32_t dst = cmd[2], signal = cmd[3];
    if (!library_ || dst != library_ || signal != kSignalRequest) {
      RDebug::Printf(GAME_TAG " APT SendParameter src=0x%x dst=0x%x signal=0x%x size=0x%x",
                     cmd[1], dst, signal, cmd[4]);
      Fatal("unsupported APT parameter", signal);
    }
    uint32_t capture_size;
    Mem::Copy(&capture_size, reinterpret_cast<const TAny*>(cmd[8]), 4);
    auto* capture = new KMemoryBlock(capture_size);
    Send(dst, kSignalResponse, nullptr, 0, capture);
    cmd[0] = Header(0xC, 1, 0);
    cmd[1] = kResultSuccess;
  }

  void StartLibraryApplet(uint32_t* cmd) {
    const uint32_t id = cmd[1], size = cmd[2];
    if (id != library_ || size != kSwkbdConfigSize) {
      Fatal("unsupported library applet start", id);
    }
    auto* text = Get<KMemoryBlock>(cmd[4], KType::kMemoryBlock);
    if (!text || !text->host) {
      Fatal("software keyboard without text memory", cmd[4]);
    }
    uint8_t config[kSwkbdConfigSize];
    Mem::Copy(config, reinterpret_cast<const TAny*>(cmd[6]), sizeof(config));
    uint32_t buttons, filters;
    uint16_t max_length;
    std::memcpy(&buttons, config + kSwkbdButtons, 4);
    std::memcpy(&filters, config + kSwkbdFilters, 4);
    std::memcpy(&max_length, config + kSwkbdMaxLength, 2);
    if (filters & kSwkbdFilterCallback) {
      Fatal("software keyboard text callback", filters);
    }
    uint16_t length = sizeof(kPlayerName) / sizeof(kPlayerName[0]) - 1;
    if (max_length && length > max_length) {
      length = max_length;
    }
    if ((length + 1u) * 2 > text->size) {
      Fatal("software keyboard text memory too small", text->size);
    }
    Mem::Copy(text->host, kPlayerName, length * 2);
    Mem::FillZ(text->host + length * 2, 2);
    // The rightmost button confirms: D0Click, D1Click1 or D2Click2.
    static const int32_t kConfirm[] = {0, 2, 5};
    if (buttons > 2) {
      Fatal("software keyboard button layout", buttons);
    }
    const uint32_t zero = 0;
    std::memcpy(config + kSwkbdReturnCode, &kConfirm[buttons], 4);
    std::memcpy(config + kSwkbdTextOffset, &zero, 4);
    std::memcpy(config + kSwkbdTextLength, &length, 2);
    RDebug::Printf(GAME_TAG " software keyboard: buttons=%u max=%u", buttons + 1, max_length);
    library_ = 0;
    Send(id, kSignalWakeupByExit, config, sizeof(config), nullptr);
    cmd[0] = Header(0x1E, 1, 0);
    cmd[1] = kResultSuccess;
  }

  KMutex* lock_;
  KEvent* notification_;
  KEvent* parameter_;
  Parameter pending_;
  uint32_t library_ = 0;  // preloaded or prepared library applet
  uint32_t cpu_time_limit_ = 0;
};

}  // namespace

Service* NewAptService() { return new Apt; }

}  // namespace ctr
