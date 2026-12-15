#include "loader.h"

#include <e32debug.h>
#include <f32file.h>

#include "config_parse.h"
#include "engine_hooks.h"
#include "hle/kernel.h"
#include "hle/memory.h"
#include "patch_format.h"
#include "runtime.h"
#include "stack_tls.h"

namespace oot3d {

Image gImage;
TUint8* gSharedConfig = nullptr;
TUint8* gSharedPage = nullptr;

namespace {

_LIT(KCodeBin, "E:\\oot3d\\code.bin");
_LIT(KRelocFile, "E:\\oot3d\\oot3d.reloc");
_LIT(KPatchFile, "E:\\oot3d\\oot3d.patch");
_LIT(KConfigFile, "E:\\oot3d\\config.ini");

// Trampoline area layout; only the runtime depends on it.
constexpr uint32_t kSvcStubs = 0x0000;  // 16 bytes per SVC number < 0x80
constexpr uint32_t kTlsStubs = 0x0800;  // 16 bytes per register r0-r12
constexpr uint32_t kSiteStubs = 0x1000;
constexpr uint32_t kWrappers = 0x4000;
constexpr uint32_t kHookStubs = 0x3F000;  // 64 bytes per engine hook
constexpr uint32_t kMaxSvc = 0x80;
constexpr uint32_t kMaxWrapperWords = 24;

constexpr uint32_t kBxLr = 0xE12FFF1E;

RChunk gCodeChunk;
RChunk gPadChunk;
RChunk gSharedChunk;

template <typename T>
void Put(TUint8* page, uint32_t offset, T value) {
  Mem::Copy(page + offset, &value, sizeof(value));
}

// Console time is local time in milliseconds since 1900; the guest adds the
// ticks elapsed since update_tick. Written once, as SystemTicks never drifts.
void SetDateTime(TUint8* page) {
  TTime now;
  now.HomeTime();
  const TTime epoch(TDateTime(1900, EJanuary, 0, 0, 0, 0, 0));
  const uint64_t fields[4] = {
      static_cast<uint64_t>(now.MicroSecondsFrom(epoch).Int64()) / 1000,
      SystemTicks(),
      268111856,  // tick_to_second_coefficient
      0,          // tick_offset
  };
  // As in Azahar: an even counter publishes date_time_1, then turns odd.
  Mem::Copy(page + 0x40, fields, sizeof(fields));
  page[0] = 1;  // date_time_counter
}

// Values follow a retail 3DS in 64MB application mode (Citra's defaults).
void FillConfigPage(TUint8* config) {
  config[0x02] = 0x34;  // kernel version 2.52
  config[0x03] = 2;
  Put<uint32_t>(config, 0x10, 2);           // SYSCOREVER
  config[0x14] = 1;                         // UNITINFO: retail
  config[0x16] = 1;                         // PREV_FIRM
  Put<uint32_t>(config, 0x18, 0xF297);      // CTRSDKVERSION
  Put<uint32_t>(config, 0x30, 0);           // APPMEMTYPE
  Put<uint32_t>(config, 0x40, 0x04000000);  // APPMEMALLOC
  Put<uint32_t>(config, 0x44, 0x02C00000);  // SYSMEMALLOC
  Put<uint32_t>(config, 0x48, 0x01400000);  // BASEMEMALLOC
  config[0x62] = 0x34;                      // firmware version 2.52
  config[0x63] = 2;
  Put<uint32_t>(config, 0x64, 2);
  Put<uint32_t>(config, 0x68, 0xF297);
}

uint32_t Branch(uint32_t site, uint32_t target, bool link, uint32_t cond) {
  const int32_t offset = static_cast<int32_t>(target - (site + 8));
  if ((offset & 3) || offset < -(1 << 25) || offset >= (1 << 25)) {
    Fatal("branch out of range", site);
  }
  return (cond << 28) | ((link ? 0xBu : 0xAu) << 24) |
         ((static_cast<uint32_t>(offset) >> 2) & 0xFFFFFF);
}

uint32_t* Word(uint32_t orig_addr) {
  return reinterpret_cast<uint32_t*>(OrigToHost(orig_addr));
}

uint32_t Tramp(uint32_t offset) {
  return reinterpret_cast<uint32_t>(gImage.trampolines) + offset;
}

void EmitSvcStubs() {
  for (uint32_t n = 0; n < kMaxSvc; ++n) {
    uint32_t* stub = reinterpret_cast<uint32_t*>(Tramp(kSvcStubs + n * 16));
    stub[0] = 0xE92D5FFF;  // push {r0-r12, lr}
    stub[1] = 0xE3A00000 | n;  // mov r0, #n
    stub[2] = 0xE51FF004;  // ldr pc, [pc, #-4]
    stub[3] = reinterpret_cast<uint32_t>(&oot3d_svc_common);
  }
}

uint32_t TlsStub(uint32_t rd) { return Tramp(kTlsStubs + rd * 16); }

void EmitTlsStubs() {
  for (uint32_t rd = 0; rd <= 12; ++rd) {
    uint32_t* stub = reinterpret_cast<uint32_t*>(TlsStub(rd));
    stub[0] = 0xE3CD0BFF | rd << 12;  // bic rd, sp, #0x3fc00
    stub[1] = 0xE3C00FFF | rd << 16 | rd << 12;  // bic rd, rd, #0x3fc
    stub[2] = kBxLr;
  }
}

bool ReadsPc(uint32_t word) {
  const uint32_t rn = (word >> 16) & 0xF;
  const uint32_t rm = word & 0xF;
  switch ((word >> 25) & 7) {
    case 1:  // data processing, immediate operand
    case 2:  // load/store, immediate offset
    case 4:  // load/store multiple
      return rn == 15;
    default:
      return rn == 15 || rm == 15;
  }
}

// Copies an SDK wrapper and swaps its SVC for a call to the SVC stub. The
// call parks LR below SP, so SP-relative accesses in the body still match.
uint32_t EmitWrapper(uint32_t* cursor_offset, const PatchEntry& entry) {
  const uint32_t start = Tramp(*cursor_offset);
  uint32_t* out = reinterpret_cast<uint32_t*>(start);
  const uint32_t* in = Word(kOrigImageBase + entry.img_offset);
  bool replaced = false;
  for (uint32_t i = 0; i < kMaxWrapperWords; ++i) {
    const uint32_t word = in[i];
    if ((word & 0xFF000000) == 0xEF000000) {
      if (replaced || (word & 0xFFFFFF) != entry.arg0) {
        Fatal("unexpected SVC in wrapper", entry.img_offset);
      }
      const uint32_t at = reinterpret_cast<uint32_t>(out);
      *out++ = 0xE50DE008;  // str lr, [sp, #-8]
      *out++ = 0xE24DD008;  // sub sp, sp, #8
      *out = Branch(at + 8, Tramp(kSvcStubs + entry.arg0 * 16), true, 0xE);
      ++out;
      *out++ = 0xE28DD008;  // add sp, sp, #8
      *out++ = 0xE51DE008;  // ldr lr, [sp, #-8]
      replaced = true;
      continue;
    }
    if (word != kBxLr && ReadsPc(word)) {
      Fatal("PC-relative instruction in wrapper", entry.img_offset + i * 4);
    }
    *out++ = word;
    if (word == kBxLr) {
      if (!replaced) {
        Fatal("wrapper without SVC", entry.img_offset);
      }
      *cursor_offset = (reinterpret_cast<uint32_t>(out) - Tramp(0) + 15) & ~15u;
      if (*cursor_offset > kHookStubs) {
        Fatal("trampoline area full", *cursor_offset);
      }
      return start;
    }
  }
  Fatal("wrapper does not end in BX LR", entry.img_offset);
}

// The immediate of a data-processing `word`, +-(region base + k), moved to
// the host region.
uint32_t RegionImmediate(uint32_t word, TInt region) {
  const uint32_t rotate = ((word >> 8) & 0xF) * 2;
  const uint32_t imm = word & 0xFF;
  const uint32_t value = rotate ? (imm >> rotate) | (imm << (32 - rotate)) : imm;
  const uint32_t base = kRegionOrigBase[region];
  const uint32_t delta = RegionBase(region) - base;
  if (value - base <= kRegionOrigSize[region]) {
    return value + delta;
  }
  if (0u - value - base <= kRegionOrigSize[region]) {
    return value - delta;
  }
  Fatal("immediate is not a region bound", value);
}

void CheckSite(const PatchEntry& entry) {
  const uint32_t word = *Word(kOrigImageBase + entry.img_offset);
  const uint32_t cond = word >> 28;
  switch (entry.type) {
    case PATCH_SVC_INLINE_BL:
      if ((word & 0x0F000000) != 0x0F000000 ||
          (word & 0xFFFFFF) != entry.arg0 || cond != entry.cond) {
        Fatal("SVC patch does not match code.bin", entry.img_offset);
      }
      return;
    case PATCH_TLS_TAIL_B:
    case PATCH_TLS_INLINE_BL:
    case PATCH_TLS_SITE_B:
      if ((word & 0x0FFF0FFF) != 0x0E1D0F70 ||
          ((word >> 12) & 0xF) != entry.arg0 || cond != entry.cond) {
        Fatal("MRC patch does not match code.bin", entry.img_offset);
      }
      return;
    case PATCH_REGION_BASE_SITE: {
      const uint32_t rotate = ((word >> 8) & 0xF) * 2;
      const uint32_t imm = word & 0xFF;
      const uint32_t value =
          rotate ? (imm >> rotate) | (imm << (32 - rotate)) : imm;
      if (entry.arg1 >= REGION_COUNT ||
          (word & 0x0FFF0000) != 0x03A00000 ||
          value != kRegionOrigBase[entry.arg1] ||
          ((word >> 12) & 0xF) != entry.arg0 || cond != entry.cond) {
        Fatal("region base patch does not match code.bin", entry.img_offset);
      }
      return;
    }
    case PATCH_REGION_IMM_SITE: {
      const uint32_t op = (word >> 21) & 0xF;
      const uint32_t rd = (word >> 12) & 0xF;
      const uint32_t rn = (word >> 16) & 0xF;
      const bool compare = op == 10 || op == 11;  // CMP, CMN
      if (entry.arg1 >= REGION_COUNT || !kRegionOrigSize[entry.arg1] ||
          (word & 0x0E000000) != 0x02000000 ||
          !(op == 2 || op == 4 || compare) || rn == 15 ||
          (!compare && rd == 15) || entry.arg0 > 12 || entry.arg0 == rn ||
          (!compare && entry.arg0 == rd) || cond != entry.cond) {
        Fatal("region immediate patch does not match code.bin",
              entry.img_offset);
      }
      RegionImmediate(word, entry.arg1);  // stops unless a region bound
      return;
    }
    case PATCH_SVC_WRAPPER_B:
      return;  // EmitWrapper checks the body
    default:
      Fatal("unknown patch type", entry.type);
  }
}

class Reader {
 public:
  explicit Reader(RFile& file) : file_(file) {}

