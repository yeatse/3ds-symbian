// cecd:u (StreetPass) on a console where no title has a message box: lookups
// find nothing, writes are dropped and no event ever fires.

#include <e32debug.h>

#include "game.h"
#include "hle/ipc.h"
#include "runtime.h"

namespace ctr {

namespace {

constexpr uint32_t kNoData = 0xC8810BEF;  // CEC, not found

class Cecd : public Service {
 public:
  Cecd() : Service("cecd:u") {
    change_state_ = new KEvent(KEvent::kOneShot);
    change_state_->AddRef();
  }

  void Handle(uint32_t* cmd) override {
    const uint32_t id = cmd[0] >> 16;
    const uint32_t normal = (cmd[0] >> 6) & 0x3F;
    switch (id) {
      case 0x0001:  // Open(program id, path type, mode, pid)
        RDebug::Printf(GAME_TAG " cecd Open path=%u mode=0x%x", cmd[2], cmd[3]);
        cmd[0] = Header(id, 2, 0);
        cmd[1] = kNoData;
        cmd[2] = 0;  // size
        return;
      case 0x0003:  // ReadMessage(..., message id, output)
        Return(cmd, normal, 2, kNoData, true);
        return;
      case 0x0012:  // OpenAndRead(size, program id, path type, mode, pid, output)
        RDebug::Printf(GAME_TAG " cecd OpenAndRead path=%u mode=0x%x", cmd[3],
                       cmd[4]);
        Return(cmd, normal + 2, 1, kNoData, true);
        return;
      case 0x0011:  // OpenAndWrite(size, program id, path type, mode, pid, input)
        RDebug::Printf(GAME_TAG " cecd OpenAndWrite path=%u mode=0x%x", cmd[3],
                       cmd[4]);
        Return(cmd, normal + 2, 1, kResultSuccess, false);
        return;
      case 0x0007:  // WriteMessageWithHMAC(..., message, key, message id)
        Return(cmd, normal, 3, kResultSuccess, false);
        return;
      case 0x0008:  // Delete(..., message id)
        Return(cmd, normal, 1, kNoData, false);
        return;
      case 0x0009:  // SetData(program id, size, option, input)
        Return(cmd, normal, 1, kResultSuccess, false);
        return;
      case 0x000B:  // Start(command)
      case 0x000C:  // Stop(command)
        cmd[0] = Header(id, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x000E:  // GetCecdState
        cmd[0] = Header(id, 2, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = 1;  // idle
        return;
      case 0x0010:  // GetChangeStateEventHandle
        cmd[0] = Header(id, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = kCopyHandleDesc;
        cmd[3] = CreateHandle(change_state_);
        return;
      default:
        Unknown(cmd);
    }
  }

 private:
  // Replies with `result`, an optional zero byte count and the request's
  // `buffers` mapped-buffer descriptors, which start after `skip` words.
  static void Return(uint32_t* cmd, uint32_t skip, uint32_t buffers,
                     uint32_t result, bool count) {
    const uint32_t normal = count ? 2 : 1;
    uint32_t descriptors[6];
    for (uint32_t i = 0; i < buffers * 2; ++i) {
      descriptors[i] = cmd[1 + skip + i];
    }
    cmd[0] = Header(cmd[0] >> 16, normal, buffers * 2);
    cmd[1] = result;
    cmd[2] = 0;
    for (uint32_t i = 0; i < buffers * 2; ++i) {
      cmd[1 + normal + i] = descriptors[i];
    }
  }

  KEvent* change_state_;
};

}  // namespace

Service* NewCecdService() { return new Cecd; }

}  // namespace ctr
