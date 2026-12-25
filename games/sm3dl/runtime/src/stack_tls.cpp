#include "stack_tls.h"

#include "runtime.h"

namespace sm3dl {

namespace {

RChunk gSlotChunk;
uint32_t gFirstSlot = 0;
TInt gSlotCount = 0;
TUint32 gUsedMask = 0;
RFastLock gSlotLock;

}  // namespace

TInt InitSlots(TInt count) {
  if (count <= 0 || count > 32) {
    return KErrArgument;
  }
  // One extra slot of slack lets the first slot start on a 256KB boundary.
  const TInt size = (count + 1) * static_cast<TInt>(kSlotSize);
  TInt err = gSlotChunk.CreateLocal(size, size);
  if (err != KErrNone) {
    return err;
  }
  err = gSlotLock.CreateLocal();
  if (err != KErrNone) {
    return err;
  }
  const uint32_t base = reinterpret_cast<uint32_t>(gSlotChunk.Base());
  gFirstSlot = (base + kSlotSize - 1) & ~(kSlotSize - 1);
  gSlotCount = count;
  return KErrNone;
}

uint32_t FirstSlot() { return gFirstSlot; }

TInt AllocateSlot(Slot* slot) {
  gSlotLock.Wait();
  TInt index = 0;
  while (index < gSlotCount && (gUsedMask & (1u << index))) {
    ++index;
  }
  if (index == gSlotCount) {
    gSlotLock.Signal();
    return KErrNoMemory;
  }
  gUsedMask |= 1u << index;
  gSlotLock.Signal();
  slot->base = gFirstSlot + index * kSlotSize;
  slot->top = slot->base + kSlotSize - 16;
  Mem::FillZ(reinterpret_cast<TAny*>(slot->base), kTlsSize);
  return KErrNone;
}

void FreeSlot(const Slot& slot) {
  const uint32_t index = (slot.base - gFirstSlot) / kSlotSize;
  gSlotLock.Wait();
  gUsedMask &= ~(1u << index);
  gSlotLock.Signal();
}

}  // namespace sm3dl
