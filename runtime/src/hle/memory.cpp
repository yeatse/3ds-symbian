// svcControlMemory (SPEC 2.1): the application heap and the linear heap are
// each one growable chunk, so successive allocations stay contiguous the way
// the guest's allocators expect. The guest gets real host addresses.

#include "hle/memory.h"

#include <e32debug.h>

#include "hle/kernel.h"
#include "runtime.h"

namespace oot3d {

namespace {

constexpr uint32_t kHeapBase = 0x08000000;  // original application heap
constexpr TInt kHeapMax = 128 << 20;
constexpr TInt kLinearMax = 96 << 20;
constexpr uint32_t kPage = 0x1000;

struct Region {
  RChunk chunk;
  TInt max = 0;

  TInt Init(TInt max_size) {
    max = max_size;
    return chunk.CreateLocal(0, max_size);
  }

  uint32_t Base() { return reinterpret_cast<uint32_t>(chunk.Base()); }

  TInt Size() { return chunk.Size(); }
};

Region gHeap;
Region gLinear;

enum MemOp : uint32_t {
  kOpFree = 1,
  kOpAlloc = 3,
  kOpMask = 0xFF,
  kOpLinear = 0x10000,
};

uint32_t Grow(Region& region, uint32_t offset, uint32_t size, uint32_t* out) {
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
}

uint32_t LinearBase() { return gLinear.Base(); }

uint32_t HeapBase() { return gHeap.Base(); }

uint32_t CommittedMemory() {
  return static_cast<uint32_t>(gHeap.Size() + gLinear.Size());
}

void ControlMemory(uint32_t* r) {
  const uint32_t op = r[0];
  const uint32_t addr0 = r[1];
  const uint32_t size = r[3];
  RDebug::Printf("OOT3D ControlMemory op=0x%x addr0=0x%08x addr1=0x%08x "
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
  RDebug::Printf("OOT3D ControlMemory -> result=0x%08x addr=0x%08x", result,
                 out);
  r[0] = result;
  r[1] = out;
}

}  // namespace oot3d
