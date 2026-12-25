// APT:U. The application is started and woken the way the 3DS home menu
// does it. Library applets show nothing and return at once, as if confirmed:
// the software keyboard with the default player name, the Mii selector with a
// guest Mii.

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
constexpr uint32_t kMiiSelectorId = 0x402;
constexpr uint32_t kAppletNotFound = 0xC880CFFA;
constexpr uint64_t kSoftwareKeyboardTitle = 0x000400300000D802;  // China
constexpr uint64_t kMiiSelectorTitle = 0x000400300000D902;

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

const char16_t kPlayerName[] = u"Mario";

constexpr uint32_t kMiiConfigSize = 0x104;

// As the CFL library stores a Mii.
struct MiiData {
  uint8_t version = 3;
  uint8_t options = 0;
  uint8_t position = 0x10;
  uint8_t console = 0x30;
  uint32_t system_id[2] = {0x00C8850A, 0xD285B6B3};
  uint32_t mii_id = 0x01000080;  // big endian; the top bit marks a normal Mii
  uint8_t mac[6] = {0x40, 0xF4, 0x07, 0x00, 0x00, 0x01};
  uint16_t pad = 0;
  uint16_t details = 0;
  char16_t name[10] = u"Mario";
  uint8_t height = 0x40, width = 0x40;
  uint8_t face = 0, face_details = 0, hair = 0x21, hair_details = 1;
  uint16_t eyes[2] = {0x4418, 0x0268};
  uint16_t eyebrows[2] = {0x4614, 0x2634};
  uint16_t nose = 0x8112, mouth = 0x1768, mustache = 0x0D00, beard = 0x0029;
  uint16_t glasses = 0x0052, mole = 0x4850;
  char16_t author[10] = u"Mario";
};
static_assert(sizeof(MiiData) == 0x5C);

struct MiiResult {
  uint32_t return_code = 0;  // big endian, as the next two
  uint32_t is_guest = 0x01000000;
  uint32_t guest_index = 0;
  MiiData mii;
  uint8_t pad[2] = {};
  uint8_t crc[2] = {};
  char16_t guest_name[12] = u"Mario";
};
static_assert(sizeof(MiiResult) == 0x84);

uint32_t Crc16(const uint8_t* data, uint32_t size) {
  uint32_t crc = 0;
  for (uint32_t i = 0; i < size; ++i) {
    crc ^= data[i] << 8;
    for (int bit = 0; bit < 8; ++bit) {
      crc = crc & 0x8000 ? crc << 1 ^ 0x1021 : crc << 1;
    }
  }
  return crc & 0xFFFF;
}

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
        cmd[2] = static_cast<uint32_t>(LibraryTitle());
        cmd[3] = static_cast<uint32_t>(LibraryTitle() >> 32);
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
        if (cmd[1] != kSoftwareKeyboardId && cmd[1] != kMiiSelectorId) {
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

  uint64_t LibraryTitle() const {
    return library_ == kMiiSelectorId ? kMiiSelectorTitle
                                      : kSoftwareKeyboardTitle;
  }

  void StartMiiSelector(uint32_t* cmd) {
    if (cmd[2] != kMiiConfigSize) {
      Fatal("unsupported Mii selector request", cmd[2]);
    }
    MiiResult result;
    const uint32_t crc = Crc16(reinterpret_cast<const uint8_t*>(&result.mii),
                               sizeof(result.mii) + sizeof(result.pad));
    result.crc[0] = crc >> 8;
    result.crc[1] = crc & 0xFF;
    RDebug::Printf(GAME_TAG " Mii selector");
    library_ = 0;
    Send(kMiiSelectorId, kSignalWakeupByExit, &result, sizeof(result), nullptr);
    cmd[0] = Header(0x1E, 1, 0);
    cmd[1] = kResultSuccess;
  }

  void StartLibraryApplet(uint32_t* cmd) {
    const uint32_t id = cmd[1], size = cmd[2];
    if (id == kMiiSelectorId && id == library_) {
      StartMiiSelector(cmd);
      return;
    }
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
