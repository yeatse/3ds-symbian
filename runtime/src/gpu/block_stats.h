// Diagnostic (engine_hle=3): what the engine's committed command blocks cost
// on the GPU thread and how often they repeat with the same entry state.
#pragma once

#include <cstdint>

#include "engine_hooks.h"

namespace oot3d::gpu {

struct PicaState;

// `draws` arguments are the running parsed-draw counter.
void BlockListBegin(const std::uint32_t* p, std::uint32_t draws);
void BlockListEnd(const std::uint32_t* p, std::uint32_t bytes, std::uint32_t draws);
// `words` is the block's first command word inside the list being parsed.
void BlockBegin(const engine::Mark& mark, const std::uint32_t* words, const PicaState& state,
                std::uint32_t draws);
void BlockEnd(const std::uint32_t* p, std::uint32_t draws);

}  // namespace oot3d::gpu
