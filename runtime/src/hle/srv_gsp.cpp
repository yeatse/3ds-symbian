// gsp::Gpu as an M2 shell (SPEC M2 task 3): GPU commands are acknowledged
// with the interrupts the game waits for, nothing is drawn. Host threads
// raise VBlank at 60 Hz and, like the real GPU, signal completions only
// after the request that queued the work has returned.

#include <e32debug.h>

#include "hle/ipc.h"
#include "runtime.h"
#include "stack_tls.h"

namespace oot3d {

namespace {

constexpr uint32_t kResultFirstInit = 0x2A07;
constexpr uint32_t kSharedSize = 0x1000;
constexpr uint32_t kQueueSlots = 0x34;
// PDC interrupts stop queuing at this depth and count as missed instead, so
// the others always find a slot.
constexpr uint32_t kPdcQueueLimit = 0x20;
constexpr uint32_t kCommandSlots = 0xF;
constexpr TInt kVBlankUs = 16667;
constexpr TInt kGpuLatencyUs = 500;
constexpr uint32_t kMaxPending = 64;

enum Interrupt : uint8_t {
  kPsc0 = 0,
  kPsc1 = 1,
  kPdc0 = 2,  // VBlank, top screen
  kPdc1 = 3,  // VBlank, bottom screen
  kPpf = 4,
  kP3d = 5,
  kDma = 6,
};

// Shared memory: per registered thread, the interrupt relay queue at
// 0x40 * id and the command queue at 0x800 + 0x200 * id. Relay queue header:
// index, count, error (1 when full), config (bit 0: ignore PDC); then the
// missed PDC0 and PDC1 counters and the slots from +0xC.
uint8_t* RelayQueue(uint8_t* shared, uint32_t id) { return shared + 0x40 * id; }

uint32_t* CommandQueue(uint8_t* shared, uint32_t id) {
  return reinterpret_cast<uint32_t*>(shared + 0x800 + 0x200 * id);
}

// Framebuffer update for a screen at 0x200 + 0x40 * (2 * id + screen):
// byte 0 is the info index, byte 1 the dirty flag the GSP clears on VBlank.
uint8_t* FramebufferUpdate(uint8_t* shared, uint32_t id, uint32_t screen) {
  return shared + 0x200 + 0x40 * (2 * id + screen);
}

class Gsp : public Service {
 public:
  Gsp() : Service("gsp::Gpu") {}

