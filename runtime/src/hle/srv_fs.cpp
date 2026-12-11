// fs:USER. Only the SelfNCCH RomFS exists: E:\oot3d\romfs.bin holds the
// image from IVFC level 3 on, which is what archive 3 serves on a 3DS.

#include <e32debug.h>
#include <f32file.h>

#include "hle/ipc.h"
#include "runtime.h"

namespace oot3d {

namespace {

constexpr uint32_t kArchiveSelfNcch = 3;
constexpr uint32_t kPathBinary = 2;
constexpr uint32_t kNcchFileRomFs = 0;
constexpr uint64_t kSelfNcchArchiveHandle = 0x5E1F0003;

_LIT(KRomFsPath, "E:\\oot3d\\romfs.bin");

RFs gFs;
RFile gRomFs;
TInt64 gRomFsSize = 0;

void OpenRomFs() {
  TInt error = gFs.Connect();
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
    Fatal("cannot open E:\\oot3d\\romfs.bin", error);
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
          RDebug::Printf("OOT3D fs read off=0x%x%08x size=0x%x desc=0x%x",
                         cmd[2], cmd[1], size, descriptor);
          Fatal("bad RomFS read", descriptor);
        }
        TPtr8 target(buffer, size);
        // The file server is slow next to everything else; other threads
        // keep running meanwhile. gRomFs is never closed.
        Unlock();
        const TInt error =
            gRomFs.Read(static_cast<TInt>(offset), target, size);
        Lock();
        if (error != KErrNone || static_cast<uint32_t>(target.Length()) != size) {
          RDebug::Printf("OOT3D fs read off=0x%x%08x size=0x%x got=%d",
                         cmd[2], cmd[1], size, target.Length());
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

void CheckRomFsPath(uint32_t type, uint32_t size, const uint32_t* path) {
  if (type != kPathBinary || size != 12 || path[0] != kNcchFileRomFs) {
    RDebug::Printf("OOT3D fs SelfNCCH file path type=%u size=%u first=0x%x",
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
          RDebug::Printf("OOT3D fs OpenFileDirectly archive=0x%x", cmd[2]);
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
      case 0x080C:  // OpenArchive(id, path type, path size, path)
        if (cmd[1] != kArchiveSelfNcch) {
          RDebug::Printf("OOT3D fs OpenArchive archive=0x%x", cmd[1]);
          Fatal("unsupported archive", cmd[1]);
        }
        cmd[0] = Header(0x80C, 3, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = static_cast<uint32_t>(kSelfNcchArchiveHandle);
        cmd[3] = static_cast<uint32_t>(kSelfNcchArchiveHandle >> 32);
        return;
      case 0x0802: {  // OpenFile(transaction, archive64, path...)
        const uint64_t archive =
            static_cast<uint64_t>(cmd[2]) | static_cast<uint64_t>(cmd[3]) << 32;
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
  uint32_t priority_ = 0;
};

}  // namespace

Service* NewFsService() {
  OpenRomFs();
  return new FsUser;
}

}  // namespace oot3d
