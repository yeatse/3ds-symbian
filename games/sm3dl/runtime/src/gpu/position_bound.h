// Draw-level culling from a vertex shader's position computation. The
// instructions that feed the clip-space position are extracted once per
// program; per draw they run on a few points of the position attribute's
// bounding box. Only position chains that are affine in one input register
// qualify, so the box's corners bound every transformed vertex.
#pragma once

#include <cstdint>
#include <vector>

#include "gpu/vshader_trans.h"

namespace sm3dl::gpu {

// Scan in the storage type, converting integer extrema only once. The
// common xyz layout has a fixed trip count so the six extrema stay local.
template <typename Load>
void ScanBounds(const std::uint8_t* data, std::uint32_t stride,
                std::uint32_t vertices, std::uint32_t size, Load load,
                float mn[3], float mx[3]) {
  auto scan = [&]<unsigned N>() {
    const unsigned components = N ? N : size;
    using Scalar = decltype(load(data, 0));
    Scalar lo[3], hi[3];
    for (unsigned i = 0; i < components; ++i) {
      lo[i] = hi[i] = load(data, i);
    }
    for (std::uint32_t v = 1; v < vertices; ++v) {
      data += stride;
      if (vertices - v > 8) {
        __builtin_prefetch(data + stride * 8, 0, 0);
      }
      for (unsigned i = 0; i < components; ++i) {
        const Scalar x = load(data, i);
        lo[i] = x < lo[i] ? x : lo[i];
        hi[i] = x > hi[i] ? x : hi[i];
      }
    }
    for (unsigned i = 0; i < components; ++i) {
      mn[i] = static_cast<float>(lo[i]);
      mx[i] = static_cast<float>(hi[i]);
    }
  };
  if (size == 3) {
    scan.template operator()<3>();
  } else {
    scan.template operator()<0>();
  }
}

struct PositionSlice {
  struct Op {
    std::uint8_t op = 0, dest = 0, mask = 0, sources = 0;
    std::uint8_t src[3]{}, negate[3]{}, lane[3][4]{};
  };
  // The code flattened per destination lane into sums of products, each an
  // input-dependent value times a constant (a uniform, a constant temporary
  // or 1). Nonlinear steps act on constants only and run code[op].
  struct Term {
    std::uint8_t x = 0, x_lane = 0, k = 0, k_lane = 0;
    float sign = 1;
  };
  struct Step {
    std::uint8_t dest = 0, lane = 0, terms = 0, op = 0;
    std::uint16_t first = 0;
    bool nonlinear = false, last = false;  // last: the op's results are stored
  };
  std::vector<Op> code;
  std::vector<Term> terms;
  std::vector<Step> steps;
  std::vector<std::uint8_t> scratch;  // temporaries and outputs the code touches
  std::uint8_t input = 0;  // input register holding the position attribute
  std::uint8_t out[4]{};   // register file slot of clip x, y, z, w
  std::uint8_t out_lane[4]{};
  bool valid = false;
};

// path: the vertex selector branch the program was specialized for.
PositionSlice ExtractPositionSlice(const VertexShaderKey& key);

enum class Coverage { Visible, Outside, Small };

// Negative throughout the box proves that every visible fragment is on
// the white part of the linearly filtered fog texture, even across W=0.
struct FogPlane {
  float z = 0, w = 0;
  bool clear = false;
};

// Clip-space x, y, z, w over the box as {constant, x, y, z}: affine in the
// box's own 0..1 coordinates. The unit box gives them in input coordinates.
// Returns false if any is not finite.
bool ClipOfBox(const PositionSlice& slice, const float (*uniforms)[4],
               const float lo[3], const float hi[3], float out[4][4]);

// The register rows whose dot products with the position attribute are clip x,
// y, z and w, when that is all the program does. Rows are numbered as in `key`.
bool FindClipRows(const VertexShaderKey& key, const PositionSlice& slice,
                  std::uint8_t rows[4]);

// ClipOfBox for such rows, stored as {x, y, z, constant}.
bool ClipOfRows(const float* const rows[4], const float lo[3],
                const float hi[3], float out[4][4]);

Coverage ClassifyClip(const float clip[4][4], std::uint32_t small_px,
                      FogPlane* fog = nullptr);

// lo/hi bound the input register's xyz; w is 1. small_px is the largest
// projected box, in 400x240 top-screen pixels, that counts as Small; 0
// disables that test.
Coverage ClassifyBox(const PositionSlice& slice, const float (*uniforms)[4],
                     const float lo[3], const float hi[3], std::uint32_t small_px,
                     FogPlane* fog = nullptr);

}  // namespace sm3dl::gpu
