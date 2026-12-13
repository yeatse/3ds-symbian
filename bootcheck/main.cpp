#include <e32std.h>
#include <e32hal.h>
#include <f32file.h>

TInt RunCombined();
TInt RunAudio();
TInt RunPhoneTests(RChunk& code);

namespace {
RFs fs;
RFile logFile;
RMutex logLock;

TInt Record(const TDesC8& step, TInt result) {
  TBuf8<96> line;
  line.Copy(step);
  line.Append(_L8(" "));
  line.AppendNum(result);
  line.Append(_L8("\r\n"));
  logLock.Wait();
  TInt error = logFile.Write(line);
  if (!error) {
    error = logFile.Flush();
  }
  logLock.Signal();
  return error ? error : result;
}

TInt CheckFile(const TDesC& path, const TDesC8& label, TInt expected) {
  TEntry entry;
  TInt error = fs.Entry(path, entry);
  if (!error && (entry.IsDir() || entry.iSize != expected)) {
    error = KErrCorrupt;
  }
  return Record(label, error);
}

TInt CheckRam(TInt needed) {
  TMemoryInfoV1Buf info;
  TInt err = UserHal::MemoryInfo(info);
  if (err) {
    return Record(_L8("memory_info"), err);
  }
  const TInt available = info().iFreeRamInBytes;
  TBuf8<48> label(_L8("free_bytes="));
  label.AppendNum(available);
  err = Record(label, 0);
  // Keep 48 MiB available to the system during the probe.
  if (!err && needed && available < needed + (48 << 20)) {
    return Record(_L8("SKIP_low_ram"), KErrNoMemory);
  }
  return err;
}

TInt Grow(RChunk& chunk, TInt size, const TDesC8& name) {
  TBuf8<48> step(name);
  step.Append(_L8("_begin"));
  TInt err = Record(step, 0);
  if (!err) {
    err = Record(name, chunk.Adjust(size));
  }
  if (!err) {
    Mem::FillZ(chunk.Base(), size);
    step.Copy(name);
    step.Append(_L8("_zero"));
    err = Record(step, 0);
  }
  return err;
}

TInt Pages(RChunk& chunk, TInt size, TUint32 tag, bool write) {
  if (chunk.Size() != size) {
    return KErrCorrupt;
  }
  for (TInt offset = 0; offset < size; offset += 4096) {
    auto* word = reinterpret_cast<volatile TUint32*>(chunk.Base() + offset);
    const TUint32 expected = tag + offset;
    if (write) {
      *word = expected;
    }
    if (*word != expected) {
      return KErrCorrupt;
    }
  }
  return KErrNone;
}

TInt Run() {
  TInt err = Record(_L8("start"), 0);
  if (err) {
    return err;
  }
  err = CheckFile(_L("E:\\oot3d\\code.bin"), _L8("code.bin"), 4624384);
  if (err) {
    return err;
  }
  err = CheckFile(_L("E:\\oot3d\\romfs.bin"), _L8("romfs.bin"), 455483392);
  if (err) {
    return err;
  }
  err = CheckFile(_L("E:\\oot3d\\oot3d.patch"), _L8("patch"), 3260);
  if (err) {
    return err;
  }
  err = CheckFile(_L("E:\\oot3d\\oot3d.reloc"), _L8("reloc"), 413324);
  if (err) {
    return err;
  }

  // Match the runtime's initial reservations without starting any worker threads.
  RChunk chunks[8];
  err = Record(_L8("before_slots"), 0);
  if (!err) {
    err = Record(_L8("slots"), chunks[0].CreateLocal(17 << 18, 17 << 18));
  }
  if (!err) {
    err = Record(_L8("shared"), chunks[1].CreateLocal(8192, 8192));
  }
  if (!err) {
    err = Record(_L8("heap_reserve"), chunks[2].CreateLocal(0, 128 << 20));
  }
  if (!err) {
    err = Record(_L8("linear_reserve"), chunks[3].CreateLocal(0, 128 << 20));
  }
  if (!err) {
    err = Record(_L8("window64"),
                 chunks[4].CreateDisconnectedLocal(0, 0, 64 << 20));
  }
  if (!err) {
    err = Record(_L8("window32"),
                 chunks[5].CreateDisconnectedLocal(0, 0, 32 << 20));
  }
  if (!err) {
    err = Record(_L8("window6"),
                 chunks[6].CreateDisconnectedLocal(0, 0, 6 << 20));
  }
  if (!err) {
    err = Record(_L8("vram_commit"), chunks[6].Commit(0, 6 << 20));
  }
  if (!err) {
    Mem::FillZ(chunks[6].Base(), 6 << 20);
    err = Record(_L8("vram_zero"), 0);
  }
  if (!err) {
    err = CheckRam(70 << 20);
  }
  // Match the image and trampoline reservation using only synthetic data.
  constexpr TInt codeSize = 0x5CE000 - 0x100000 + 0x40000;
  auto& code = chunks[7];
  if (!err) {
    err = Record(_L8("code_begin"), 0);
  }
  if (!err) {
    err = Record(_L8("code_alloc"), code.CreateLocalCode(codeSize, codeSize));
  }
  if (!err) {
    Mem::FillZ(code.Base(), codeSize);
    err = Record(_L8("code_write"), Pages(code, codeSize, 0x11000000, true));
  }
  if (!err) {
    err = Record(_L8("sync_begin"), 0);
  }
  if (!err) {
    User::IMB_Range(code.Base(), code.Base() + codeSize);
    err = Record(_L8("sync_done"), 0);
  }
  if (!err) {
    err = CheckRam(64 << 20);
  }
  if (!err) {
    err = Grow(chunks[3], 27 << 20, _L8("linear27"));
  }
  if (!err) {
    err = Record(_L8("linear_write"), Pages(chunks[3], 27 << 20, 0x22000000, true));
  }
  if (!err) {
    err = CheckRam(37 << 20);
  }
  if (!err) {
    err = Grow(chunks[2], 37 << 20, _L8("heap37"));
  }
  if (!err) {
    err = Record(_L8("heap_write"), Pages(chunks[2], 37 << 20, 0x33000000, true));
  }
  if (!err) {
    err = CheckRam(0);
  }
  if (!err) {
    err = Record(_L8("code_read"), Pages(code, codeSize, 0x11000000, false));
  }
  if (!err) {
    err = Record(_L8("linear_read"), Pages(chunks[3], 27 << 20, 0x22000000, false));
  }
  if (!err) {
    err = Record(_L8("heap_read"), Pages(chunks[2], 37 << 20, 0x33000000, false));
  }
  if (!err) {
    err = RunPhoneTests(code);
  }
  if (!err) {
    err = RunCombined();
  }
  for (auto& chunk : chunks) {
    chunk.Close();
  }
  return err ? err : Record(_L8("PASS"), 0);
}
}  // namespace

TInt PhoneRecord(const char* name, TInt result) {
  return Record(TPtrC8(reinterpret_cast<const TUint8*>(name)), result);
}

int main() {
  TInt err = fs.Connect();
  if (!err) {
    err = fs.ShareAuto();
  }
  if (!err) {
    err = logLock.CreateLocal();
  }
  if (!err) {
    err = logFile.Replace(fs, _L("E:\\ootcheck8.txt"), EFileWrite);
  }
  if (!err) {
    err = Run();
  }
  logFile.Close();
  logLock.Close();
  fs.Close();
  return err;
}
