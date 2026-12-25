// fs:USER. Archive 3 (SelfNCCH) serves E:\<game>\romfs.bin, the RomFS image
// from IVFC level 3 on. SaveData lives under the process private path on drive E.

#include <e32debug.h>
#include <f32file.h>

#include "game.h"
#include "gpu/perf_stats.h"
#include "hle/ipc.h"
#include "runtime.h"

namespace ctr {

namespace {

constexpr uint32_t kArchiveSelfNcch = 3;
constexpr uint32_t kArchiveSaveData = 4;
constexpr uint32_t kPathEmpty = 1;
constexpr uint32_t kPathBinary = 2;
constexpr uint32_t kPathAscii = 3;
constexpr uint32_t kPathUtf16 = 4;
constexpr uint32_t kNcchFileRomFs = 0;
constexpr uint64_t kSelfNcchArchiveHandle = 0x5E1F0003;
constexpr uint64_t kSaveDataArchiveHandle = 0x5E1F0004;

constexpr uint32_t kOpenRead = 1;
constexpr uint32_t kOpenWrite = 2;
constexpr uint32_t kOpenCreate = 4;

constexpr uint32_t kResultNotFormatted = 0xC8A04554;
constexpr uint32_t kResultFileNotFound = 0xC8804470;
constexpr uint32_t kResultPathNotFound = 0xC8804471;
constexpr uint32_t kResultFileAlreadyExists = 0xC82044B4;
constexpr uint32_t kResultDirectoryAlreadyExists = 0xC82044B9;

WIDE_LIT(KRomFsPath, GAME_DIR, "romfs.bin");
TFileName gSaveRoot;

constexpr uint32_t kRomCacheSize = 65536;
RFs gFs;
RFile gRomFs;
TInt64 gRomFsSize = 0;
RFastLock gRomCacheLock;
uint8_t gRomCache[kRomCacheSize];
TInt64 gRomCacheOffset = -1;
uint32_t gRomCacheLen = 0;

void OpenRomFs() {
  TInt error = gRomCacheLock.CreateLocal();
  if (error == KErrNone) {
    error = gFs.Connect();
  }
  if (error == KErrNone) {
    error = gFs.ShareAuto();
  }
  if (error == KErrNone) {
    error = gRomFs.Open(gFs, KRomFsPath, EFileRead | EFileShareReadersOnly);
  }
  TInt size = 0;
  if (error == KErrNone) {
    error = gRomFs.Size(size);
  }
  if (error != KErrNone) {
    Fatal("cannot open " GAME_DIR "romfs.bin", error);
  }
  gRomFsSize = size;
}

// One session per open file; Read is the only data path the game uses.
class RomFsFile : public Service {
 public:
  RomFsFile() : Service("fs:file") {}