  void Handle(uint32_t* cmd) override {
    const uint32_t id = cmd[0] >> 16;
    switch (id) {
      case 0x0001:  // WriteHWRegs(reg, size, data)
      case 0x0002:  // WriteHWRegsWithMask(reg, size, data, mask)
      case 0x0005:  // SetBufferSwap(screen, info): an immediate swap
      case 0x0008:  // FlushDataCache(addr, size, process)
      case 0x0009:  // InvalidateDataCache(addr, size, process)
      case 0x000B:  // SetLcdForceBlack(flag)
      case 0x0014:  // UnregisterInterruptRelayQueue
      case 0x0016:  // AcquireRight(flags, process)
      case 0x0017:  // ReleaseRight
      case 0x0019:  // SaveVramSysArea
      case 0x001A:  // RestoreVramSysArea
      case 0x001E:  // SetInternalPriorities(a, b)
        if (id == 0x0005) {
          CountSwap(cmd[1]);
        }
        cmd[0] = Header(id, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0004: {  // ReadHWRegs(reg, size): zeros
        const uint32_t size = cmd[2];
        const uint32_t* receive = IpcBuffer() + 0x40;  // TLS + 0x180
        if ((receive[0] & 0xF) != 2 || (receive[0] >> 14) < size) {
          Fatal("ReadHWRegs without a receive buffer", receive[0]);
        }
        Mem::FillZ(reinterpret_cast<TAny*>(receive[1]), size);
        cmd[0] = Header(0x4, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = size << 14 | 2;
        cmd[3] = receive[1];
        return;
      }
      case 0x000C:  // TriggerCmdReqQueue
        RunCommands();
        if (pending_count_) {
          gpu_work_.Signal();
        }
        cmd[0] = Header(0xC, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0013:  // RegisterInterruptRelayQueue(flags, event)
        Register(cmd);
        return;
      case 0x0018:  // ImportDisplayCaptureInfo
        cmd[0] = Header(0x18, 9, 0);
        cmd[1] = kResultSuccess;
        Mem::FillZ(&cmd[2], 8 * sizeof(uint32_t));
        return;
      default:
        Unknown(cmd);
    }
  }

  // Called with the kernel lock held.
  void Raise(uint8_t interrupt) {
    if (!event_ || !block_->host) {
      return;
    }
    uint8_t* queue = RelayQueue(block_->host, 0);
    auto* header = reinterpret_cast<uint32_t*>(queue);
    const bool pdc = interrupt == kPdc0 || interrupt == kPdc1;
    // The guest pops entries with LDREX/STREX on this word.
    for (;;) {
      uint32_t old = __atomic_load_n(header, __ATOMIC_SEQ_CST);
      const uint32_t index = old & 0xFF;
      const uint32_t count = (old >> 8) & 0xFF;
      if (pdc && (old >> 24) & 1) {
        return;
      }
      if (pdc && count >= kPdcQueueLimit) {
        auto* missed = reinterpret_cast<uint32_t*>(
            queue + (interrupt == kPdc0 ? 4 : 8));
        __atomic_add_fetch(missed, 1, __ATOMIC_SEQ_CST);
        return;
      }
      if (count >= kQueueSlots) {
        if (__atomic_compare_exchange_n(header, &old, old | 1u << 16, false,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
          RDebug::Printf("OOT3D gsp interrupt queue full, dropped %u",
                         interrupt);
          return;
        }
        continue;
      }
      queue[0xC + (index + count) % kQueueSlots] = interrupt;
      const uint32_t next = (old & 0xFFFF0000) | (count + 1) << 8 | index;
      if (__atomic_compare_exchange_n(header, &old, next, false,
                                      __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        break;
      }
    }
    event_->Signal();
  }

 private:
  void Register(uint32_t* cmd) {
    if (event_) {
      Fatal("second RegisterInterruptRelayQueue", cmd[3]);
    }
    event_ = Get<KEvent>(cmd[3], KType::kEvent);
    if (!event_) {
      Fatal("RegisterInterruptRelayQueue without an event", cmd[3]);
    }
    event_->AddRef();
    block_ = new KMemoryBlock(kSharedSize);
    block_->AddRef();
    StartThreads();
    cmd[0] = Header(0x13, 2, 2);
    cmd[1] = kResultFirstInit;
    cmd[2] = 0;  // thread index
    cmd[3] = kCopyHandleDesc;
    cmd[4] = CreateHandle(block_);
  }

  void RunCommands() {
    if (!block_ || !block_->host) {
      Fatal("TriggerCmdReqQueue before the shared memory is mapped", 0);
    }
    uint32_t* queue = CommandQueue(block_->host, 0);
    for (;;) {
      uint32_t header = __atomic_load_n(queue, __ATOMIC_SEQ_CST);
      const uint32_t index = header & 0xFF;
      if (((header >> 8) & 0xFF) == 0) {
        return;
      }
      Execute(queue + 8 + 8 * index);
      // Other guest threads keep pushing without the kernel lock.
      uint32_t next;
      do {
        const uint32_t count = (header >> 8) & 0xFF;
        next = (header & 0xFFFF0000) | (count - 1) << 8 |
               (index + 1) % kCommandSlots;
      } while (!__atomic_compare_exchange_n(queue, &header, next, false,
                                            __ATOMIC_SEQ_CST,
                                            __ATOMIC_SEQ_CST));
    }
  }

  void Execute(const uint32_t* command) {
    const uint32_t type = command[0] & 0xFF;
    Mem::Copy(recent_[recent_next_++ % kRecent], command, 0x20);
    if (!(seen_ & (1u << type))) {
      seen_ |= 1u << type;
      RDebug::Printf(
          "OOT3D gsp command %u: 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x", type,
          command[1], command[2], command[3], command[4], command[5]);
    }
    switch (type) {
      case 0:  // RequestDma(src, dst, size)
        Complete(kDma);
        return;
      case 1:  // SubmitGpuCommandList(addr, size, ...)
        ++command_lists_;
        Complete(kP3d);
        return;
      case 2:  // MemoryFill(buf0 start/value/end, buf1 ...)
        if (command[1]) {
          Complete(kPsc0);
        }
        if (command[4]) {
          Complete(kPsc1);
        }
        return;
      case 3:  // DisplayTransfer
      case 4:  // TextureCopy
        Complete(kPpf);
        return;
      case 5:  // FlushCacheRegions
        return;
      default:
        Fatal("unknown GSP command", command[0]);
    }
  }

  void DumpState() {
    const uint8_t* queue = RelayQueue(block_->host, 0);
    RDebug::Printf(
        "OOT3D gsp relay index=%u count=%u error=%u config=%u missed=%u/%u "
        "pending=%u commands=%u",
        queue[0], queue[1], queue[2], queue[3],
        *reinterpret_cast<const uint32_t*>(queue + 4),
        *reinterpret_cast<const uint32_t*>(queue + 8), pending_count_,
        recent_next_);
    const uint32_t start = recent_next_ > kRecent ? recent_next_ - kRecent : 0;
    for (uint32_t i = start; i < recent_next_; ++i) {
      const uint32_t* c = recent_[i % kRecent];
      RDebug::Printf("OOT3D gsp cmd %08x %08x %08x %08x %08x %08x %08x %08x",
                     c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7]);
    }
  }

  // Called with the kernel lock held.
  void Complete(uint8_t interrupt) {
    if (pending_count_ == kMaxPending) {
      Fatal("too many pending GPU completions", interrupt);
    }
    pending_[pending_count_++] = interrupt;
  }

  static TInt GpuThread(TAny* self) {
    auto* gsp = static_cast<Gsp*>(self);
    for (;;) {
      gsp->gpu_work_.Wait();
      User::AfterHighRes(kGpuLatencyUs);
      Lock();
      for (uint32_t i = 0; i < gsp->pending_count_; ++i) {
        gsp->Raise(gsp->pending_[i]);
      }
      gsp->pending_count_ = 0;
      Unlock();
    }
  }

  void CountSwap(uint32_t screen) {
    if (screen != 0) {
      return;
    }
    if (++swaps_ % 60 == 0) {
      RDebug::Printf("OOT3D gsp frames=%u command_lists=%u", swaps_,
                     command_lists_);
    }
  }

  // Called with the kernel lock held.
  void VBlank() {
    for (uint32_t screen = 0; screen < 2; ++screen) {
      uint8_t* update = FramebufferUpdate(block_->host, 0, screen);
      if (block_->host && update[1]) {
        update[1] = 0;
        CountSwap(screen);
      }
    }
    Raise(kPdc0);
    Raise(kPdc1);
    if (++vblanks_ % 300 == 0) {
      RDebug::Printf("OOT3D gsp vblanks=%u frames=%u command_lists=%u",
                     vblanks_, swaps_, command_lists_);
      // Bring-up watchdog: show where every thread is once frames stop.
      if (swaps_ == last_swaps_ && !dumped_) {
        dumped_ = true;
        DumpThreads();
        DumpState();
      } else if (swaps_ != last_swaps_) {
        dumped_ = false;
      }
      last_swaps_ = swaps_;
    }
  }

  static TInt VBlankThread(TAny* self) {
    auto* gsp = static_cast<Gsp*>(self);
    for (;;) {
      User::AfterHighRes(kVBlankUs);
      Lock();
      gsp->VBlank();
      Unlock();
    }
  }

  void StartThreads() {
    if (gpu_work_.CreateLocal(0) != KErrNone) {
      Fatal("GPU work semaphore", 0);
    }
    StartThread(_L("gsp-vblank"), VBlankThread);
    StartThread(_L("gsp-gpu"), GpuThread);
  }

  void StartThread(const TDesC& name, TThreadFunction function) {
    RThread thread;
    if (thread.Create(name, function, 0x2000, nullptr, this) != KErrNone) {
      Fatal("GSP host thread", 0);
    }
    thread.SetPriority(EPriorityMore);
    thread.Resume();
    thread.Close();
  }

  KMemoryBlock* block_ = nullptr;
  RSemaphore gpu_work_;
  uint8_t pending_[kMaxPending] = {};
  uint32_t pending_count_ = 0;
  static constexpr uint32_t kRecent = 16;
  uint32_t recent_[kRecent][8] = {};
  uint32_t recent_next_ = 0;
  KEvent* event_ = nullptr;
  uint32_t seen_ = 0;
  uint32_t swaps_ = 0;
  uint32_t vblanks_ = 0;
  uint32_t last_swaps_ = 0;
  bool dumped_ = false;
  uint32_t command_lists_ = 0;
};

}  // namespace

Service* NewGspService() { return new Gsp; }

}  // namespace oot3d
