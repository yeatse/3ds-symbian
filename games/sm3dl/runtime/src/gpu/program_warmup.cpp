#include "game.h"
#include "gpu/program_warmup.h"

#include <f32file.h>

namespace ctr::gpu::warmup {

namespace {

TInt CachePath(RFs& fs, TFileName& path) {
  TFileName dir;
  TInt err = fs.PrivatePath(dir);
  if (err != KErrNone) {
    return err;
  }
  path = _L("E:");
  path.Append(dir);
  path.Append(_L("programs.bin"));
  return KErrNone;
}

int ReadAll(RFs& fs, const TDesC& path, Bytes& bytes) {
  RFile file;
  TInt err = file.Open(fs, path, EFileRead | EFileShareReadersOnly);
  TInt size = 0;
  if (!err) {
    err = file.Size(size);
  }
  if (!err && (size <= 0 || unsigned(size) > kMaxBytes)) {
    err = KErrCorrupt;
  }
  if (!err) {
    bytes.resize(size);
    TPtr8 data(reinterpret_cast<TUint8*>(bytes.data()), size);
    err = file.Read(data);
    if (!err && data.Length() != size) {
      err = KErrCorrupt;
    }
  }
  file.Close();
  return err;
}

}  // namespace

int Read(Bytes& bytes) {
  RFs fs;
  TInt err = fs.Connect();
  if (err != KErrNone) {
    return err;
  }
  TFileName path;
  err = CachePath(fs, path);
  if (!err) {
    err = ReadAll(fs, path, bytes);
  }
  fs.Close();
  return err;
}

int ReadShipped(Bytes& bytes) {
  RFs fs;
  TInt err = fs.Connect();
  if (err != KErrNone) {
    return err;
  }
  err = ReadAll(fs, WIDE_L(GAME_DIR, "programs.bin"), bytes);
  fs.Close();
  return err;
}

int Write(const Bytes& bytes) {
  RFs fs;
  TInt err = fs.Connect();
  if (err != KErrNone) {
    return err;
  }
  TFileName path;
  err = CachePath(fs, path);
  if (!err) {
    err = fs.CreatePrivatePath(EDriveE);
    if (err == KErrAlreadyExists) {
      err = KErrNone;
    }
  }
  TFileName tmp(path);
  tmp.Append(_L(".tmp"));
  RFile file;
  if (!err) {
    err = file.Replace(fs, tmp, EFileWrite);
  }
  if (!err) {
    err = file.Write(TPtrC8(reinterpret_cast<const TUint8*>(bytes.data()),
                            static_cast<TInt>(bytes.size())));
    if (!err) {
      err = file.Flush();
    }
  }
  file.Close();
  if (!err) {
    err = fs.Replace(tmp, path);
  }
  fs.Close();
  return err;
}

}  // namespace ctr::gpu::warmup