  void Handle(uint32_t* cmd) override {
    switch (cmd[0] >> 16) {
      case 0x0802: {  // Read(offset64, size, mapped buffer)
        const TInt64 offset =
            static_cast<TInt64>(cmd[1]) | static_cast<TInt64>(cmd[2]) << 32;
        const uint32_t size = cmd[3];
        const uint32_t descriptor = cmd[4];
        auto* buffer = reinterpret_cast<TUint8*>(cmd[5]);
        if ((descriptor & 0xF) != 0xC || descriptor >> 4 != size ||
            offset < 0 || offset + size > gRomFsSize) {
          RDebug::Printf(GAME_TAG " fs read off=0x%x%08x size=0x%x desc=0x%x",
                         cmd[2], cmd[1], size, descriptor);
          Fatal("bad RomFS read", descriptor);
        }
        TInt error = KErrNone;
        TInt got = 0;
        bool cache_hit = false;
        uint32_t io_us = 0;
        if (size > 0) {
          const bool perf = gpu::PerfDetailed();
          // The file server is slow next to everything else; other threads
          // keep running meanwhile. gRomFs is never closed.
          Unlock();
          gRomCacheLock.Wait();
          if (size <= kRomCacheSize) {
            if (gRomCacheOffset < 0 || offset < gRomCacheOffset ||
                offset + size > gRomCacheOffset + gRomCacheLen) {
              TInt64 base = offset & ~TInt64(4095);
              if (static_cast<uint32_t>(offset - base) + size > kRomCacheSize) {
                base = offset;
              }
              const TInt64 avail = gRomFsSize - base;
              const uint32_t to_read =
                  avail > kRomCacheSize ? kRomCacheSize
                                        : static_cast<uint32_t>(avail);
              TPtr8 cache_ptr(gRomCache, to_read);
              TTime t0;
              if (perf) t0.UniversalTime();
              error = gRomFs.Read(static_cast<TInt>(base), cache_ptr, to_read);
              if (perf) {
                TTime t1;
                t1.UniversalTime();
                const TInt64 dt = t1.MicroSecondsFrom(t0).Int64();
                io_us = dt > 0 ? static_cast<uint32_t>(dt) : 0u;
              }
              got = cache_ptr.Length();
              if (error == KErrNone && static_cast<uint32_t>(got) == to_read) {
                gRomCacheOffset = base;
                gRomCacheLen = to_read;
              } else {
                gRomCacheOffset = -1;
                gRomCacheLen = 0;
                if (error == KErrNone) {
                  error = KErrEof;
                }
              }
            } else {
              cache_hit = true;
            }
            if (error == KErrNone && gRomCacheOffset >= 0) {
              Mem::Copy(buffer, gRomCache + (offset - gRomCacheOffset), size);
              got = static_cast<TInt>(size);
            }
          } else {
            TPtr8 target(buffer, size);
            TTime t0;
            if (perf) t0.UniversalTime();
            error = gRomFs.Read(static_cast<TInt>(offset), target, size);
            if (perf) {
              TTime t1;
              t1.UniversalTime();
              const TInt64 dt = t1.MicroSecondsFrom(t0).Int64();
              io_us = dt > 0 ? static_cast<uint32_t>(dt) : 0u;
            }
            got = target.Length();
          }
          gRomCacheLock.Signal();
          if (perf) {
            gpu::PerfRecordFsRead(size, cache_hit, io_us);
          }
          Lock();
        }
        if (error != KErrNone || static_cast<uint32_t>(got) != size) {
          RDebug::Printf(GAME_TAG " fs read off=0x%x%08x size=0x%x got=%d",
                         cmd[2], cmd[1], size, got);
          Fatal("RomFS read failed", error);
        }
        cmd[0] = Header(0x802, 2, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = size;
        cmd[3] = descriptor;
        cmd[4] = reinterpret_cast<uint32_t>(buffer);
        return;
      }
      case 0x0804:  // GetSize
        cmd[0] = Header(0x804, 3, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = static_cast<uint32_t>(gRomFsSize);
        cmd[3] = static_cast<uint32_t>(gRomFsSize >> 32);
        return;
      case 0x0808:  // Close; the handle itself goes with svcCloseHandle
        cmd[0] = Header(0x808, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      default:
        Unknown(cmd);
    }
  }
};

RomFsFile gRomFsFile;

bool SaveFormatted() {
  const TPtrC dir = gSaveRoot.Left(gSaveRoot.Length() - 1);
  TEntry entry;
  const TInt error = gFs.Entry(dir, entry);
  if (error == KErrNotFound || error == KErrPathNotFound) {
    return false;
  }
  if (error != KErrNone || !entry.IsDir()) {
    RDebug::Print(WIDE_L(GAME_TAG, " fs invalid SaveData directory %S"), &dir);
    Fatal("inspect SaveData directory", error ? error : KErrBadName);
  }
  return true;
}

void PrepareSaveRoot() {
  TFileName path;
  TInt error = gFs.PrivatePath(path);
  if (error != KErrNone) {
    Fatal("resolve private SaveData path", error);
  }
  error = gFs.CreatePrivatePath(EDriveE);
  if (error != KErrNone && error != KErrAlreadyExists) {
    Fatal("create private SaveData path", error);
  }
  gSaveRoot = _L("E:");
  gSaveRoot.Append(path);
  gSaveRoot.Append(_L("save\\"));
  RDebug::Print(WIDE_L(GAME_TAG, " fs SaveData root %S"), &gSaveRoot);
}

// Resolve guest paths relative to the private archive.
void SavePath(uint32_t type, uint32_t size, uint32_t address, TFileName& out) {
  out = gSaveRoot;
  const uint32_t unit = type == kPathAscii ? 1 : 2;
  if ((type != kPathAscii && type != kPathUtf16) || size < unit ||
      size / unit > static_cast<uint32_t>(out.MaxLength() - out.Length())) {
    Fatal("unsupported SaveData path type", type);
  }
  const auto* bytes = reinterpret_cast<const TUint8*>(address);
  TUint16 previous = 0;
  for (uint32_t i = 0; i + unit <= size; i += unit) {
    TUint16 c = unit == 1 ? bytes[i] : bytes[i] | bytes[i + 1] << 8;
    if (c == 0) {
      break;
    }
    if (c == '\\' || c == ':' || (c == '.' && previous == '.')) {
      Fatal("SaveData path escapes the archive", c);
    }
    if (c == '/') {
      if (out.Length() == gSaveRoot.Length()) {
        continue;  // leading slash
      }
      c = '\\';
    }
    out.Append(c);
    previous = c;
  }
  RDebug::Print(WIDE_L(GAME_TAG, " fs save path %S"), &out);
}

uint32_t ResultFor(TInt error) {
  switch (error) {
    case KErrNone:
      return kResultSuccess;
    case KErrNotFound:
      return kResultFileNotFound;
    case KErrPathNotFound:
      return kResultPathNotFound;
    default:
      Fatal("SaveData file server error", error);
  }
}

class SaveFile : public Service {
 public:
  SaveFile() : Service("fs:save-file") {}

  ~SaveFile() override { file_.Close(); }

  RFile& file() { return file_; }

  void Handle(uint32_t* cmd) override {
    const uint32_t id = cmd[0] >> 16;
    switch (id) {
      case 0x0802:    // Read(offset64, size, mapped buffer)
      case 0x0803: {  // Write(offset64, size, flush, mapped buffer)
        const TInt64 offset =
            static_cast<TInt64>(cmd[1]) | static_cast<TInt64>(cmd[2]) << 32;
        const uint32_t size = cmd[3];
        const uint32_t descriptor = id == 0x0802 ? cmd[4] : cmd[5];
        auto* buffer =
            reinterpret_cast<TUint8*>(id == 0x0802 ? cmd[5] : cmd[6]);
        const uint32_t expected = id == 0x0802 ? 0xC : 0xA;
        if ((descriptor & 0xF) != expected || descriptor >> 4 != size ||
            offset < 0 || offset + size > KMaxTInt) {
          Fatal("bad SaveData file request", descriptor);
        }
        TInt error;
        uint32_t done = size;
        if (id == 0x0802) {
          TPtr8 target(buffer, size);
          error = file_.Read(static_cast<TInt>(offset), target, size);
          done = target.Length();
        } else {
          error = file_.Write(static_cast<TInt>(offset), TPtrC8(buffer, size));
        }
        if (error != KErrNone) {
          Fatal("SaveData file I/O failed", error);
        }
        cmd[0] = Header(id, 2, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = done;
        cmd[3] = descriptor;
        cmd[4] = reinterpret_cast<uint32_t>(buffer);
        return;
      }
      case 0x0804: {  // GetSize
        TInt size = 0;
        if (const TInt error = file_.Size(size); error != KErrNone) {
          Fatal("SaveData GetSize failed", error);
        }
        cmd[0] = Header(0x804, 3, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = size;
        cmd[3] = 0;
        return;
      }
      case 0x0805:  // SetSize(size64)
        if (cmd[2] != 0 || cmd[1] > KMaxTInt) {
          Fatal("SaveData SetSize too large", cmd[1]);
        }
        if (const TInt error = file_.SetSize(cmd[1]); error != KErrNone) {
          Fatal("SaveData SetSize failed", error);
        }
        cmd[0] = Header(0x805, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0808:  // Close
      case 0x0809:  // Flush
        if (const TInt error = file_.Flush(); error != KErrNone) {
          Fatal("SaveData Flush failed", error);
        }
        cmd[0] = Header(id, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      default:
        Unknown(cmd);
    }
  }

 private:
  RFile file_;
};

void CheckRomFsPath(uint32_t type, uint32_t size, const uint32_t* path) {
  if (type != kPathBinary || size != 12 || path[0] != kNcchFileRomFs) {
    RDebug::Printf(GAME_TAG " fs SelfNCCH file path type=%u size=%u first=0x%x",
                   type, size, size >= 4 ? path[0] : 0);
    Fatal("unsupported SelfNCCH file path", type);
  }
}

class FsUser : public Service {
 public:
  FsUser() : Service("fs:USER") {}

  void Handle(uint32_t* cmd) override {
    switch (cmd[0] >> 16) {
      case 0x0801:  // Initialize(process id)
      case 0x0861:  // InitializeWithSdkVersion(version, process id)
        cmd[0] = Header(cmd[0] >> 16, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0862:  // SetPriority(priority)
        priority_ = cmd[1];
        cmd[0] = Header(0x862, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0863:  // GetPriority
        cmd[0] = Header(0x863, 2, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = priority_;
        return;
      case 0x0803: {  // OpenFileDirectly
        if (cmd[2] != kArchiveSelfNcch) {
          RDebug::Printf(GAME_TAG " fs OpenFileDirectly archive=0x%x", cmd[2]);
          Fatal("unsupported archive", cmd[2]);
        }
        CheckRomFsPath(cmd[5], cmd[6],
                       reinterpret_cast<const uint32_t*>(cmd[12]));
        cmd[0] = Header(0x803, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = kMoveHandleDesc;
        cmd[3] = CreateHandle(new KSession(&gRomFsFile));
        return;
      }
      case 0x080C: {  // OpenArchive(id, path type, path size, path)
        uint64_t handle = kSelfNcchArchiveHandle;
        if (cmd[1] == kArchiveSaveData && cmd[2] == kPathEmpty) {
          if (!SaveFormatted()) {
            cmd[0] = Header(0x80C, 1, 0);
            cmd[1] = kResultNotFormatted;
            return;
          }
          handle = kSaveDataArchiveHandle;
        } else if (cmd[1] != kArchiveSelfNcch) {
          RDebug::Printf(GAME_TAG " fs OpenArchive archive=0x%x path type=%u",
                         cmd[1], cmd[2]);
          Fatal("unsupported archive", cmd[1]);
        }
        cmd[0] = Header(0x80C, 3, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = static_cast<uint32_t>(handle);
        cmd[3] = static_cast<uint32_t>(handle >> 32);
        return;
      }
      case 0x080F:  // FormatThisUserSaveData(format info)
      case 0x084C:  // FormatSaveData(archive id, path, format info)
        if (cmd[0] >> 16 == 0x084C &&
            (cmd[1] != kArchiveSaveData || cmd[2] != kPathEmpty)) {
          Fatal("FormatSaveData on another archive", cmd[1]);
        }
        if (SaveFormatted()) {
          Fatal("formatting an existing SaveData directory", 0);
        }
        if (const TInt error = gFs.MkDirAll(gSaveRoot); error != KErrNone) {
          Fatal("cannot create private SaveData", error);
        }
        RDebug::Printf(GAME_TAG " fs SaveData formatted");
        cmd[0] = Header(cmd[0] >> 16, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x080D:  // ControlArchive(archive64, action, ...): commit
        CheckSaveArchive(cmd[1], cmd[2]);
        cmd[0] = Header(0x80D, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0804: {  // DeleteFile(transaction, archive64, path type, size)
        CheckSaveArchive(cmd[2], cmd[3]);
        TFileName path;
        SavePath(cmd[4], cmd[5], cmd[7], path);
        cmd[0] = Header(0x804, 1, 0);
        cmd[1] = ResultFor(gFs.Delete(path));
        return;
      }
      case 0x0808: {  // CreateFile(transaction, archive64, path, attr, size64)
        CheckSaveArchive(cmd[2], cmd[3]);
        TFileName path;
        SavePath(cmd[4], cmd[5], cmd[10], path);
        if (cmd[8] != 0 || cmd[7] > KMaxTInt) {
          Fatal("SaveData CreateFile too large", cmd[7]);
        }
        RFile file;
        TInt error = file.Create(gFs, path, EFileWrite);
        if (error == KErrNone) {
          error = file.SetSize(cmd[7]);
          file.Close();
        }
        cmd[0] = Header(0x808, 1, 0);
        cmd[1] = error == KErrAlreadyExists ? kResultFileAlreadyExists
                                            : ResultFor(error);
        return;
      }
      case 0x0809: {  // CreateDirectory(transaction, archive64, path, attr)
        CheckSaveArchive(cmd[2], cmd[3]);
        TFileName path;
        SavePath(cmd[4], cmd[5], cmd[8], path);
        path.Append('\\');
        const TInt error = gFs.MkDir(path);
        cmd[0] = Header(0x809, 1, 0);
        cmd[1] = error == KErrAlreadyExists ? kResultDirectoryAlreadyExists
                                            : ResultFor(error);
        return;
      }
      case 0x0802: {  // OpenFile(transaction, archive64, path, flags, attr)
        const uint64_t archive =
            static_cast<uint64_t>(cmd[2]) | static_cast<uint64_t>(cmd[3]) << 32;
        if (archive == kSaveDataArchiveHandle) {
          OpenSaveFile(cmd);
          return;
        }
        if (archive != kSelfNcchArchiveHandle) {
          Fatal("OpenFile on an unknown archive", cmd[2]);
        }
        CheckRomFsPath(cmd[4], cmd[5],
                       reinterpret_cast<const uint32_t*>(cmd[9]));
        cmd[0] = Header(0x802, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = kMoveHandleDesc;
        cmd[3] = CreateHandle(new KSession(&gRomFsFile));
        return;
      }
      case 0x080E:  // CloseArchive(archive64)
        cmd[0] = Header(0x80E, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      default:
        Unknown(cmd);
    }
  }

 private:
  static void CheckSaveArchive(uint32_t low, uint32_t high) {
    const uint64_t archive =
        static_cast<uint64_t>(low) | static_cast<uint64_t>(high) << 32;
    if (archive != kSaveDataArchiveHandle) {
      Fatal("SaveData request on another archive", low);
    }
  }

  static void OpenSaveFile(uint32_t* cmd) {
    const uint32_t flags = cmd[6];
    if (!(flags & (kOpenRead | kOpenWrite)) ||
        flags & ~(kOpenRead | kOpenWrite | kOpenCreate)) {
      Fatal("unsupported SaveData open flags", flags);
    }
    TFileName path;
    SavePath(cmd[4], cmd[5], cmd[9], path);
    auto* save = new SaveFile;
    const TUint mode = EFileShareAny | EFileRead |
                       (flags & kOpenWrite ? EFileWrite : 0);
    TInt error = save->file().Open(gFs, path, mode);
    if (error == KErrNotFound && flags & kOpenCreate) {
      error = save->file().Create(gFs, path, mode);
    }
    if (error != KErrNone) {
      delete save;
      cmd[0] = Header(0x802, 1, 0);
      cmd[1] = ResultFor(error);
      return;
    }
    cmd[0] = Header(0x802, 1, 2);
    cmd[1] = kResultSuccess;
    cmd[2] = kMoveHandleDesc;
    cmd[3] = CreateHandle(new KOwningSession(save));
  }

  uint32_t priority_ = 0;
};

}  // namespace

Service* NewFsService() {
  OpenRomFs();
  PrepareSaveRoot();
  return new FsUser;
}

}  // namespace ctr
