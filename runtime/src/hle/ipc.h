// HLE services reached through svcConnectToPort / svcSendSyncRequest. A
// request is the command buffer at TLS + 0x80; handlers rewrite it in place
// with the reply. Handlers run with the kernel lock held.
#pragma once

#include <cstdint>

#include "hle/kernel.h"

namespace oot3d {

void DumpDspProgress();
uint32_t DspMixCount();

inline constexpr uint32_t kResultNotFound = 0xD8E06406;

inline constexpr uint32_t Header(uint32_t id, uint32_t normal,
                                 uint32_t translate) {
  return id << 16 | normal << 6 | translate;
}

inline constexpr uint32_t kCopyHandleDesc = 0x00000000;  // one handle
inline constexpr uint32_t kMoveHandleDesc = 0x00000010;

class Service {
 public:
  explicit Service(const char* name) : name_(name) {}

  virtual ~Service() = default;

  const char* name() const { return name_; }

  virtual void Handle(uint32_t* cmd) = 0;

 protected:
  // An unknown command stops the process with the request.
  [[noreturn]] void Unknown(const uint32_t* cmd);

 private:
  const char* name_;
};

class KSession : public KObject {
 public:
  explicit KSession(Service* service)
      : KObject(KType::kSession), service(service) {}

  Service* service;
};

// A session that owns its service, such as one open file.
class KOwningSession : public KSession {
 public:
  using KSession::KSession;
  ~KOwningSession() override { delete service; }
};

// Looks a service up by its 3DS name ("fs:USER", ...).
Service* FindService(const char* name, uint32_t length);

void ConnectToPort(uint32_t* r);

void SendSyncRequest(uint32_t* r);

// Defined by each service module; RegisterServices() lists them all.
void RegisterService(Service* service);

void RegisterServices();

}  // namespace oot3d
