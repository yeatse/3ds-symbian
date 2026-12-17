// gsp::Gpu: shared memory, interrupt relay and the command queue. GX
// commands run on the GPU thread (gpu/gpu.h), which raises their completion
// interrupts; a host thread raises VBlank at 60 Hz.

#include <e32debug.h>

#include "gpu/gpu.h"
#include "gpu/perf_stats.h"
#include "hle/ipc.h"
#include "host_thread.h"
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
// A frame that just misses its VBlank would otherwise wait a whole extra one.
constexpr TInt kLateVBlankUs = 3000;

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

class Gsp;
Gsp* gGsp = nullptr;
void CompleteOnGpu(uint8_t interrupt);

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
        if (id == 0x0008 || id == 0x0009) {
          gpu::NotifyFlush(cmd[1], cmd[2]);
        }
        if (id == 0x0005) {
          SetScreen(cmd[1], &cmd[2]);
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
    gGsp = this;
    gpu::SetCompletion(CompleteOnGpu);
    StartHostThread(_L("gsp-vblank"), VBlankThread, this);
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
    __builtin_memcpy(recent_[recent_next_++ % kRecent], command, 0x20);
    if (!(seen_ & (1u << type))) {
      seen_ |= 1u << type;
      RDebug::Printf(
          "OOT3D gsp command %u: 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x", type,
          command[1], command[2], command[3], command[4], command[5]);
    }
    switch (type) {
      case 1:  // SubmitGpuCommandList
        ++command_lists_;
        [[fallthrough]];
      case 0:  // RequestDma
      case 2:  // MemoryFill
      case 3:  // DisplayTransfer
      case 4:  // TextureCopy
        gpu::Submit(command);
        return;
      case 5:  // FlushCacheRegions
        for (int i = 1; i <= 5; i += 2) {
          gpu::NotifyFlush(command[i], command[i + 1]);
        }
        return;
      default:
        Fatal("unknown GSP command", command[0]);
    }
  }

  void DumpState() {
    const uint8_t* queue = RelayQueue(block_->host, 0);
    RDebug::Printf(
        "OOT3D gsp relay index=%u count=%u error=%u config=%u missed=%u/%u "
        "commands=%u",
        queue[0], queue[1], queue[2], queue[3],
        *reinterpret_cast<const uint32_t*>(queue + 4),
        *reinterpret_cast<const uint32_t*>(queue + 8), recent_next_);
    const uint32_t start = recent_next_ > kRecent ? recent_next_ - kRecent : 0;
    for (uint32_t i = start; i < recent_next_; ++i) {
      const uint32_t* c = recent_[i % kRecent];
      RDebug::Printf("OOT3D gsp cmd %08x %08x %08x %08x %08x %08x %08x %08x",
                     c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7]);
    }
  }

  // info: active_fb, left, right, stride, format, shown_fb. active_fb picks the
  // register set the addresses go to, shown_fb the set the LCD scans (as in
  // Azahar). The right-eye address is unused: the bottom screen leaves it 0.
  void SetScreen(uint32_t screen, const uint32_t* info) {
    if (screen > 1) {
      Fatal("framebuffer update for an unknown screen", screen);
    }
    left_[screen][info[0] & 1] = info[1];
    gpu::ScreenSource& source = screens_[screen];
    source.addr = left_[screen][info[5] & 1];
    source.stride = info[3];
    source.format = info[4] & 7;
    screens_dirty_ = true;
    if (screen == 0) {
      ++swaps_;
      latched_ = vblanks_;
      lists_at_latch_ = command_lists_;
    }
  }

  // Called with the kernel lock held.
  void VBlank() {
    for (uint32_t screen = 0; block_->host && screen < 2; ++screen) {
      uint8_t* update = FramebufferUpdate(block_->host, 0, screen);
      if (update[1]) {
        const auto* info =
            reinterpret_cast<const uint32_t*>(update + 4 + 0x1C * (update[0] & 1));
        SetScreen(screen, info);
        update[1] = 0;
      }
    }
    if (screens_dirty_) {
      screens_dirty_ = false;
      gpu::Present(screens_[0], screens_[1], vblanks_);
    }
    Raise(kPdc0);
    Raise(kPdc1);
    if (++vblanks_ % 300 == 0) {
      RDebug::Printf("OOT3D gsp vblanks=%u frames=%u command_lists=%u",
                     vblanks_, swaps_, command_lists_);
      DumpDspProgress();
      // Show where every thread is once frames stop.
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

  // A 30 FPS frame latches on the second VBlank after the previous one. Worth
  // holding that VBlank back when the frame has no new image yet but has
  // already submitted its main command lists. Called with the lock held.
  bool FrameAlmostDone() const {
    if (!block_ || !block_->host || vblanks_ - latched_ != 2) return false;
    if (FramebufferUpdate(block_->host, 0, 0)[1]) return false;
    return command_lists_ - lists_at_latch_ >= 2;
  }

 public:
  // Called on every guest SVC with the lock held. The guest writes the swap
  // flag to shared memory without a call, but its next SVC follows within
  // microseconds.
  void CheckHeldFrame() {
    if (FramebufferUpdate(block_->host, 0, 0)[1]) {
      gGspHolding = false;
      TRequestStatus* status = &frame_done_;
      vblank_thread_.RequestComplete(status, KErrNone);
    }
  }

 private:
  // Holds the VBlank until the frame is in or kLateVBlankUs pass, on the
  // VBlank thread. Called and returns with the lock held. Returns the delay
  // when the frame came in, else -1.
  TInt HoldForFrame(RTimer& timer) {
    TTime start;
    start.UniversalTime();
    TRequestStatus timeout;
    frame_done_ = KRequestPending;
    gGspHolding = true;
    timer.HighRes(timeout, kLateVBlankUs);
    Unlock();
    User::WaitForRequest(timeout, frame_done_);
    Lock();
    // With the flag clear frame_done_ cannot complete any more. Cancel
    // completes the timer, so each completion signalled the thread once and
    // the wait above took one signal: take the other.
    gGspHolding = false;
    if (timeout == KRequestPending) {
      timer.Cancel();
    }
    if (frame_done_ != KRequestPending) {
      User::WaitForAnyRequest();
    }
    TTime now;
    now.UniversalTime();
    return FrameAlmostDone() ? -1 : static_cast<TInt>(now.MicroSecondsFrom(start).Int64());
  }

  static TInt VBlankThread(TAny* self) {
    auto* gsp = static_cast<Gsp*>(self);
    if (gsp->vblank_thread_.Open(RThread().Id(), EOwnerProcess) != KErrNone) {
      Fatal("GSP VBlank thread handle", 0);
    }
    RTimer timer;
    if (timer.CreateLocal() != KErrNone) {
      Fatal("GSP VBlank timer", 0);
    }
    TTime next;
    next.UniversalTime();
    const TTimeIntervalMicroSeconds interval(kVBlankUs);
    for (;;) {
      next += interval;
      TTime now;
      now.UniversalTime();
      const TInt64 remaining = next.MicroSecondsFrom(now).Int64();
      if (remaining > 0) {
        User::AfterHighRes(static_cast<TInt>(remaining));
      } else if (remaining < -2 * kVBlankUs) {
        next = now;
      }
      Lock();
      TInt delay = -1;
      if (gsp->FrameAlmostDone()) {
        delay = gsp->HoldForFrame(timer);
        // Later VBlanks keep their spacing from this one.
        if (delay >= 0) next.UniversalTime();
      }
      gsp->VBlank();
      Unlock();
      if (delay >= 0) gpu::PerfRecordLateVBlank(static_cast<uint32_t>(delay));
    }
  }

  KMemoryBlock* block_ = nullptr;
  gpu::ScreenSource screens_[2];
  uint32_t left_[2][2] = {};  // [screen][register set]
  bool screens_dirty_ = false;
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
  RThread vblank_thread_;
  TRequestStatus frame_done_;
  uint32_t latched_ = 0;         // vblanks_ when the top screen last changed
  uint32_t lists_at_latch_ = 0;  // command_lists_ at that point
};

void CompleteOnGpu(uint8_t interrupt) {
  Lock();
  gGsp->Raise(interrupt);
  Unlock();
}

}  // namespace

Service* NewGspService() { return new Gsp; }

bool gGspHolding = false;

void CheckHeldFrame() { gGsp->CheckHeldFrame(); }

}  // namespace oot3d
