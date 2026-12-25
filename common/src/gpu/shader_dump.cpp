#include "game.h"
#include "gpu/shader_dump.h"

#include <e32debug.h>
#include <f32file.h>

#include <cstdio>

#include "runtime.h"

namespace ctr::gpu {

namespace {

WIDE_LIT(KShaderDir, GAME_DIR, "shaders\\");

bool gEnabled = false;

void Write(const char* name, const std::string& source) {
  RFs fs;
  if (fs.Connect() != KErrNone) {
    Fatal("shader dump file server", 0);
  }
  TInt err = fs.MkDirAll(KShaderDir);
  if (err != KErrNone && err != KErrAlreadyExists) {
    Fatal("create shader dump directory", err);
  }
  TFileName path(KShaderDir);
  for (const char* p = name; *p; ++p) {
    path.Append(static_cast<TChar>(*p));
  }
  RFile file;
  err = file.Replace(fs, path, EFileWrite);
  if (err == KErrNone) {
    err = file.Write(TPtrC8(reinterpret_cast<const TUint8*>(source.data()),
                            static_cast<TInt>(source.size())));
    file.Close();
  }
  fs.Close();
  if (err != KErrNone) {
    Fatal("write shader dump", err);
  }
}

}  // namespace

void EnableShaderDump() { gEnabled = true; }

void DumpShader(std::uint64_t key, const char* extension, const std::string& source) {
  if (!gEnabled) {
    return;
  }
  char name[40];
  std::snprintf(name, sizeof(name), "%08x%08x.%s", static_cast<unsigned>(key >> 32),
                static_cast<unsigned>(key), extension);
  Write(name, source);
}

void DumpShader(const char* name, const std::string& source) { Write(name, source); }

}  // namespace ctr::gpu
