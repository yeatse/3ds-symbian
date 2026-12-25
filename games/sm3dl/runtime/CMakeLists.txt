cmake_minimum_required(VERSION 3.28)
project(sm3dl LANGUAGES CXX ASM)
include(SymbianApp)
include(SymbianGuestServices)
include(${CMAKE_CURRENT_SOURCE_DIR}/../../../common/runtime.cmake)

set(arm_sources
  src/gpu/fixed_function.cpp
  src/gpu/fog_table.cpp
  src/gpu/geometry.cpp
  src/gpu/index_clusters.cpp
  src/gpu/lighting.cpp
  src/gpu/pica_cmd.cpp
  src/gpu/position_bound.cpp
  src/gpu/program_cache.cpp
  src/gpu/render_target.cpp
  src/gpu/renderer.cpp
  src/gpu/tev_shader_gen.cpp
  src/gpu/texture.cpp
  src/gpu/uniforms.cpp
  src/gpu/vertex_specializer.cpp
  src/gpu/vertex_streams.cpp
  src/gpu/vshader_trans.cpp
  src/hle/srv_fs.cpp)
ctr_runtime(
  SOURCES
  src/game_patches.cpp
  src/gpu/gles2_backend.cpp
  src/gpu/program_warmup.cpp
  src/gpu/warmup_screen.cpp
  src/hle/srv_apt.cpp
  src/main_symbian.cpp
  ${arm_sources}
  ARM ${arm_sources})
