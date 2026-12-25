// srv: and the small system services.

#include <e32debug.h>

#include <cstdio>
#include <initializer_list>

#include "game.h"
#include "hle/ipc.h"
#include "runtime.h"

namespace ctr {

namespace {

class Srv : public Service {
 public:
  Srv() : Service("srv:") {}

  void Handle(uint32_t* cmd) override {
    switch (cmd[0] >> 16) {
      case 0x0001:  // RegisterClient
        cmd[0] = Header(0x1, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0002: {  // EnableNotification: semaphore for notifications
        if (!notification_) {
          notification_ = new KEvent(KEvent::kOneShot);
          notification_->AddRef();
        }
        cmd[0] = Header(0x2, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = kCopyHandleDesc;
        cmd[3] = CreateHandle(notification_);
        return;
      }
      case 0x0005: {  // GetServiceHandle(name[8], length, flags)
        const char* name = reinterpret_cast<const char*>(&cmd[1]);
        const uint32_t length = cmd[3];
        Service* service = length <= 8 ? FindService(name, length) : nullptr;
        if (!service) {
          char text[9] = {};
          Mem::Copy(text, name, length <= 8 ? length : 8);
          RDebug::Printf(GAME_TAG " srv: GetServiceHandle unknown service %s",
                         text);
          char reason[48];
          std::snprintf(reason, sizeof(reason), "unknown service %s", text);
          Fatal(reason, length);
        }
        RDebug::Printf(GAME_TAG " srv: GetServiceHandle %s", service->name());
        cmd[0] = Header(0x5, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = kMoveHandleDesc;
        cmd[3] = CreateHandle(new KSession(service));
        return;
      }
      default:
        Unknown(cmd);
    }
  }

 private:
  KEvent* notification_ = nullptr;
};

// Services whose listed commands only report success, e.g. daemon control
// the runtime has no counterpart for. Anything unlisted still stops.
class ResultOnly : public Service {
 public:
  ResultOnly(const char* name, std::initializer_list<uint32_t> ids)
      : Service(name) {
    for (uint32_t id : ids) {
      if (count_ == kMaxIds) {
        Fatal("ResultOnly id list too long", id);
      }
      ids_[count_++] = id;
    }
  }

  void Handle(uint32_t* cmd) override {
    const uint32_t id = cmd[0] >> 16;
    for (TInt i = 0; i < count_; ++i) {
      if (ids_[i] == id) {
        cmd[0] = Header(id, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      }
    }
    Unknown(cmd);
  }

 private:
  static constexpr TInt kMaxIds = 16;
  uint32_t ids_[kMaxIds];
  TInt count_ = 0;
};

// err:f, where the SDK reports a fatal result before it gives up.
class ErrF : public Service {
 public:
  ErrF() : Service("err:f") {}

  void Handle(uint32_t* cmd) override {
    if (cmd[0] >> 16 != 1) Unknown(cmd);
    // Throw({type, revision, result, pc, process, title...})
    RDebug::Printf(GAME_TAG " err:f type=%u result=0x%08x pc=0x%08x (orig 0x%08x)",
                   cmd[1] & 0xFF, cmd[2], cmd[3], HostToOrig(cmd[3]));
    Fatal("the game reported a fatal error", cmd[2]);
  }
};

}  // namespace

Service* NewAptService();
Service* NewFsService();
Service* NewGspService();
Service* NewDspService();
Service* NewCfgService();
Service* NewHidService();
Service* NewY2rService();
Service* NewMicService();
Service* NewCecdService();

void RegisterServices() {
  RegisterService(new Srv);
  RegisterService(NewAptService());
  RegisterService(NewFsService());
  RegisterService(NewGspService());
  RegisterService(NewDspService());
  RegisterService(NewCfgService());
  RegisterService(NewHidService());
  RegisterService(NewY2rService());
  RegisterService(new ErrF);
  RegisterService(NewMicService());
  RegisterService(NewCecdService());
  // Enter/LeaveExclusiveState, Suspend/ResumeDaemons, Suspend/ResumeScheduler,
  // OverrideDefaultDaemons.
  RegisterService(new ResultOnly("ndm:u", {0x1, 0x2, 0x6, 0x7, 0x8, 0x9, 0x14}));
}

}  // namespace ctr
