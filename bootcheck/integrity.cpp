#include <e32std.h>
#include <f32file.h>

TInt PhoneRecord(const char* name, TInt result);

namespace {
TUint32 table[256];
TUint8 data[65536];

void InitCrc() {
  for (TUint32 i = 0; i < 256; ++i) {
    TUint32 value = i;
    for (int j = 0; j < 8; ++j) {
      value = (value >> 1) ^ ((value & 1) ? 0xedb88320u : 0u);
    }
    table[i] = value;
  }
}

TInt Check(RFs& fs, const TDesC& path, const char* label, TInt size,
           TUint32 expected) {
  TInt err = PhoneRecord(label, 0);
  if (err) {
    return err;
  }
  RFile file;
  err = file.Open(fs, path, EFileRead | EFileShareReadersOnly);
  TInt length = 0;
  if (!err) {
    err = file.Size(length);
  }
  if (!err && size != length) {
    err = KErrCorrupt;
  }
  TUint32 crc = 0xffffffffu;
  TInt offset = 0;
  while (!err && offset < size) {
    const TInt count = Min(size - offset, static_cast<TInt>(sizeof(data)));
    TPtr8 block(data, sizeof(data));
    err = file.Read(block, count);
    if (!err && block.Length() != count) {
      err = KErrEof;
    }
    if (err) {
      break;
    }
    for (TInt i = 0; i < count; ++i) {
      crc = table[(crc ^ data[i]) & 255] ^ (crc >> 8);
    }
    offset += count;
    if (offset % (32 << 20) == 0) {
      err = PhoneRecord("next_32MiB", 0);
    }
  }
  file.Close();
  if (err) {
    return PhoneRecord("read_or_size", err);
  }
  TBuf8<40> line(_L8("crc32="));
  line.AppendNumFixedWidth(~crc, EHex, 8);
  line.ZeroTerminate();
  return PhoneRecord(reinterpret_cast<const char*>(line.Ptr()),
                     ~crc == expected ? KErrNone : KErrCorrupt);
}
}  // namespace

TInt CheckContents(RFs& fs) {
  InitCrc();
  TInt err = Check(fs, _L("E:\\oot3d\\code.bin"), "code.bin", 4624384,
                   0x3afa6ab9u);
  if (!err) {
    err = Check(fs, _L("E:\\oot3d\\oot3d.patch"), "oot3d.patch", 3260,
                0xb6ff7be2u);
  }
  if (!err) {
    err = Check(fs, _L("E:\\oot3d\\oot3d.reloc"), "oot3d.reloc", 413324,
                0xa8f39707u);
  }
  if (!err) {
    err = Check(fs, _L("E:\\oot3d\\romfs.bin"), "romfs.bin", 455483392,
                0x9d1df062u);
  }
  return err ? err : PhoneRecord("PASS", 0);
}
