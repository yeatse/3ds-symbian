#pragma once

#include <cstdint>
#include <string>

namespace oot3d::gpu {

// Only control bits enter the shader key. Colors, positions and lookup data
// live in the light texture so moving lights don't trigger recompilation.
struct LightingKey {
  std::uint32_t count, config, disable, absolute, selector, scale, order;
  std::uint32_t flags[8];
};

LightingKey ReadLights(const std::uint32_t* regs);
std::string LightSource(const LightingKey& key);

}  // namespace oot3d::gpu
