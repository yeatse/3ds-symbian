// svcControlMemory: the application heap and the linear heap are
// each one growable chunk, so successive allocations stay contiguous the way
// the guest's allocators expect. The guest gets real host addresses.

#include "game.h"
#include "hle/memory.h"

#include <e32debug.h>

#include "hle/kernel.h"
#include "patch_format.h"
#include "runtime.h"

namespace ctr {

namespace {

constexpr uint32_t kHeapBase = 0x08000000;  // original application heap
constexpr TInt kHeapMax = 128 << 20;
constexpr TInt kLinearMax = 128 << 20;  // the whole 3DS linear range
constexpr uint32_t kPage = 0x1000;
// Reservations for the SDK address regions whose base the loader patches;
// pages are committed when a memory block is mapped there. VRAM is committed
// whole.
constexpr TInt kWindowSize[REGION_COUNT] = {0, 0x04000000, 0x02000000,
                                            0x00600000, 0};

struct Arena {
  RChunk chunk;
  TInt max = 0;

  TInt Init(TInt max_size) {
    max = max_size;
    return chunk.CreateLocal(0, max_size);
  }

  uint32_t Base() { return reinterpret_cast<uint32_t>(chunk.Base()); }

  TInt Size() { return chunk.Size(); }
};

Arena gHeap;
Arena gLinear;
RChunk gWindow[REGION_COUNT];

enum MemOp : uint32_t {
  kOpFree = 1,
  kOpAlloc = 3,
  kOpMask = 0xFF,
  kOpLinear = 0x10000,
};

uint32_t Grow(Arena& region, uint32_t offset, uint32_t size, uint32_t* out) {
  const TInt end = static_cast<TInt>(offset + size);
  if (offset != static_cast<uint32_t>(region.Size()) || end > region.max) {
    return 0xE0E01BF5;  // invalid address
  }
  const TInt err = region.chunk.Adjust(end);
  if (err != KErrNone) {
    Fatal("ControlMemory commit", static_cast<uint32_t>(err));
  }
  Mem::FillZ(region.chunk.Base() + offset, size);
  *out = region.Base() + offset;
  return kResultSuccess;
}

}  // namespace

void InitMemory() {
  if (gHeap.Init(kHeapMax) != KErrNone ||
      gLinear.Init(kLinearMax) != KErrNone) {
    Fatal("reserve heap chunks", 0);
  }
  for (TInt i = 0; i < REGION_COUNT; ++i) {
    if (kWindowSize[i] &&
        gWindow[i].CreateDisconnectedLocal(0, 0, kWindowSize[i]) != KErrNone) {
      Fatal("reserve region window", i);
    }
  }
  CommitWindow(RegionBase(REGION_VRAM), kWindowSize[REGION_VRAM]);
}

uint32_t RegionBase(TInt region) {
  if (region == REGION_APP_HEAP) {
    return gHeap.Base();
  }
  if (region == REGION_LINEAR) {
    return gLinear.Base();
  }
  if (region < 0 || region >= REGION_COUNT) {
    Fatal("unknown region", region);
  }
  return reinterpret_cast<uint32_t>(gWindow[region].Base());
}

void CommitWindow(uint32_t addr, uint32_t size) {
  for (TInt i = 0; i < REGION_COUNT; ++i) {
    if (!kWindowSize[i]) {
      continue;
    }
    const uint32_t base = reinterpret_cast<uint32_t>(gWindow[i].Base());
    if (addr < base || addr - base >= static_cast<uint32_t>(kWindowSize[i])) {
      continue;
    }
    const uint32_t offset = addr - base;
    if (offset % kPage || size % kPage || size > kWindowSize[i] - offset) {
      Fatal("unaligned window commit", addr);
    }
    const TInt err = gWindow[i].Commit(offset, size);
    if (err != KErrNone) {
      RDebug::Printf(GAME_TAG " window commit addr=0x%08x size=0x%x err=%d", addr,
                     size, err);
      Fatal("window commit", addr);
    }
    Mem::FillZ(reinterpret_cast<TAny*>(addr), size);
    return;
  }
  Fatal("address outside every region window", addr);
}

uint32_t LinearBase() { return gLinear.Base(); }

bool InCommittedHeap(uint32_t addr, uint32_t size, bool linear_only) {
  const auto inside = [&](Arena& arena) {
    const auto base = arena.Base();
    const auto bytes = static_cast<uint32_t>(arena.Size());
    return addr >= base && size <= bytes && addr - base <= bytes - size;
  };
  return inside(gLinear) || (!linear_only && inside(gHeap));
}

uint32_t CommittedMemory() {
  return static_cast<uint32_t>(gHeap.Size() + gLinear.Size());
}

void ControlMemory(uint32_t* r) {
  const uint32_t op = r[0];
  const uint32_t addr0 = r[1];
  const uint32_t size = r[3];
  RDebug::Printf(GAME_TAG " ControlMemory op=0x%x addr0=0x%08x addr1=0x%08x "
                 "size=0x%x perm=%u",
                 op, addr0, r[2], size, r[4]);
  if (size % kPage) {
    Fatal("ControlMemory unaligned size", size);
  }
  uint32_t out = 0;
  uint32_t result = 0;
  Lock();
  switch (op & (kOpMask | kOpLinear)) {
    case kOpAlloc | kOpLinear:
      result = Grow(gLinear, gLinear.Size(), size, &out);
      break;
    case kOpAlloc:
      if (addr0 >= kHeapBase && addr0 < kHeapBase + kHeapMax) {
        result = Grow(gHeap, addr0 - kHeapBase, size, &out);
      } else {
        Unlock();
        Fatal("ControlMemory alloc outside the heap", addr0);
      }
      break;
    default:
      Unlock();
      Fatal("ControlMemory op", op);
  }
  Unlock();
  RDebug::Printf(GAME_TAG " ControlMemory -> result=0x%08x addr=0x%08x", result,
                 out);
  r[0] = result;
  r[1] = out;
}

}  // namespace ctr
