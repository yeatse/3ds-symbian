// Color and depth buffers of the game as framebuffer objects, and the display
// buffers that show them.

#include "game.h"
#include "gpu/renderer_internal.h"

#include "gpu/gpu.h"
#include "runtime.h"

namespace ctr::gpu {

namespace {

struct Alias {
  uint8_t* addr;  // display buffer, guest address
  GLuint texture;
  bool flipped;
};

}  // namespace

std::vector<Target> gTargets;

namespace {

std::vector<Alias> gAliases;

}  // namespace

bool gBottomVisible = false;

bool KeepHiddenBottom(const Target& t) {
  return !gBottomVisible && t.is_bottom && t.has_rendered;
}

bool gHasPackedDepthStencil = false;

Target& GetTarget(const uint32_t* regs) {
  const uint32_t dims = regs[kRegFramebufferDims];
  const uint32_t width = Bits(dims, 0, 11);
  const uint32_t height = Bits(dims, 12, 10) + 1;
  const uint32_t color_format = Bits(regs[kRegColorBufferFormat], 16, 3);
  const uint32_t depth_format = Bits(regs[kRegDepthBufferFormat], 0, 2);
  uint8_t* color = PhysicalPointer(regs[kRegColorBufferLoc] << 3,
                                   width * height * BytesPerPixel(color_format));
  uint8_t* depth = regs[kRegDepthBufferLoc]
                       ? PhysicalPointer(regs[kRegDepthBufferLoc] << 3, width * height * 2)
                       : nullptr;
  for (Target& t : gTargets) {
    if (t.color == color && t.width == width && t.height == height) {
      if (t.depth != depth || t.depth_format != depth_format) {
        static bool logged = false;
        LogOnce(&logged, "render target depth buffer changed", depth_format);
      }
      return t;
    }
  }
  Target t;
  t.color = color;
  t.depth = depth;
  t.width = width;
  t.height = height;
  // The game renders the top screen with 2x horizontal AA; draw it at 1x.
  t.scale_x = (width == 480 && height == 400) ? 2 : 1;
  t.fb_width = width / t.scale_x;
  t.fb_height = height;
  t.is_bottom = (width == 240 && height == 320);
  t.color_format = color_format;
  t.depth_format = depth_format;
  glGenTextures(1, &t.texture);
  glBindTexture(GL_TEXTURE_2D, t.texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, t.fb_width, t.fb_height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, nullptr);
  glGenFramebuffers(1, &t.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         t.texture, 0);
  glGenRenderbuffers(1, &t.depth_rb);
  glBindRenderbuffer(GL_RENDERBUFFER, t.depth_rb);
  if (gHasPackedDepthStencil) {
    glRenderbufferStorage(GL_RENDERBUFFER, 0x88F0 /* DEPTH24_STENCIL8_OES */,
                          t.fb_width, t.fb_height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, t.depth_rb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT,
                              GL_RENDERBUFFER, t.depth_rb);
  } else {
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, t.fb_width,
                          t.fb_height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, t.depth_rb);
  }
  RecordGlAlloc("render target allocate", t.fb_width, t.fb_height, color_format,
               t.fb_width * t.fb_height * 8);
  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    Fatal("render target incomplete", status);
  }
  RDebug::Printf(GAME_TAG " gpu target %ux%u (fb %ux%u) color 0x%08x format %u depth 0x%08x format %u",
                 width, height, t.fb_width, t.fb_height,
                 regs[kRegColorBufferLoc] << 3, color_format,
                 regs[kRegDepthBufferLoc] << 3, depth_format);
  gTargets.push_back(t);
  gGl.Invalidate();
  return gTargets.back();
}

