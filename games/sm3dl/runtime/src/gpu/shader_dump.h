// Writes generated GLSL to E:\sm3dl\shaders\ for tools/validate_shaders.py
// when config.ini sets dump_shaders=1.
#pragma once

#include <cstdint>
#include <string>

namespace sm3dl::gpu {

void EnableShaderDump();

// <key>.<extension>, written once per key.
void DumpShader(std::uint64_t key, const char* extension, const std::string& source);

// A shader the driver rejected or failed to draw, always written.
void DumpShader(const char* name, const std::string& source);

}  // namespace sm3dl::gpu
