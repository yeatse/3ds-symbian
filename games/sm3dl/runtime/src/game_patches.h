// Edits to the game's own frame loop, for the one image this runtime accepts.
#pragma once

#include <cstdint>

namespace sm3dl {

// Applied to the relocated image before the instruction cache is cleaned.
// `stubs` is trampoline space for kGamePatchStubs bytes.
void ApplyGamePatches(std::uint32_t* stubs);

inline constexpr std::uint32_t kGamePatchStubs = 0x100;

}  // namespace sm3dl
