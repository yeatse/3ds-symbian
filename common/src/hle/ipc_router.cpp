#include <e32debug.h>

#include "game.h"
#include "hle/ipc.h"
#include "runtime.h"
#include "stack_tls.h"

namespace ctr {

namespace {

constexpr TInt kMaxServices = 48;
constexpr TInt kMaxSeen = 512;

Service* gServices[kMaxServices];
TInt gServiceCount = 0;
// (service, command id) pairs already logged, so new traffic stands out.
struct Seen {
  const Service* service;
  uint32_t id;
};
Seen gSeen[kMaxSeen];
TInt gSeenCount = 0;

bool SameName(const char* a, const char* b, uint32_t length) {
  for (uint32_t i = 0; i < length; ++i) {
    if (a[i] != b[i]) {
      return false;
    }
    if (!a[i]) {
      return true;
    }
  }
  return b[length] == 0;
}

void LogFirst(const Service* service, const uint32_t* cmd) {
  const uint32_t id = cmd[0] >> 16;
  for (TInt i = 0; i < gSeenCount; ++i) {
    if (gSeen[i].service == service && gSeen[i].id == id) {
      return;
    }
  }
  if (gSeenCount < kMaxSeen) {
    gSeen[gSeenCount++] = {service, id};
  }
  RDebug::Printf(GAME_TAG " IPC %s 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x",
                 service->name(), cmd[0], cmd[1], cmd[2], cmd[3], cmd[4]);
}

}  // namespace

void Service::Unknown(const uint32_t* cmd) {
  const uint32_t words = 1 + ((cmd[0] >> 6) & 0x3F) + (cmd[0] & 0x3F);
  RDebug::Printf(GAME_TAG " unimplemented IPC %s header=0x%08x", name_, cmd[0]);
  for (uint32_t i = 1; i < words && i < 64; ++i) {
    RDebug::Printf(GAME_TAG "   cmd[%u]=0x%08x", i, cmd[i]);
  }
  Fatal("unimplemented IPC command", cmd[0]);
}

void RegisterService(Service* service) {
  if (gServiceCount == kMaxServices) {
    Fatal("too many services", gServiceCount);
  }
  gServices[gServiceCount++] = service;
}

Service* FindService(const char* name, uint32_t length) {
  for (TInt i = 0; i < gServiceCount; ++i) {
    if (SameName(name, gServices[i]->name(), length)) {
      return gServices[i];
    }
  }
  return nullptr;
}

void ConnectToPort(uint32_t* r) {
  const char* name = reinterpret_cast<const char*>(r[1]);
  Service* service = FindService(name, 12);
  if (!service) {
    RDebug::Printf(GAME_TAG " ConnectToPort unknown port %s", name);
    Fatal("unknown port", r[1]);
  }
  const uint32_t handle = CreateHandle(new KSession(service));
  r[0] = handle ? kResultSuccess : 0xD8600413;
  r[1] = handle;
}

void SendSyncRequest(uint32_t* r) {
  KSession* session = Get<KSession>(r[0], KType::kSession);
  if (!session) {
    Fatal("SendSyncRequest on a non-session handle", r[0]);
  }
  uint32_t* cmd = IpcBuffer();
  LogFirst(session->service, cmd);
  session->service->Handle(cmd);
  r[0] = kResultSuccess;
}

}  // namespace ctr
