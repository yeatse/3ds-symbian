// fs:USER. Archive 3 (SelfNCCH) serves E:\<game>\romfs.bin, the RomFS image
// from IVFC level 3 on. SaveData lives under the process private path on drive E.

#include <e32debug.h>
#include <f32file.h>

#include <cstring>

#include "game.h"
#include "gpu/perf_stats.h"
#include "gpu/stages.h"
#include "hle/ipc.h"
#include "runtime.h"

namespace ctr {

namespace {

constexpr uint32_t kArchiveSelfNcch = 3;
constexpr uint32_t kArchiveSaveData = 4;
constexpr uint32_t kArchiveSharedExtSaveData = 7;
constexpr uint32_t kArchiveNcch = 0x2345678A;  // other titles' contents
constexpr uint32_t kSystemDataTitleHigh = 0x0004009B;
constexpr uint32_t kMiiDataTitleLow = 0x00010202;
constexpr uint32_t kPathEmpty = 1;
constexpr uint32_t kPathBinary = 2;
constexpr uint32_t kPathAscii = 3;
constexpr uint32_t kPathUtf16 = 4;
constexpr uint32_t kNcchFileRomFs = 0;
constexpr uint32_t kNcchFileExeFs = 2;
constexpr uint64_t kSelfNcchArchiveHandle = 0x5E1F0003;
constexpr uint64_t kSaveDataArchiveHandle = 0x5E1F0004;

constexpr uint32_t kSaveBlockSize = 512;

constexpr uint64_t kMiiExtDataArchiveHandle = 0x5E1F0007;
constexpr uint32_t kMiiExtDataLow = 0xF000000B;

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
TFileName gMiiRoot;  // shared extdata F000000B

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
          gpu::OnRomFsRead(static_cast<uint32_t>(offset));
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
      case 0x080A:  // SetPriority(priority): reads already run in order
        cmd[0] = Header(0x80A, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x080C:  // OpenLinkFile: another session on this file
        cmd[0] = Header(0x80C, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = kMoveHandleDesc;
        cmd[3] = CreateHandle(new KSession(this));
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

// A small file of E:\<game> served from memory.
class MemoryFile : public Service {
 public:
  MemoryFile() : Service("fs:memory-file") {}

  void Load(const TDesC& path) {
    if (data_) return;
    RFile file;
    TInt error = file.Open(gFs, path, EFileRead | EFileShareReadersOnly);
    if (error == KErrNone) {
      error = file.Size(size_);
    }
    if (error == KErrNone) {
      data_ = new uint8_t[size_];
      TPtr8 to(data_, size_);
      error = file.Read(to);
    }
    if (error != KErrNone) {
      RDebug::Print(WIDE_L(GAME_TAG, " fs cannot read %S"), &path);
      Fatal("missing game data file", error);
    }
    file.Close();
  }

  void Handle(uint32_t* cmd) override {
    switch (cmd[0] >> 16) {
      case 0x0802: {  // Read(offset64, size, mapped buffer)
        const uint32_t offset = cmd[1], size = cmd[3], descriptor = cmd[4];
        const auto limit = static_cast<uint32_t>(size_);
        if (cmd[2] || offset > limit || size > limit - offset ||
            descriptor != (size << 4 | 0xC)) {
          Fatal("bad memory file read", offset);
        }
        const uint32_t buffer = cmd[5];
        std::memcpy(reinterpret_cast<void*>(buffer), data_ + offset, size);
        cmd[0] = Header(0x802, 2, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = size;
        cmd[3] = descriptor;
        cmd[4] = buffer;
        return;
      }
      case 0x0804:  // GetSize
        cmd[0] = Header(0x804, 3, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = size_;
        cmd[3] = 0;
        return;
      case 0x0808:  // Close
        cmd[0] = Header(0x808, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      default:
        Unknown(cmd);
    }
  }

 private:
  uint8_t* data_ = nullptr;
  TInt size_ = 0;
};

// The Mii face data of the console's firmware.
MemoryFile gMiiRomFs;

// Sections of the game's own ExeFS other than the code.
const char* const kExeFsNames[] = {"icon", "banner", "logo"};
MemoryFile gExeFs[3];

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
  gMiiRoot = gSaveRoot;
  gSaveRoot.Append(_L("save\\"));
  gMiiRoot.Append(_L("mii\\"));
  RDebug::Print(WIDE_L(GAME_TAG, " fs SaveData root %S"), &gSaveRoot);
}

// The parameters the game formatted its SaveData with, kept next to the
// archive: GetFormatInfo has to report them in later runs.
struct FormatInfo {
  uint32_t total_size;
  uint32_t directories;
  uint32_t files;
  uint32_t duplicate_data;
};

void FormatInfoPath(TFileName& out) {
  out = gSaveRoot.Left(gSaveRoot.Length() - 1);
  out.Append(_L(".fmt"));
}

void WriteFormatInfo(const FormatInfo& info) {
  TFileName path;
  FormatInfoPath(path);
  RFile file;
  TInt error = file.Replace(gFs, path, EFileWrite);
  if (error == KErrNone) {
    error = file.Write(
        TPtrC8(reinterpret_cast<const TUint8*>(&info), sizeof(info)));
    file.Close();
  }
  if (error != KErrNone) {
    Fatal("cannot write SaveData format info", error);
  }
}

FormatInfo ReadFormatInfo() {
  TFileName path;
  FormatInfoPath(path);
  FormatInfo info = {};
  TPtr8 to(reinterpret_cast<TUint8*>(&info), sizeof(info));
  RFile file;
  TInt error = file.Open(gFs, path, EFileRead);
  if (error == KErrNone) {
    error = file.Read(to);
    file.Close();
  }
  if (error != KErrNone || to.Length() != sizeof(info)) {
    Fatal("cannot read SaveData format info", error);
  }
  return info;
}

// Resolve guest paths relative to the private archive.
void SavePath(const TFileName& root, uint32_t type, uint32_t size,
              uint32_t address, TFileName& out) {
  out = root;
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
      if (out.Length() == root.Length()) {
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

// FS_DirectoryEntry.
struct DirectoryEntry {
  uint16_t name[0x106];
  char short_name[10];
  char extension[4];
  uint8_t always_one, reserved;
  uint8_t is_directory, is_hidden, is_archive, is_read_only;
  uint32_t size[2];
};
static_assert(sizeof(DirectoryEntry) == 0x228);

// An open directory of a writable archive.
class SaveDirectory : public Service {
 public:
  SaveDirectory() : Service("fs:save-directory") {}

  ~SaveDirectory() override { dir_.Close(); }

  // `path` ends in a backslash.
  TInt Open(const TDesC& path) {
    return dir_.Open(gFs, path, KEntryAttDir | KEntryAttMatchMask);
  }

  void Handle(uint32_t* cmd) override {
    switch (cmd[0] >> 16) {
      case 0x0801: {  // Read(count, mapped buffer)
        const uint32_t count = cmd[1], descriptor = cmd[2], buffer = cmd[3];
        if ((descriptor & 0xF) != 0xC ||
            count > (descriptor >> 4) / sizeof(DirectoryEntry)) {
          Fatal("bad directory read", descriptor);
        }
        auto* out = reinterpret_cast<uint8_t*>(buffer);
        uint32_t read = 0;
        for (; read < count; ++read) {
          TEntry entry;
          const TInt error = dir_.Read(entry);
          if (error == KErrEof) break;
          if (error != KErrNone) Fatal("directory read failed", error);
          DirectoryEntry record;
          Fill(entry, record);
          std::memcpy(out + read * sizeof(record), &record, sizeof(record));
        }
        cmd[0] = Header(0x801, 2, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = read;
        cmd[3] = descriptor;
        cmd[4] = buffer;
        return;
      }
      case 0x0802:  // Close
        cmd[0] = Header(0x802, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      default:
        Unknown(cmd);
    }
  }

 private:
  static void Fill(const TEntry& entry, DirectoryEntry& out) {
    std::memset(&out, 0, sizeof(out));
    const TInt length = entry.iName.Length();
    TInt dot = entry.IsDir() ? KErrNotFound : entry.iName.LocateReverse('.');
    if (dot == KErrNotFound) dot = length;
    for (TInt i = 0; i < length; ++i) out.name[i] = entry.iName[i];
    for (TInt i = 0; i < dot && i < 8; ++i) {
      out.short_name[i] = static_cast<char>(User::UpperCase(entry.iName[i]));
    }
    for (TInt i = 0; i < 3; ++i) {
      out.extension[i] = dot + 1 + i < length
                             ? static_cast<char>(
                                   User::UpperCase(entry.iName[dot + 1 + i]))
                             : ' ';
    }
    out.always_one = 1;
    out.is_directory = entry.IsDir() != 0;
    out.is_archive = !out.is_directory;
    out.is_read_only = entry.IsReadOnly() != 0;
    out.size[0] = out.is_directory ? 0 : entry.iSize;
  }

  RDir dir_;
};

// The file a SelfNCCH path {type, name[8]} names.
Service* SelfNcchFile(uint32_t type, uint32_t size, const uint32_t* path) {
  if (type == kPathBinary && size == 12) {
    if (path[0] == kNcchFileRomFs) {
      return &gRomFsFile;
    }
    const auto* name = reinterpret_cast<const char*>(path + 1);
    for (int i = 0; path[0] == kNcchFileExeFs && i < 3; ++i) {
      if (std::strncmp(name, kExeFsNames[i], 8) == 0) {
        TFileName file = WIDE_L(GAME_DIR, "exefs_");
        for (const char* c = kExeFsNames[i]; *c; ++c) file.Append(*c);
        file.Append(_L(".bin"));
        gExeFs[i].Load(file);
        return &gExeFs[i];
      }
    }
  }
  RDebug::Printf(GAME_TAG " fs SelfNCCH file path type=%u size=%u first=0x%x %x %x",
                 type, size, size >= 12 ? path[0] : 0, size >= 12 ? path[1] : 0,
                 size >= 12 ? path[2] : 0);
  Fatal("unsupported SelfNCCH file path", type);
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
        if (cmd[2] == kArchiveNcch) {
          const auto* id = reinterpret_cast<const uint32_t*>(cmd[10]);
          if (id[0] != kMiiDataTitleLow || id[1] != kSystemDataTitleHigh) {
            RDebug::Printf(GAME_TAG " fs title %08x%08x", id[1], id[0]);
            Fatal("unsupported system title", id[0]);
          }
          gMiiRomFs.Load(WIDE_L(GAME_DIR, "mii.romfs"));
          cmd[0] = Header(0x803, 1, 2);
          cmd[1] = kResultSuccess;
          cmd[2] = kMoveHandleDesc;
          cmd[3] = CreateHandle(new KSession(&gMiiRomFs));
          return;
        }
        if (cmd[2] != kArchiveSelfNcch) {
          RDebug::Printf(GAME_TAG " fs OpenFileDirectly archive=0x%x", cmd[2]);
          Fatal("unsupported archive", cmd[2]);
        }
        Service* file = SelfNcchFile(
            cmd[5], cmd[6], reinterpret_cast<const uint32_t*>(cmd[12]));
        cmd[0] = Header(0x803, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = kMoveHandleDesc;
        cmd[3] = CreateHandle(new KSession(file));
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
        } else if (cmd[1] == kArchiveSharedExtSaveData) {
          // The Mii database, which every console has. The game fills it in.
          const auto* id = reinterpret_cast<const uint32_t*>(cmd[5]);
          if (cmd[2] != kPathBinary || cmd[3] != 12 || id[1] != kMiiExtDataLow) {
            Fatal("unsupported shared extdata", id[1]);
          }
          const TInt error = gFs.MkDirAll(gMiiRoot);
          if (error != KErrNone && error != KErrAlreadyExists) {
            Fatal("cannot create the Mii directory", error);
          }
          handle = kMiiExtDataArchiveHandle;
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
        {
          // {blocks, directories, files, buckets x2, duplicate data}
          const uint32_t* p = cmd + (cmd[0] >> 16 == 0x084C ? 4 : 1);
          WriteFormatInfo({p[0] * kSaveBlockSize, p[1], p[2], p[5] & 0xFF});
          RDebug::Printf(GAME_TAG " fs SaveData formatted: %u blocks, %u dirs, %u files",
                         p[0], p[1], p[2]);
        }
        cmd[0] = Header(cmd[0] >> 16, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0845: {  // GetFormatInfo(archive id, path type, path size, path)
        if (cmd[1] != kArchiveSaveData || cmd[2] != kPathEmpty) {
          Fatal("GetFormatInfo on another archive", cmd[1]);
        }
        const bool formatted = SaveFormatted();
        const FormatInfo info = formatted ? ReadFormatInfo() : FormatInfo{};
        cmd[0] = Header(0x845, 5, 0);
        cmd[1] = formatted ? kResultSuccess : kResultNotFormatted;
        cmd[2] = info.total_size;
        cmd[3] = info.directories;
        cmd[4] = info.files;
        cmd[5] = info.duplicate_data;
        return;
      }
      case 0x080D:  // ControlArchive(archive64, action, ...): commit
        WritableRoot(cmd[1], cmd[2]);
        cmd[0] = Header(0x80D, 1, 0);
        cmd[1] = kResultSuccess;
        return;
      case 0x0804: {  // DeleteFile(transaction, archive64, path type, size)
        TFileName path;
        SavePath(WritableRoot(cmd[2], cmd[3]), cmd[4], cmd[5], cmd[7], path);
        cmd[0] = Header(0x804, 1, 0);
        cmd[1] = ResultFor(gFs.Delete(path));
        return;
      }
      case 0x0808: {  // CreateFile(transaction, archive64, path, attr, size64)
        TFileName path;
        SavePath(WritableRoot(cmd[2], cmd[3]), cmd[4], cmd[5], cmd[10], path);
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
        TFileName path;
        SavePath(WritableRoot(cmd[2], cmd[3]), cmd[4], cmd[5], cmd[8], path);
        path.Append('\\');
        const TInt error = gFs.MkDir(path);
        cmd[0] = Header(0x809, 1, 0);
        cmd[1] = error == KErrAlreadyExists ? kResultDirectoryAlreadyExists
                                            : ResultFor(error);
        return;
      }
      case 0x080B: {  // OpenDirectory(archive64, path type, path size, path)
        TFileName path;
        SavePath(WritableRoot(cmd[1], cmd[2]), cmd[3], cmd[4], cmd[6], path);
        if (path[path.Length() - 1] != '\\') path.Append('\\');
        auto* directory = new SaveDirectory;
        const TInt error = directory->Open(path);
        cmd[0] = Header(0x80B, 1, 2);
        cmd[1] = ResultFor(error);
        cmd[2] = kMoveHandleDesc;
        cmd[3] = 0;
        if (error == KErrNone) {
          cmd[3] = CreateHandle(new KSession(directory));
        } else {
          delete directory;
        }
        return;
      }
      case 0x0802: {  // OpenFile(transaction, archive64, path, flags, attr)
        const uint64_t archive =
            static_cast<uint64_t>(cmd[2]) | static_cast<uint64_t>(cmd[3]) << 32;
        if (archive != kSelfNcchArchiveHandle) {
          OpenSaveFile(cmd, WritableRoot(cmd[2], cmd[3]));
          return;
        }
        Service* file = SelfNcchFile(
            cmd[4], cmd[5], reinterpret_cast<const uint32_t*>(cmd[9]));
        cmd[0] = Header(0x802, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = kMoveHandleDesc;
        cmd[3] = CreateHandle(new KSession(file));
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
  // Directory of an archive that can be written.
  static const TFileName& WritableRoot(uint32_t low, uint32_t high) {
    const uint64_t archive =
        static_cast<uint64_t>(low) | static_cast<uint64_t>(high) << 32;
    if (archive == kMiiExtDataArchiveHandle) {
      return gMiiRoot;
    }
    if (archive != kSaveDataArchiveHandle) {
      Fatal("SaveData request on another archive", low);
    }
    return gSaveRoot;
  }

  static void OpenSaveFile(uint32_t* cmd, const TFileName& root) {
    const uint32_t flags = cmd[6];
    if (!(flags & (kOpenRead | kOpenWrite)) ||
        flags & ~(kOpenRead | kOpenWrite | kOpenCreate)) {
      Fatal("unsupported SaveData open flags", flags);
    }
    TFileName path;
    SavePath(root, cmd[4], cmd[5], cmd[9], path);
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
