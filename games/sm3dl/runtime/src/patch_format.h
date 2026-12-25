// Binary contract shared with tools/patch_format.py.
// Little-endian, packed. Bump the version on any layout change.
#pragma once

#include <cstddef>
#include <cstdint>

namespace sm3dl {

inline constexpr std::uint32_t kRelocMagic = 0x434C524F;  // 'ORLC'
inline constexpr std::uint32_t kPatchMagic = 0x4354504F;  // 'OPTC'
inline constexpr std::uint32_t kFormatVersion = 6;
inline constexpr std::uint32_t kOrigImageBase = 0x00100000;

struct RelocHeader {
  std::uint32_t magic;
  std::uint32_t version;
  std::uint32_t orig_img_base;
  std::uint32_t orig_img_end;
  std::uint32_t entry_count;
};

enum RelocType : std::uint8_t {
  REL_IMG_DELTA = 1,      // word += delta
  REL_SHARED_CONFIG = 2,  // word = &gSharedConfigPage + addend
  REL_SHARED_PAGE = 3,    // word = &gSharedPage + addend
  REL_REGION_BASE = 4,    // word = host base of `region` + addend
};

struct RelocEntry {
  std::uint32_t img_offset;  // relative to kOrigImageBase
  std::uint32_t addend;      // zero for REL_IMG_DELTA
  std::uint8_t type;         // RelocType
  std::uint8_t region;       // Region for REL_REGION_BASE, else 0
  std::uint8_t reserved[2];
};

struct PatchHeader {
  std::uint32_t magic;
  std::uint32_t version;
  std::uint32_t entry_count;
};

enum PatchType : std::uint8_t {
  PATCH_SVC_WRAPPER_B = 1,  // B __trampoline_svc_wrapper_XX; LR untouched
  PATCH_SVC_INLINE_BL = 2,  // BL; only where LR is proven dead
  PATCH_TLS_TAIL_B = 3,     // B __tls_stub_r0 at a TLS getter entry
  PATCH_TLS_INLINE_BL = 4,  // BL(cond) __tls_stub_rX replacing one MRC
  PATCH_TLS_SITE_B = 5,     // B(cond) to a per-site stub: Rd = TLS, B site+4
  PATCH_REGION_BASE_SITE = 6,  // MOV Rd, #region base: Rd = host base
  PATCH_REGION_IMM_SITE = 7,   // ADD/SUB/CMP/CMN with a region bound:
                               // the host bound via scratch register arg0.
                               // AUX means the guest stacks here
};

struct PatchEntry {
  std::uint32_t img_offset;  // 4-byte aligned, relative to kOrigImageBase
  std::uint8_t type;         // PatchType
  std::uint8_t arg0;         // SVC number or destination register 0..12
  std::uint8_t cond;         // original condition nibble, 0xE for AL
  std::uint8_t arg1;         // Region for PATCH_REGION_*_SITE, else 0
};

// Fixed 3DS address regions the SDK sets up with immediates.
enum Region : std::uint8_t {
  REGION_APP_HEAP = 0,  // 0x08000000
  REGION_MAP = 1,       // 0x10000000: MapMemoryBlock addresses
  REGION_AUX = 2,       // 0x0E000000
  REGION_VRAM = 3,      // 0x1F000000: 6 MB, read by the CPU as well
  REGION_LINEAR = 4,    // 0x14000000: linear memory
  REGION_COUNT,
};

inline constexpr std::uint32_t kRegionOrigBase[REGION_COUNT] = {
    0x08000000, 0x10000000, 0x0E000000, 0x1F000000, 0x14000000};

// Sizes code compares against; 0 where no PATCH_REGION_IMM_SITE may refer.
inline constexpr std::uint32_t kRegionOrigSize[REGION_COUNT] = {
    0, 0x04000000, 0x02000000, 0x00600000, 0x08000000};

static_assert(sizeof(RelocHeader) == 20);
static_assert(sizeof(RelocEntry) == 12);
static_assert(sizeof(PatchHeader) == 12);
static_assert(sizeof(PatchEntry) == 8);
static_assert(offsetof(RelocEntry, type) == 8);
static_assert(offsetof(RelocEntry, region) == 9);
static_assert(offsetof(PatchEntry, cond) == 6);

}  // namespace sm3dl
