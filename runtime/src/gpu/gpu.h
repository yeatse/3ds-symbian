// GPU side of gsp::Gpu: one host thread owns the window, the GLES2 context
// and every GSP command, executed in submission order.
#pragma once

#include <cstdint>

namespace oot3d::gpu {

using std::uint32_t;
using std::uint8_t;

// Raises a GSP interrupt; called on the GPU thread without the kernel lock.
using CompleteFn = void (*)(uint8_t interrupt, bool display);

// A screen's current framebuffer as GSP FramebufferInfo describes it.
struct ScreenSource {
  uint32_t addr = 0;    // guest address, 0 when the screen is not set up
  uint32_t stride = 0;  // bytes per 240-pixel column
  uint32_t format = 0;  // PixelFormat
};

enum PixelFormat : uint32_t {
  kRgba8 = 0,
  kRgb8 = 1,
  kRgb565 = 2,
  kRgb5a1 = 3,
  kRgba4 = 4,
};

// Overlap image loading with GPU setup. Join before running guest code.
void Start();
void WaitReady();

void SetCompletion(CompleteFn complete);

// Queues one 8-word GSP command. Called with the kernel lock held.
void NotifyFlush(uint32_t addr, uint32_t size);
void Submit(const uint32_t* command);

// Queue lock held. A replacement present moves the boundary to the new tail.
struct PresentBoundary {
  bool pending = false;
  uint32_t ahead = 0;

  void Request(uint32_t queued) {
    pending = true;
    ahead = queued;
  }

  bool Ready() const { return pending && !ahead; }

  bool Pop(uint32_t queued) {
    if (!queued || Ready()) return false;
    if (pending) --ahead;
    return true;
  }

  bool Take() {
    if (!Ready()) return false;
    pending = false;
    return true;
  }
};

// Serialized by the HLE kernel lock, including both VBlank and completions.
struct FrameOrder {
  uint32_t submitted = 0, completed = 0, transfers = 0;
  uint32_t submit_tick = 0, complete_tick = 0, transfer_tick = 0;

  void Submit(uint32_t next_tick) {
    ++submitted;
    submit_tick = next_tick;
  }
  void Complete(uint32_t next_tick) {
    ++completed;
    complete_tick = next_tick;
  }
  void Transfer(uint32_t next_tick) {
    ++transfers;
    transfer_tick = next_tick;
  }
  bool BeforeSecond(uint32_t tick, uint32_t previous) const {
    return tick - previous <= 2;
  }
};

// Asks for the screens to be shown at the next opportunity.
void Present(const ScreenSource& top, const ScreenSource& bottom, uint32_t vblank,
             const FrameOrder& order);

// Host pointer for [addr, addr + size) in GPU-visible memory (linear or
// VRAM, guest virtual addresses). Fatal outside it.
uint8_t* GuestPointer(uint32_t addr, uint32_t size);

// Host pointer for a PICA physical address. Fatal outside GPU memory.
uint8_t* RawPhysicalPointer(uint32_t addr, uint32_t size);
uint8_t* PhysicalPointer(uint32_t paddr, uint32_t size);

uint32_t BytesPerPixel(uint32_t format);

// One pixel of a PixelFormat to RGBA bytes.
void DecodePixel(uint32_t format, const uint8_t* pixel, uint8_t* rgba);

// Software transfer engine, GSP command layouts.
void MemoryFill(uint32_t start, uint32_t value, uint32_t end,
                uint32_t control);
void DisplayTransfer(const uint32_t* command);
void TextureCopy(const uint32_t* command);

// Walks a PICA command list. Runs on the GPU thread.
void RunCommandList(uint32_t addr, uint32_t size);

// Logs command list and jump target statistics (diagnostic).
// 1 logs command list statistics; 2 also poisons consumed lists to see which
// bytes the game rewrites before the next submission (diagnostic only).
void EnableCmdStats(int mode);
bool CmdStatsEnabled();
bool PoisonLists();
// cmd_stats=4: log program switches per frame and how many sorting would save.
bool ProgramStats();

// Draws parsed so far, across all lists.
uint32_t ParsedDraws();
uint32_t UntaggedDraws();

// Writes the first list with at least `draws` draws and guest memory under
// E:\oot3d\dump (diagnostic; local, never shared).
void EnableListDump(uint32_t draws, uint32_t after);

}  // namespace oot3d::gpu
