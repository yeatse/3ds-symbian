cmake_minimum_required(VERSION 3.28)
project(sm3dl LANGUAGES CXX ASM)
include(SymbianApp)
include(SymbianGuestServices)
symbian_add_executable(sm3dl
  src/main_symbian.cpp
  src/host_thread.cpp
  src/input.cpp
  src/controls.cpp
  src/cpu_profile.cpp
  src/crash_report.cpp
  src/game_patches.cpp
  src/loader.cpp
  src/menu.cpp
  src/motion.cpp
  src/stack_tls.cpp
  src/trampolines.S
  src/audio/audio_out.cpp
  src/audio/dsp_core.cpp
  src/gpu/gles2_backend.cpp
  src/gpu/lighting.cpp
  src/gpu/geometry.cpp
  src/gpu/index_clusters.cpp
  src/gpu/menu_overlay.cpp
  src/gpu/pad_overlay.cpp
  src/gpu/perf_hud.cpp
  src/gpu/perf_stats.cpp
  src/gpu/program_warmup.cpp
  src/gpu/stall_trace.cpp
  src/gpu/text_bitmap.cpp
  src/gpu/warmup_screen.cpp
  src/gpu/pica_cmd.cpp
  src/gpu/position_bound.cpp
  src/gpu/fog_table.cpp
  src/gpu/renderer.cpp
  src/gpu/render_target.cpp
  src/gpu/program_cache.cpp
  src/gpu/uniforms.cpp
  src/gpu/fixed_function.cpp
  src/gpu/vertex_streams.cpp
  src/gpu/shader_dump.cpp
  src/gpu/tev_shader_gen.cpp
  src/gpu/texture.cpp
  src/gpu/transfer.cpp
  src/gpu/vertex_specializer.cpp
  src/gpu/vshader_trans.cpp
  src/hle/ipc_router.cpp
  src/hle/kernel.cpp
  src/hle/memory.cpp
  src/hle/srv_apt.cpp
  src/hle/srv_cecd.cpp
  src/hle/srv_cfg.cpp
  src/hle/srv_dsp.cpp
  src/hle/srv_fs.cpp
  src/hle/srv_gsp.cpp
  src/hle/srv_hid.cpp
  src/hle/srv_mic.cpp
  src/hle/srv_misc.cpp
  src/hle/srv_y2r.cpp
  src/hle/svc_dispatch.cpp)
target_include_directories(sm3dl PRIVATE src)
target_link_libraries(sm3dl PRIVATE Symbian::FileServer Symbian::GlesDisplay
  Symbian::GLES2)
symbian_enable_pcm16(sm3dl)
symbian_enable_volume_keys(sm3dl)
symbian_enable_native_leaves(sm3dl SOURCES src/audio/audio_out.cpp src/motion.cpp
  src/gpu/text_bitmap.cpp)
target_link_libraries(sm3dl PRIVATE
  "${SYMBIAN_SDK_PREFIX}/proxies/sensrvclient/sensrvclient.dso"
  "${SYMBIAN_SDK_PREFIX}/proxies/fbscli/fbscli.dso"
  "${SYMBIAN_SDK_PREFIX}/proxies/bitgdi/bitgdi.dso")
set_target_properties(sm3dl PROPERTIES SYMBIAN_HEAP_MAX 134217728)

# Crash reports name the build they came from.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS symbian.toml)
file(READ symbian.toml SM3DL_TOML)
if(NOT SM3DL_TOML MATCHES "\nversion = [[]([0-9]+), ([0-9]+), ([0-9]+)[]]")
  message(FATAL_ERROR "symbian.toml has no version")
endif()
target_compile_definitions(sm3dl PRIVATE
  SM3DL_VERSION="${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")

target_compile_options(sm3dl PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-O2>)

# Thumb-1 cannot encode VFP operations and slows tight 32-bit inner loops.
# Keep main_symbian.cpp and gles2_backend.cpp Thumb for SDK graphics ABI.
if(SYMBIAN_TARGET_FPU STREQUAL "vfpv2")
  set_property(SOURCE src/audio/dsp_core.cpp src/audio/audio_out.cpp
    src/gpu/renderer.cpp src/gpu/render_target.cpp src/gpu/program_cache.cpp src/gpu/uniforms.cpp
    src/gpu/fixed_function.cpp src/gpu/vertex_streams.cpp src/gpu/vshader_trans.cpp src/gpu/geometry.cpp src/gpu/position_bound.cpp
    src/gpu/index_clusters.cpp src/gpu/vertex_specializer.cpp
    src/gpu/texture.cpp src/gpu/transfer.cpp src/gpu/pica_cmd.cpp src/gpu/fog_table.cpp
    src/gpu/perf_stats.cpp src/gpu/stall_trace.cpp src/gpu/lighting.cpp src/gpu/tev_shader_gen.cpp src/controls.cpp
    src/hle/memory.cpp src/hle/kernel.cpp src/hle/svc_dispatch.cpp
    src/hle/ipc_router.cpp src/hle/srv_dsp.cpp src/hle/srv_gsp.cpp
    src/hle/srv_fs.cpp src/hle/srv_y2r.cpp
    APPEND PROPERTY COMPILE_OPTIONS "-marm")
endif()
