// PICA200 ETC1 tile reordering and vertical flip for GL_ETC1_RGB8_OES upload.
#pragma once

#include <cstdint>

namespace oot3d::gpu {

// Flips one 4x4 ETC1 block vertically and writes big-endian GL_ETC1_RGB8_OES
// bytes. Input is a little-endian 64-bit PICA200 block.
inline void FlipEtc1Block(std::uint64_t block, std::uint8_t* out) {
  std::uint32_t hi = static_cast<std::uint32_t>(block >> 32);
  std::uint32_t lo = static_cast<std::uint32_t>(block);

  // Reverse the 4-bit row order inside each of the eight column nibbles.
  lo = ((lo & 0xAAAAAAAAu) >> 1) | ((lo & 0x55555555u) << 1);
  lo = ((lo & 0xCCCCCCCCu) >> 2) | ((lo & 0x33333333u) << 2);

  if (hi & 1u) {
    const std::uint32_t tables = ((hi & 0xE0u) >> 3) | ((hi & 0x1Cu) << 3);
    if (hi & 2u) {
      std::uint32_t colors = 0;
      for (std::uint32_t shift = 8; shift <= 24; shift += 8) {
        const std::uint32_t byte = (hi >> shift) & 0xFFu;
        const int b0 = static_cast<int>(byte >> 3);
        const int d =
            static_cast<int>(static_cast<std::uint32_t>(byte & 7u) << 29) >> 29;
        int b1 = b0 + d;
        if (b1 < 0) {
          b1 = 0;
        } else if (b1 > 31) {
          b1 = 31;
        }
        // Clamp d == -4 to +3 on swap so both bases remain inside [0, 31],
        // avoiding ETC2 T/H/Planar mode collisions on ETC2-capable decoders.
        int nd = b0 - b1;
        if (nd < -4) {
          nd = -4;
        } else if (nd > 3) {
          nd = 3;
        }
        colors |= ((static_cast<std::uint32_t>(b1) << 3) |
                   (static_cast<std::uint32_t>(nd) & 7u))
                  << shift;
      }
      hi = colors | tables | 3u;
    } else {
      const std::uint32_t colors =
          ((hi & 0xF0F0F000u) >> 4) | ((hi & 0x0F0F0F00u) << 4);
      hi = colors | tables | 1u;
    }
  }

  // Use builtins so the freestanding SDK does not emit external memcpy calls.
  const std::uint32_t words[2] = {__builtin_bswap32(hi), __builtin_bswap32(lo)};
  __builtin_memcpy(out, words, 8);
}

// Reorders PICA200 8x8 ETC1 Morton tiles into bottom-to-top GL_ETC1_RGB8_OES
// row order. Width and height must be positive multiples of 8.
inline void DetileEtc1Flipped(const std::uint8_t* src, std::uint32_t width,
                              std::uint32_t height, std::uint8_t* out) {
  const std::uint32_t tiles_x = width / 8;
  const std::uint32_t tiles_y = height / 8;
  const std::uint32_t blocks_x = width / 4;
  const std::uint32_t blocks_y = height / 4;
  const std::uint32_t row_bytes = blocks_x * 8;

  for (std::uint32_t ty = 0; ty < tiles_y; ++ty) {
    std::uint8_t* top_row = out + (blocks_y - 1 - 2 * ty) * row_bytes;
    std::uint8_t* bot_row = out + (blocks_y - 2 - 2 * ty) * row_bytes;
    for (std::uint32_t tx = 0; tx < tiles_x; ++tx) {
      const std::uint8_t* tile = src + (ty * tiles_x + tx) * 32;
      std::uint64_t b0, b1, b2, b3;
      __builtin_memcpy(&b0, tile, 8);
      __builtin_memcpy(&b1, tile + 8, 8);
      __builtin_memcpy(&b2, tile + 16, 8);
      __builtin_memcpy(&b3, tile + 24, 8);
      const std::uint32_t bx = tx * 16;
      FlipEtc1Block(b0, top_row + bx);
      FlipEtc1Block(b1, top_row + bx + 8);
      FlipEtc1Block(b2, bot_row + bx);
      FlipEtc1Block(b3, bot_row + bx + 8);
    }
  }
}

}  // namespace oot3d::gpu
