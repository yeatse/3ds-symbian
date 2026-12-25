// GPU side of gsp::Gpu: one host thread owns the window, the GLES2 context
// and every GSP command, executed in submission order.
#pragma once

#include <cstdint>

namespace sm3dl::gpu {

// Keeps to the 808's GL limits, so that its shaders come out the same on the
// desktop, and writes every program drawn to the cache file as it goes.
extern bool gCollectPrograms;

using std::uint32_t;
using std::uint8_t;

// Raises a GSP interrupt; called on the GPU thread without the kernel lock.
using CompleteFn = void (*)(uint8_t interrupt);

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

// Y2R driver lifetime, including the player's polling before the first frame.
// Called with the kernel lock held.
void SetVideoActive(bool active);

// config.ini cull_px: besides draws outside the viewport, also skip those
// whose projected box covers fewer top-screen pixels. 0 keeps them.
void ConfigureCull(int pixels);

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

// Asks for the screens to be shown at the next opportunity.
void Present(const ScreenSource& top, const ScreenSource& bottom,
             uint32_t vblank);

// Host pointer for [addr, addr + size) in GPU-visible memory (linear or
// VRAM, guest virtual addresses). Fatal outside it.
uint8_t* GuestPointer(uint32_t addr, uint32_t size);

// Host pointer for a PICA physical address. Fatal outside GPU memory.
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

}  // namespace sm3dl::gpu
