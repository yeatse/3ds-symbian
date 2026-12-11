// GLES2 renderer for PICA draws. Everything here runs on the GPU thread with
// its context current.
#pragma once

#include <GLES2/gl2.h>

#include <cstdint>

#include "gpu/pica_regs.h"

namespace oot3d::gpu {

void InitRenderer();

int MaxVertexAttribs();

void Draw(const PicaState& state, bool indexed);

// MemoryFill of a render target clears it on the GPU as well.
void FillTargets(std::uint32_t start, std::uint32_t value, std::uint32_t end,
                 std::uint32_t control);

// DisplayTransfer out of a render target: the output aliases the target's
// texture. Returns false when the source is plain memory.
bool TransferFromTarget(const std::uint32_t* command);

// The texture a display buffer at guest address `addr` aliases, if any.
// `flipped` is false when the transfer kept the rows in render order.
bool DisplayAlias(std::uint32_t addr, GLuint* texture, bool* flipped);

// Starts a new frame: textures are re-validated against guest memory once
// per frame.
void EndFrame();

// Decodes a PICA texture into a GL texture bound to `unit`.
void BindTexture(std::uint32_t unit, const std::uint32_t* regs);

}  // namespace oot3d::gpu
