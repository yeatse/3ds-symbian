// Writes generated GLSL to E:\oot3d\shaders\ for tools/validate_shaders.py
// (SPEC M3 gate), when config.ini sets dump_shaders=1.
#pragma once

#include <cstdint>
#include <string>

namespace oot3d::gpu {

void EnableShaderDump();

// <key>.<extension>, written once per key.
void DumpShader(std::uint64_t key, const char* extension, const std::string& source);

// A shader the driver rejected, always written.
void DumpShader(const char* name, const std::string& source);

}  // namespace oot3d::gpu