void FillTargetsPair(uint32_t s0, uint32_t v0, uint32_t e0, uint32_t c0,
                     uint32_t s1, uint32_t v1, uint32_t e1, uint32_t c1,
                     bool* hit0, bool* hit1) {
  *hit0 = false;
  *hit1 = false;
  auto* host0 = (s0 && e0 > s0) ? reinterpret_cast<uint8_t*>(s0) : nullptr;
  auto* host1 = (s1 && e1 > s1) ? reinterpret_cast<uint8_t*>(s1) : nullptr;
  for (Target& t : gTargets) {
    const bool c0_hit = host0 && t.color == host0;
    const bool d0_hit = host0 && t.depth == host0;
    const bool c1_hit = host1 && t.color == host1;
    const bool d1_hit = host1 && t.depth == host1;
    if (c0_hit || d0_hit) {
      *hit0 = true;
    }
    if (c1_hit || d1_hit) {
      *hit1 = true;
    }
    if (!c0_hit && !d0_hit && !c1_hit && !d1_hit) {
      continue;
    }
    if (KeepHiddenBottom(t)) {
      continue;
    }
    GLbitfield mask = 0;
    gGl.BindFramebuffer(t.fbo);
    if (!gGl.scissor_mode_valid || gGl.scissor_enabled) {
      glDisable(GL_SCISSOR_TEST);
      gGl.scissor_mode_valid = true;
      gGl.scissor_enabled = false;
    }
    if (c0_hit || c1_hit) {
      const uint32_t val = c1_hit ? v1 : v0;
      uint8_t pixel[4];
      std::memcpy(pixel, &val, 4);
      uint8_t rgba[4];
      DecodePixel(t.color_format, pixel, rgba);
      if (!gGl.color_mask_valid || gGl.color_mask_bits != 0xF) {
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gGl.color_mask_valid = true;
        gGl.color_mask_bits = 0xF;
      }
      glClearColor(rgba[0] / 255.0f, rgba[1] / 255.0f, rgba[2] / 255.0f,
                   rgba[3] / 255.0f);
      mask |= GL_COLOR_BUFFER_BIT;
    }
    if (d0_hit || d1_hit) {
      const uint32_t val = d1_hit ? v1 : v0;
      const uint32_t ctl = d1_hit ? c1 : c0;
      float depth;
      uint32_t stencil = 0;
      if (ctl & 0x200) {  // D24S8
        depth = (val & 0xFFFFFF) / 16777215.0f;
        stencil = val >> 24;
      } else if (ctl & 0x100) {
        depth = (val & 0xFFFFFF) / 16777215.0f;
      } else {
        depth = (val & 0xFFFF) / 65535.0f;
      }
      if (!gGl.depth_mask_valid || !gGl.depth_mask_val) {
        glDepthMask(GL_TRUE);
        gGl.depth_mask_valid = true;
        gGl.depth_mask_val = true;
      }
      if (!gGl.stencil_wmask_valid || gGl.stencil_wmask_val != 0xFF) {
        glStencilMask(0xFF);
        gGl.stencil_wmask_valid = true;
        gGl.stencil_wmask_val = 0xFF;
      }
      glClearDepthf(depth);
      glClearStencil(static_cast<GLint>(stencil));
      mask |= GL_DEPTH_BUFFER_BIT |
              (gHasPackedDepthStencil ? GL_STENCIL_BUFFER_BIT : 0);
    }
    glClear(mask);
  }
}

bool TransferFromTarget(const uint32_t* command) {
  auto* src = reinterpret_cast<uint8_t*>(command[1]);
  for (const Target& t : gTargets) {
    if (t.color != src) {
      continue;
    }
    auto* dst = reinterpret_cast<uint8_t*>(command[2]);
    const bool flipped = command[5] & 1;
    for (Alias& a : gAliases) {
      if (a.addr == dst) {
        a.texture = t.texture;
        a.flipped = flipped;
        return true;
      }
    }
    RDebug::Printf(GAME_TAG " gpu display buffer 0x%08x shows target 0x%08x (%ux%u) flags 0x%x",
                   command[2], command[1], t.width, t.height, command[5]);
    gAliases.push_back({dst, t.texture, flipped});
    return true;
  }
  return false;
}

bool DisplayAlias(uint32_t addr, GLuint* texture, bool* flipped) {
  for (const Alias& a : gAliases) {
    if (a.addr == reinterpret_cast<uint8_t*>(addr)) {
      *texture = a.texture;
      *flipped = a.flipped;
      return true;
    }
  }
  return false;
}

}  // namespace ctr::gpu
