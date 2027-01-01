#include "gpu/stages.h"

#include <atomic>

#include <f32file.h>

#include "game.h"
#include "native_heap.h"

namespace ctr::gpu {
namespace {

Stages gStages;
std::atomic<uint32_t> gRequested{0};

TInt ReadAt(RFile& file, TInt at, uint8_t* to, TInt size) {
  TPtr8 data(to, size);
  const TInt err = file.Read(at, data);
  return err ? err : data.Length() == size ? KErrNone : KErrEof;
}

}  // namespace

int LoadStages() {
  RFs fs;
  TInt err = fs.Connect();
  if (err) return err;
  RFile file;
  err = file.Open(fs, WIDE_L(GAME_DIR, "romfs.bin"), EFileRead | EFileShareReadersOnly);
  uint8_t header[Stages::kHeader];
  if (!err) err = ReadAt(file, 0, header, sizeof(header));
  if (!err) {
    const uint32_t size = Stages::TableSize(header);
    if (size > 1024 * 1024) {
      err = KErrCorrupt;
    } else {
      std::vector<uint8_t, NativeAllocator<uint8_t>> table(size);
      err = ReadAt(file, Stages::TableAt(header), table.data(), size);
      if (!err && !gStages.Parse(header, table.data())) err = KErrCorrupt;
    }
  }
  file.Close();
  fs.Close();
  return err;
}

const Stages& GetStages() { return gStages; }

void OnRomFsRead(uint32_t offset) {
  if (gStages.Has(offset)) gRequested.store(offset, std::memory_order_relaxed);
}

uint32_t RequestedStage() { return gRequested.load(std::memory_order_relaxed); }

}  // namespace ctr::gpu
