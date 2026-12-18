// GLES2 renderer for PICA draws. Everything here runs on the GPU thread with
// its context current.
#pragma once

#include <GLES2/gl2.h>

#include <cstdint>

#include "gpu/pica_regs.h"

namespace oot3d::gpu {

void InitRenderer();

int MaxVertexAttribs();

void SetBottomVisible(bool visible);
// While set, draws and clears into targets that already hold an image are
// skipped (frame_skip.h).
void SetSkipFrame(bool skip);
void PrepareClientArrays();
void InvalidateGlState();
void BindCachedTexture(std::uint32_t unit, bool cube, GLuint texture);
// Makes `unit` active before uploading to or configuring its bound texture.
void SelectTextureUnit(std::uint32_t unit);
void InvalidateBoundTexture(GLuint texture);

void Draw(const PicaState& state, bool indexed);

// MemoryFill of render targets clears them on the GPU and reports hits so CPU
// clears can be skipped for framebuffer memory.
void FillTargetsPair(std::uint32_t s0, std::uint32_t v0, std::uint32_t e0,
                     std::uint32_t c0, std::uint32_t s1, std::uint32_t v1,
                     std::uint32_t e1, std::uint32_t c1, bool* hit0,
                     bool* hit1);

// DisplayTransfer out of a render target: the output aliases the target's
// texture. Returns false when the source is plain memory.
bool TransferFromTarget(const std::uint32_t* command);

// The texture a display buffer at guest address `addr` aliases, if any.
// `flipped` is false when the transfer kept the rows in render order.
bool DisplayAlias(std::uint32_t addr, GLuint* texture, bool* flipped);

// Starts a new frame: textures are re-validated against guest memory once
// per frame.
void EndFrame();
void EndTextureFrame();

using GlAbortFn = void (*)(const char* stage, std::uint32_t error);
void SetGlAbortHandler(GlAbortFn handler);

// Records a glGetError that came back clean outside the renderer.
void NoteGlClean();

// Checks glGetError right after allocating GL storage; a failure report
// names this allocation. `kind` must be a string literal.
void CheckGlAlloc(const char* kind, std::uint32_t width, std::uint32_t height,
                  std::uint32_t format, std::uint32_t bytes);

struct GlFailureInfo {
  std::uint32_t draws = 0;
  std::uint32_t programs = 0;
  std::uint32_t targets = 0;
  std::uint32_t program_number = 0;
  std::uint64_t program_key = 0;
  std::uint32_t vs_bytes = 0;
  std::uint32_t fs_bytes = 0;
  std::uint32_t vs_dyn_reads = 0;
  std::uint32_t skin_bits = 0;
  std::uint32_t vs_path = 0;
  std::uint32_t input_mask = 0;
  std::uint32_t output_mask = 0;
  std::uint32_t c_count = 0;
  std::uint32_t cb_count = 0;
  std::uint32_t cn_count = 0;
  bool split_skin = false;
  bool indexed = false;
  bool expanded_gs = false;
  std::uint32_t topology = 0;
  std::uint32_t count = 0;
  std::uint32_t max_index = 0;
  std::uint32_t target_w = 0;
  std::uint32_t target_h = 0;
  std::uint32_t target_color_fmt = 0;
  std::uint32_t target_depth_fmt = 0;
  std::uint32_t vertex_bytes = 0;  // cached buffer objects and textures
  std::uint32_t vertex_buffers = 0;
  std::uint32_t index_bytes = 0;
  std::uint32_t texture_bytes = 0;
  std::uint32_t clean_check_draw = 0;  // draw count at the last clean glGetError
  std::uint32_t texture_count = 0;
  std::uint32_t allocations = 0;  // checked GL allocations so far
  const char* alloc_kind = nullptr;  // the latest of them
  std::uint32_t alloc_width = 0, alloc_height = 0, alloc_format = 0, alloc_bytes = 0;
  const char* vs_source = nullptr;
  const char* fs_source = nullptr;
  const char* info_log = nullptr;
};

GlFailureInfo LastGlFailureInfo();

// Decodes a PICA texture into a GL texture bound to `unit`.
void BindTexture(std::uint32_t unit, const std::uint32_t* regs);

// Cached guest textures and their GL storage.
void TextureCacheSize(std::uint32_t* count, std::uint32_t* bytes);

}  // namespace oot3d::gpu
