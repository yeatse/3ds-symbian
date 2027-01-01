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
  src/gpu/compile_probe.cpp
  src/gpu/program_warmup.cpp
  src/gpu/warmup_screen.cpp
  src/hle/srv_apt.cpp
  src/main_symbian.cpp
  ${arm_sources}
  ARM ${arm_sources})

# Program lists hold what these files generate, and say so with this hash.
set(generator)
foreach(name derived_rows.h lighting.h pica_regs.h tev_shader_gen.cpp
    tev_shader_gen.h vertex_specializer.cpp vertex_specializer.h vshader_trans.cpp
    vshader_trans.h)
  file(SHA256 ${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/${name} hash)
  string(APPEND generator ${hash})
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/${name})
endforeach()
string(SHA256 generator "${generator}")
string(SUBSTRING ${generator} 0 8 generator)
set_property(SOURCE src/gpu/program_cache.cpp
  APPEND PROPERTY COMPILE_DEFINITIONS CTR_GENERATOR=0x${generator}u)
