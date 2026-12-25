// Fixed-function state, set only where it differs from what GL already has.

#include "gpu/renderer_internal.h"

#include "runtime.h"

namespace sm3dl::gpu {

GlStateCache gGl;

namespace {

GLenum Compare(uint32_t func) {
  static const GLenum kFuncs[] = {GL_NEVER, GL_ALWAYS, GL_EQUAL,   GL_NOTEQUAL,
                                  GL_LESS,  GL_LEQUAL, GL_GREATER, GL_GEQUAL};
  return kFuncs[func & 7];
}

GLenum BlendFactor(uint32_t f) {
  static const GLenum kFactors[] = {
      GL_ZERO,           GL_ONE,
      GL_SRC_COLOR,      GL_ONE_MINUS_SRC_COLOR,
      GL_DST_COLOR,      GL_ONE_MINUS_DST_COLOR,
      GL_SRC_ALPHA,      GL_ONE_MINUS_SRC_ALPHA,
      GL_DST_ALPHA,      GL_ONE_MINUS_DST_ALPHA,
      GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR,
      GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA,
      GL_SRC_ALPHA_SATURATE};
  if (f > 14) {
    Fatal("unknown blend factor", f);
  }
  return kFactors[f];
}

GLenum BlendEquation(uint32_t e) {
  static bool logged = false;
  switch (e) {
    case 0:
      return GL_FUNC_ADD;
    case 1:
      return GL_FUNC_SUBTRACT;
    case 2:
      return GL_FUNC_REVERSE_SUBTRACT;
    default:
      LogOnce(&logged, "blend min/max drawn as add", e);
      return GL_FUNC_ADD;
  }
}

GLenum StencilOp(uint32_t op) {
  static const GLenum kOps[] = {GL_KEEP, GL_ZERO,   GL_REPLACE,   GL_INCR,
                                GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
  return kOps[op & 7];
}

// The game leaves blending on for opaque surfaces, as src * 1 + dst * 0.
bool Blends(const uint32_t* regs) {
  constexpr uint32_t kReplace = 0x01010000;
  return (regs[kRegColorOperation] & 0x100) &&
         (regs[kRegBlendFunc] & 0xFFFF0707) != kReplace;
}

}  // namespace

bool LeavesColor(const uint32_t* regs) {
  return !(regs[kRegColorOperation] & 0x100) &&
         Bits(regs[kRegLogicOp], 0, 4) == 6;
}

bool FailsClearedStencil(const uint32_t* regs) {
  const uint32_t test = regs[kRegStencilTest];
  if (gHasPackedDepthStencil || !(test & 1)) return false;
  const bool zero = !(Bits(test, 16, 8) & Bits(test, 24, 8));
  switch (Bits(test, 4, 3)) {  // reference against buffer
    case 0: return true;
    case 2: return !zero;
    case 3: return zero;
    case 4: return true;
    case 5: return !zero;
    case 6: return zero;
    default: return false;
  }
}

void SetFixedFunction(const uint32_t* regs, const Target& target) {
  // Viewport: half extents as float24, origin in pixels.
  const float half_w = Float24(regs[kRegViewportWidth]);
  const float half_h = Float24(regs[kRegViewportHeight]);
  const uint32_t xy = regs[kRegViewportXY];
  const int raw_vx = static_cast<int>(static_cast<int16_t>(Bits(xy, 0, 10) << 6) >> 6);
  const int vy = static_cast<int>(static_cast<int16_t>(Bits(xy, 16, 10) << 6) >> 6);
  const GLint vx = target.scale_x == 2
                       ? (raw_vx < 0 ? (raw_vx - 1) / 2 : raw_vx / 2)
                       : raw_vx;
  const GLsizei vw = target.scale_x == 2
                         ? static_cast<GLsizei>(half_w + 0.5f)
                         : static_cast<GLsizei>(half_w * 2 + 0.5f);
  const GLsizei vh = static_cast<GLsizei>(half_h * 2 + 0.5f);
  if (!gGl.viewport_valid || gGl.vx != vx || gGl.vy != vy || gGl.vw != vw ||
      gGl.vh != vh) {
    glViewport(vx, vy, vw, vh);
    gGl.vx = vx;
    gGl.vy = vy;
    gGl.vw = vw;
    gGl.vh = vh;
    gGl.viewport_valid = true;
  }

  const uint32_t cull_bits = Bits(regs[kRegCullMode], 0, 2);
  const uint8_t desired_cull =
      (cull_bits == 1 || cull_bits == 2) ? static_cast<uint8_t>(cull_bits) : 0;
  if (!gGl.cull_valid || gGl.cull_mode != desired_cull) {
    if (desired_cull == 0) {
      glDisable(GL_CULL_FACE);
    } else {
      if (!gGl.cull_valid || gGl.cull_mode == 0) {
        glEnable(GL_CULL_FACE);
      }
      glCullFace(desired_cull == 1 ? GL_FRONT : GL_BACK);
    }
    gGl.cull_mode = desired_cull;
    gGl.cull_valid = true;
  }
  if (!gGl.front_face_ccw) {
    glFrontFace(GL_CCW);
    gGl.front_face_ccw = true;
  }

  const uint32_t scissor = Bits(regs[kRegScissorMode], 0, 2);
  if (scissor == 3) {
    const uint32_t pos = regs[kRegScissorPos];
    const uint32_t dim = regs[kRegScissorDim];
    const int x1 = Bits(pos, 0, 10), y1 = Bits(pos, 16, 10);
    const int x2 = Bits(dim, 0, 10), y2 = Bits(dim, 16, 10);
    const GLint sx = target.scale_x == 2 ? (x1 >> 1) : x1;
    const int sx2 = target.scale_x == 2 ? (x2 >> 1) : x2;
    const GLsizei sw = sx2 >= sx ? (sx2 - sx + 1) : 0;
    const GLsizei sh = y2 - y1 + 1;
    if (!gGl.scissor_mode_valid || !gGl.scissor_enabled) {
      glEnable(GL_SCISSOR_TEST);
      gGl.scissor_mode_valid = true;
      gGl.scissor_enabled = true;
    }
    if (!gGl.scissor_box_valid || gGl.sx != sx || gGl.sy != y1 ||
        gGl.sw != sw || gGl.sh != sh) {
      glScissor(sx, y1, sw, sh);
      gGl.sx = sx;
      gGl.sy = y1;
      gGl.sw = sw;
      gGl.sh = sh;
      gGl.scissor_box_valid = true;
    }
  } else {
    static bool logged = false;
    if (scissor == 1) {
      LogOnce(&logged, "exclusive scissor ignored", scissor);
    }
    if (!gGl.scissor_mode_valid || gGl.scissor_enabled) {
      glDisable(GL_SCISSOR_TEST);
      gGl.scissor_mode_valid = true;
      gGl.scissor_enabled = false;
    }
  }

  const uint32_t mask = regs[kRegDepthColorMask];
  const bool color_write = regs[kRegColorBufferWrite] & 0xF;
  const bool depth_write = regs[kRegDepthBufferWrite] & 3;
  const uint8_t cmask =
      color_write && !LeavesColor(regs) && gDepthUse != DepthUse::kWriteOnly
          ? static_cast<uint8_t>((mask >> 8) & 0xF)
          : 0;
  if (!gGl.color_mask_valid || gGl.color_mask_bits != cmask) {
    glColorMask(cmask & 1, cmask & 2, cmask & 4, cmask & 8);
    gGl.color_mask_bits = cmask;
    gGl.color_mask_valid = true;
  }
  const bool depth_enable = (mask & 1) != 0;
  if (!gGl.depth_test_valid || gGl.depth_test_enabled != depth_enable) {
    if (depth_enable) {
      glEnable(GL_DEPTH_TEST);
    } else {
      glDisable(GL_DEPTH_TEST);
    }
    gGl.depth_test_enabled = depth_enable;
    gGl.depth_test_valid = true;
  }
  if (depth_enable) {
    const uint8_t dfunc = gDepthUse == DepthUse::kFarthest
                              ? 5  // less or equal
                              : static_cast<uint8_t>(Bits(mask, 4, 3));
    if (!gGl.depth_func_valid || gGl.depth_func_val != dfunc) {
      glDepthFunc(Compare(dfunc));
      gGl.depth_func_val = dfunc;
      gGl.depth_func_valid = true;
    }
  }
  const bool dmask = depth_write && (mask & 0x1000) &&
                     (gDepthUse == DepthUse::kNormal || gDepthUse == DepthUse::kWriteOnly);
  if (!gGl.depth_mask_valid || gGl.depth_mask_val != dmask) {
    glDepthMask(dmask);
    gGl.depth_mask_val = dmask;
    gGl.depth_mask_valid = true;
  }

  const uint32_t stencil = regs[kRegStencilTest];
  const bool stencil_enable = (stencil & 1) && target.depth_format == 3 &&
                              gHasPackedDepthStencil;
  if (!gGl.stencil_mode_valid || gGl.stencil_enabled != stencil_enable) {
    if (stencil_enable) {
      glEnable(GL_STENCIL_TEST);
    } else {
      glDisable(GL_STENCIL_TEST);
    }
    gGl.stencil_enabled = stencil_enable;
    gGl.stencil_mode_valid = true;
  }
  if (stencil_enable) {
    const uint32_t sfunc_reg = stencil & 0xFFFF0070u;
    if (!gGl.stencil_func_valid || gGl.stencil_func_reg != sfunc_reg) {
      glStencilFunc(Compare(Bits(stencil, 4, 3)), Bits(stencil, 16, 8),
                    Bits(stencil, 24, 8));
      gGl.stencil_func_reg = sfunc_reg;
      gGl.stencil_func_valid = true;
    }
    const uint32_t smask = depth_write ? Bits(stencil, 8, 8) : 0;
    if (!gGl.stencil_wmask_valid || gGl.stencil_wmask_val != smask) {
      glStencilMask(smask);
      gGl.stencil_wmask_val = smask;
      gGl.stencil_wmask_valid = true;
    }
    const uint32_t op = regs[kRegStencilOp] & 0x777u;
    if (!gGl.stencil_op_valid || gGl.stencil_op_reg != op) {
      glStencilOp(StencilOp(Bits(op, 0, 3)), StencilOp(Bits(op, 4, 3)),
                  StencilOp(Bits(op, 8, 3)));
      gGl.stencil_op_reg = op;
      gGl.stencil_op_valid = true;
    }
  }

  const uint32_t operation = regs[kRegColorOperation];
  if (Bits(operation, 0, 2) != 0) {
    static bool logged = false;
    LogOnce(&logged, "fragment operation mode", Bits(operation, 0, 2));
  }
  const bool blend_enable = Blends(regs);
  if (!gGl.blend_mode_valid || gGl.blend_enabled != blend_enable) {
    if (blend_enable) {
      glEnable(GL_BLEND);
    } else {
      glDisable(GL_BLEND);
    }
    gGl.blend_enabled = blend_enable;
    gGl.blend_mode_valid = true;
  }
  if (blend_enable) {
    const uint32_t blend = regs[kRegBlendFunc];
    if (!gGl.blend_func_valid || gGl.blend_func_reg != blend) {
      glBlendEquationSeparate(BlendEquation(Bits(blend, 0, 3)),
                              BlendEquation(Bits(blend, 8, 3)));
      glBlendFuncSeparate(
          BlendFactor(Bits(blend, 16, 4)), BlendFactor(Bits(blend, 20, 4)),
          BlendFactor(Bits(blend, 24, 4)), BlendFactor(Bits(blend, 28, 4)));
      gGl.blend_func_reg = blend;
      gGl.blend_func_valid = true;
    }
    const uint32_t bcol = regs[kRegBlendColor];
    if (!gGl.blend_color_valid || gGl.blend_color_reg != bcol) {
      GLfloat color[4];
      Rgba(bcol, color);
      glBlendColor(color[0], color[1], color[2], color[3]);
      gGl.blend_color_reg = bcol;
      gGl.blend_color_valid = true;
    }
  } else if (!(operation & 0x100)) {
    const uint32_t logic = Bits(regs[kRegLogicOp], 0, 4);
    if (logic != 3 && logic != 6) {  // copy, no-op
      static bool logged = false;
      LogOnce(&logged, "logic op drawn as copy", logic);
    }
  }
}

bool OrderIndependent(const uint32_t* regs) {
  const uint32_t depth = regs[kRegDepthColorMask];
  const uint32_t func = Bits(depth, 4, 3);
  return !Blends(regs) && !(regs[kRegStencilTest] & 1) && (depth & 1) && (depth & 0x1000) &&
         (func == 4 || func == 6);
}

}  // namespace sm3dl::gpu
