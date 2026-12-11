// APT:U. The application is started and woken the way the 3DS home menu
// does it; there are no other applets.

#include "hle/ipc.h"
#include "runtime.h"
#include "stack_tls.h"

namespace oot3d {

namespace {

constexpr uint32_t kHomeMenuId = 0x101;
constexpr uint32_t kSignalWakeup = 1;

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
        pending_wakeup_ = true;
        parameter_->Signal();
        cmd[0] = Header(0x3, 1, 0);
        cmd[1] = kResultSuccess;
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
        if (!pending_wakeup_) {
          Fatal("APT parameter requested with none pending", id);
        }
        if (id == 0x000D) {
          pending_wakeup_ = false;
        }
        cmd[0] = Header(id, 4, 4);
        cmd[1] = kResultSuccess;
        cmd[2] = kHomeMenuId;
        cmd[3] = kSignalWakeup;
        cmd[4] = 0;  // parameter size
        cmd[5] = kMoveHandleDesc;
        cmd[6] = 0;
        cmd[7] = 2;  // static buffer 0, size 0
        cmd[8] = 0;
        return;
      }
      default:
        Unknown(cmd);
    }
  }

 private:
  template <typename T>
  static T* Keep(T* object) {
    object->AddRef();
    return object;
  }

  KMutex* lock_;
  KEvent* notification_;
  KEvent* parameter_;
  bool pending_wakeup_ = false;
  uint32_t cpu_time_limit_ = 0;
};

}  // namespace

Service* NewAptService() { return new Apt; }

}  // namespace oot3d