  TInt Read(TAny* to, TInt size) {
    TPtr8 ptr(static_cast<TUint8*>(to), size);
    const TInt err = file_.Read(ptr, size);
    if (err != KErrNone) {
      return err;
    }
    return ptr.Length() == size ? KErrNone : KErrEof;
  }

 private:
  RFile& file_;
};

TInt LoadPatches(RFs& fs, PatchEntry** entries, TInt* count) {
  RFile file;
  TInt err = file.Open(fs, KPatchFile, EFileRead | EFileShareReadersOnly);
  if (err != KErrNone) {
    return err;
  }
  Reader reader(file);
  PatchHeader header;
  err = reader.Read(&header, sizeof(header));
  if (err == KErrNone && (header.magic != kPatchMagic ||
                          header.version != kFormatVersion)) {
    err = KErrCorrupt;
  }
  if (err == KErrNone) {
    *count = static_cast<TInt>(header.entry_count);
    *entries = static_cast<PatchEntry*>(
        User::Alloc(*count * static_cast<TInt>(sizeof(PatchEntry))));
    err = *entries ? reader.Read(*entries, *count * sizeof(PatchEntry))
                   : KErrNoMemory;
  }
  file.Close();
  return err;
}

TInt ApplyRelocations(RFile& file, TInt count, const PatchEntry* patches,
                      TInt patch_count) {
  Reader reader(file);
  // Keep the larger read buffer off the main thread stack.
  constexpr TInt kBatch = 4096;
  static RelocEntry batch[kBatch];
  TInt patch = 0;
  for (TInt done = 0; done < count;) {
    const TInt n = count - done < kBatch ? count - done : kBatch;
    const TInt err = reader.Read(batch, n * sizeof(RelocEntry));
    if (err != KErrNone) {
      return err;
    }
    for (TInt i = 0; i < n; ++i) {
      const RelocEntry& r = batch[i];
      while (patch < patch_count && patches[patch].img_offset < r.img_offset) {
        ++patch;
      }
      if (patch < patch_count && patches[patch].img_offset == r.img_offset) {
        Fatal("relocation on a patched word", r.img_offset);
      }
      uint32_t* word = Word(kOrigImageBase + r.img_offset);
      switch (r.type) {
        case REL_IMG_DELTA:
          if (*word < kOrigImageBase || *word >= gImage.orig_end) {
            Fatal("IMG_DELTA value outside the image", r.img_offset);
          }
          *word += gImage.delta;
          break;
        case REL_SHARED_CONFIG:
          *word = reinterpret_cast<uint32_t>(gSharedConfig) + r.addend;
          break;
        case REL_SHARED_PAGE:
          *word = reinterpret_cast<uint32_t>(gSharedPage) + r.addend;
          break;
        case REL_REGION_BASE:
          if (r.region >= REGION_COUNT) {
            Fatal("relocation to an unknown region", r.img_offset);
          }
          *word = RegionBase(r.region) + r.addend;
          break;
        default:
          Fatal("unsupported relocation type", r.type);
      }
    }
    done += n;
  }
  return KErrNone;
}

void ApplyPatches(const PatchEntry* entries, TInt count) {
  uint32_t site_offset = kSiteStubs;
  uint32_t wrapper_offset = kWrappers;
  // Wrapper bodies are copied before any site is overwritten.
  uint32_t* wrapper_targets =
      static_cast<uint32_t*>(User::AllocZ(count * sizeof(uint32_t)));
  if (!wrapper_targets) {
    Fatal("out of memory", count);
  }
  for (TInt i = 0; i < count; ++i) {
    CheckSite(entries[i]);
    if (entries[i].type == PATCH_SVC_WRAPPER_B) {
      wrapper_targets[i] = EmitWrapper(&wrapper_offset, entries[i]);
    }
  }
  for (TInt i = 0; i < count; ++i) {
    const PatchEntry& e = entries[i];
    const uint32_t orig = kOrigImageBase + e.img_offset;
    const uint32_t site = OrigToHost(orig);
    uint32_t word = 0;
    switch (e.type) {
      case PATCH_SVC_INLINE_BL:
        if (e.arg0 >= kMaxSvc) {
          Fatal("SVC number out of range", e.arg0);
        }
        word = Branch(site, Tramp(kSvcStubs + e.arg0 * 16), true, e.cond);
        break;
      case PATCH_SVC_WRAPPER_B:
        word = Branch(site, wrapper_targets[i], false, 0xE);
        break;
      case PATCH_TLS_TAIL_B:
        word = Branch(site, TlsStub(e.arg0), false, 0xE);
        break;
      case PATCH_TLS_INLINE_BL:
        word = Branch(site, TlsStub(e.arg0), true, e.cond);
        break;
      case PATCH_TLS_SITE_B: {
        uint32_t* stub = reinterpret_cast<uint32_t*>(Tramp(site_offset));
        stub[0] = 0xE3CD0BFF | e.arg0 << 12;
        stub[1] = 0xE3C00FFF | e.arg0 << 16 | e.arg0 << 12;
        stub[2] = Branch(reinterpret_cast<uint32_t>(&stub[2]), site + 4,
                         false, 0xE);
        word = Branch(site, reinterpret_cast<uint32_t>(stub), false, e.cond);
        site_offset += 16;
        if (site_offset > kWrappers) {
          Fatal("too many per-site stubs", site_offset);
        }
        break;
      }
      case PATCH_REGION_BASE_SITE: {
        uint32_t* stub = reinterpret_cast<uint32_t*>(Tramp(site_offset));
        stub[0] = 0xE59F0000 | e.arg0 << 12;  // ldr rd, [pc] -> stub[2]
        stub[1] = Branch(reinterpret_cast<uint32_t>(&stub[1]), site + 4,
                         false, 0xE);
        stub[2] = RegionBase(e.arg1);
        word = Branch(site, reinterpret_cast<uint32_t>(stub), false, e.cond);
        site_offset += 16;
        if (site_offset > kWrappers) {
          Fatal("too many per-site stubs", site_offset);
        }
        break;
      }
      case PATCH_REGION_IMM_SITE: {
        const uint32_t original = *Word(orig);
        const uint32_t scratch = e.arg0;
        uint32_t* stub = reinterpret_cast<uint32_t*>(Tramp(site_offset));
        stub[0] = 0xE92D0000 | 1u << scratch;            // push {scratch}
        stub[1] = 0xE59F0008 | scratch << 12;            // ldr scratch, stub[5]
        stub[2] = 0xE0000000 | (original & 0x0DFFF000) | scratch;
        stub[3] = 0xE8BD0000 | 1u << scratch;            // pop {scratch}
        stub[4] = Branch(reinterpret_cast<uint32_t>(&stub[4]), site + 4,
                         false, 0xE);
        stub[5] = RegionImmediate(original, e.arg1);
        word = Branch(site, reinterpret_cast<uint32_t>(stub), false, e.cond);
        site_offset += 32;
        if (site_offset > kWrappers) {
          Fatal("too many per-site stubs", site_offset);
        }
        break;
      }
      default:
        Fatal("unknown patch type", e.type);
    }
    *Word(orig) = word;
  }
  User::Free(wrapper_targets);
}

extern "C" void oot3d_hook_common();

// Entry word -> B stub; the stub enters the dispatcher, and its resume half
// runs the displaced word and continues at entry + 4.
void InstallEngineHooks() {
  if (!engine::Enabled()) return;
  for (uint32_t id = 0; id < engine::kHookCount; ++id) {
    if (!engine::Wanted(id)) continue;
    const auto& site = engine::kSites[id];
    uint32_t* entry = Word(site.orig);
    if (*entry != site.expected || ReadsPc(*entry)) {
      RDebug::Printf("OOT3D engine hook %s word 0x%08x", site.name, *entry);
      Fatal("engine hook does not match code.bin", site.orig);
    }
    uint32_t* stub = reinterpret_cast<uint32_t*>(Tramp(kHookStubs + id * 64));
    stub[0] = 0xE92D5FFF;  // push {r0-r12, lr}
    stub[1] = 0xE3A00000 | id;  // mov r0, #id
    stub[2] = 0xE51FF004;  // ldr pc, [pc, #-4]
    stub[3] = reinterpret_cast<uint32_t>(&oot3d_hook_common);
    stub[4] = *entry;
    stub[5] = Branch(reinterpret_cast<uint32_t>(&stub[5]),
                     reinterpret_cast<uint32_t>(entry + 1), false, 0xE);
    stub[6] = 0xE92D5FFF;  // push {r0-r12, lr}
    stub[7] = 0xE3A00000 | id | engine::kExit;  // mov r0, #(id | exit)
    stub[8] = 0xE51FF004;  // ldr pc, [pc, #-4]
    stub[9] = reinterpret_cast<uint32_t>(&oot3d_hook_common);
    engine::SetStubs(id, reinterpret_cast<uint32_t>(&stub[4]),
                     reinterpret_cast<uint32_t>(&stub[6]));
    *entry = Branch(reinterpret_cast<uint32_t>(entry),
                    reinterpret_cast<uint32_t>(stub), false, 0xE);
  }
  RDebug::Printf("OOT3D engine hooks mode=%d", engine::Tagging() ? 2 : 1);
}

}  // namespace

TInt InitSharedPages() {
  const TInt err = gSharedChunk.CreateLocal(0x2000, 0x2000);
  if (err != KErrNone) {
    return err;
  }
  gSharedConfig = gSharedChunk.Base();
  gSharedPage = gSharedChunk.Base() + 0x1000;
  Mem::FillZ(gSharedConfig, 0x2000);
  FillConfigPage(gSharedConfig);
  gSharedPage[0x04] = 1;  // RUNNING_HW: product
  SetDateTime(gSharedPage);
  return KErrNone;
}

namespace {

void ApplyConfigKey(const TBuf8<1024>& text, const char* key, TInt* out) {
  int val = 0;
  if (ParseIniInt(reinterpret_cast<const char*>(text.Ptr()),
                  static_cast<std::size_t>(text.Length()), key, &val)) {
    *out = val;
  }
}

TInt ReadConfigFile(RFs& fs, const TDesC& path, LoaderConfig* config,
                    bool* loaded) {
  RFile file;
  TInt err = file.Open(fs, path, EFileRead | EFileShareReadersOnly);
  if (err == KErrNotFound || err == KErrPathNotFound) {
    return KErrNone;
  }
  if (err != KErrNone) {
    return err;
  }
  TBuf8<1024> text;
  err = file.Read(text);
  file.Close();
  if (err != KErrNone) {
    return err;
  }
  *loaded = true;
  ApplyConfigKey(text, "dummy_pad_mb", &config->dummy_pad_mb);
  ApplyConfigKey(text, "trace_svc", &config->trace_svc);
  ApplyConfigKey(text, "dump_shaders", &config->dump_shaders);
  ApplyConfigKey(text, "dump_audio", &config->dump_audio);
  ApplyConfigKey(text, "aa_2x", &config->aa_2x);
  ApplyConfigKey(text, "cache_mode", &config->cache_mode);
  ApplyConfigKey(text, "index_cache", &config->index_cache);
  ApplyConfigKey(text, "vertex_cache", &config->vertex_cache);
  ApplyConfigKey(text, "show_fps", &config->show_fps);
  ApplyConfigKey(text, "group_streams", &config->group_streams);
  ApplyConfigKey(text, "gpu_bench", &config->gpu_bench);
  ApplyConfigKey(text, "gpu_bench_legacy", &config->gpu_bench_legacy);
  ApplyConfigKey(text, "packed_streams", &config->packed_streams);
  ApplyConfigKey(text, "perf_log", &config->perf_log);
  ApplyConfigKey(text, "cmd_stats", &config->cmd_stats);
  ApplyConfigKey(text, "switch_bench", &config->switch_bench);
  ApplyConfigKey(text, "cpu_profile", &config->cpu_profile);
  ApplyConfigKey(text, "dump_list", &config->dump_list);
  ApplyConfigKey(text, "dump_after", &config->dump_after);
  ApplyConfigKey(text, "engine_hle", &config->engine_hle);
  return KErrNone;
}

}  // namespace

TInt ReadConfig(LoaderConfig* config) {
  RFs fs;
  TInt err = fs.Connect();
  if (err != KErrNone) {
    return err;
  }
  bool loaded_global = false;
  bool loaded_e_priv = false;
  bool loaded_c_priv = false;
  err = ReadConfigFile(fs, KConfigFile, config, &loaded_global);
  if (err == KErrNone) {
    TFileName priv;
    if (fs.PrivatePath(priv) == KErrNone) {
      TFileName path;
      path.Copy(_L("E:"));
      path.Append(priv);
      path.Append(_L("config.ini"));
      err = ReadConfigFile(fs, path, config, &loaded_e_priv);
      if (err == KErrNone) {
        path.Copy(_L("C:"));
        path.Append(priv);
        path.Append(_L("config.ini"));
        err = ReadConfigFile(fs, path, config, &loaded_c_priv);
      }
    }
  }
  fs.Close();
  RDebug::Printf("OOT3D config global=%d e_priv=%d c_priv=%d aa_2x=%d show_fps=%d perf_log=%d",
                 loaded_global, loaded_e_priv, loaded_c_priv, config->aa_2x,
                 config->show_fps, config->perf_log);
  return err;
}

TInt LoadImage(const LoaderConfig& config) {
  if (config.dummy_pad_mb > 0) {
    const TInt pad = config.dummy_pad_mb << 20;
    const TInt err = gPadChunk.CreateLocal(pad, pad);
    if (err != KErrNone) {
      return err;
    }
  }
  RFs fs;
  TInt err = fs.Connect();
  if (err != KErrNone) {
    return err;
  }
  RFile code;
  RFile reloc;
  PatchEntry* patches = nullptr;
  TInt patch_count = 0;
  RelocHeader header;
  TInt code_size = 0;
  err = code.Open(fs, KCodeBin, EFileRead | EFileShareReadersOnly);
  if (err == KErrNone) {
    err = code.Size(code_size);
  }
  if (err == KErrNone) {
    err = reloc.Open(fs, KRelocFile, EFileRead | EFileShareReadersOnly);
  }
  if (err == KErrNone) {
    Reader reader(reloc);
    err = reader.Read(&header, sizeof(header));
  }
  if (err == KErrNone &&
      (header.magic != kRelocMagic || header.version != kFormatVersion ||
       header.orig_img_base != kOrigImageBase ||
       header.orig_img_end < kOrigImageBase + code_size)) {
    err = KErrCorrupt;
  }
  if (err == KErrNone) {
    err = LoadPatches(fs, &patches, &patch_count);
  }
  const TInt image_size = static_cast<TInt>(header.orig_img_end) -
                          static_cast<TInt>(kOrigImageBase);
  const TInt chunk_size = image_size + static_cast<TInt>(kTrampolineAreaSize);
  if (err == KErrNone) {
    err = gCodeChunk.CreateLocalCode(chunk_size, chunk_size);
  }
  if (err == KErrNone) {
    gImage.base = gCodeChunk.Base();
    gImage.orig_end = header.orig_img_end;
    gImage.delta = reinterpret_cast<uint32_t>(gImage.base) - kOrigImageBase;
    gImage.trampolines = gImage.base + image_size;
    gImage.entry = reinterpret_cast<uint32_t>(gImage.base);
    TPtr8 bytes(gImage.base, code_size);
    err = code.Read(bytes, code_size);
    if (err == KErrNone && bytes.Length() != code_size) {
      err = KErrEof;
    }
  }
  if (err == KErrNone) {
    Mem::FillZ(gImage.base + code_size, chunk_size - code_size);
    EmitSvcStubs();
    EmitTlsStubs();
    ApplyPatches(patches, patch_count);
    err = ApplyRelocations(reloc, static_cast<TInt>(header.entry_count),
                           patches, patch_count);
  }
  if (err == KErrNone) InstallEngineHooks();
  User::Free(patches);
  reloc.Close();
  code.Close();
  fs.Close();
  if (err != KErrNone) {
    return err;
  }
  User::IMB_Range(gImage.base, gImage.base + chunk_size);
  const uint32_t base = reinterpret_cast<uint32_t>(gImage.base);
  RDebug::Printf("OOT3D_TRAP base=0x%08x end=0x%08x img_end=0x%08x delta=0x%08x",
                 base, base + chunk_size, gImage.orig_end, gImage.delta);
  RDebug::Printf("OOT3D loaded patches=%d relocs=%u pad_mb=%d", patch_count,
                 header.entry_count, config.dummy_pad_mb);
  return KErrNone;
}

}  // namespace oot3d
