cmake_minimum_required(VERSION 3.28)
project(oot3d LANGUAGES CXX ASM)
include(SymbianApp)
include(SymbianGuestServices)
symbian_add_executable(oot3d
  src/main_symbian.cpp
  src/host_thread.cpp
  src/input.cpp
  src/controls.cpp
  src/loader.cpp
  src/engine_hooks.cpp
  src/stack_tls.cpp
  src/trampolines.S
  src/audio/audio_out.cpp
  src/audio/dsp_core.cpp
  src/gpu/gles2_backend.cpp
  src/gpu/lighting.cpp
  src/gpu/geometry.cpp
  src/gpu/pad_overlay.cpp
  src/gpu/perf_hud.cpp
  src/gpu/perf_stats.cpp src/cpu_profile.cpp
  src/gpu/block_stats.cpp src/gpu/merge_stats.cpp src/gpu/switch_bench.cpp
  src/gpu/pica_cmd.cpp
  src/gpu/renderer.cpp
  src/gpu/shader_dump.cpp
  src/gpu/tev_shader_gen.cpp
  src/gpu/texture.cpp
  src/gpu/transfer.cpp
  src/gpu/vshader_trans.cpp
  src/hle/ipc_router.cpp
  src/hle/kernel.cpp
  src/hle/memory.cpp
  src/hle/srv_apt.cpp
  src/hle/srv_cfg.cpp
  src/hle/srv_dsp.cpp
  src/hle/srv_fs.cpp
  src/hle/srv_gsp.cpp
  src/hle/srv_hid.cpp
  src/hle/srv_misc.cpp
  src/hle/svc_dispatch.cpp)
target_include_directories(oot3d PRIVATE src)
target_link_libraries(oot3d PRIVATE Symbian::FileServer Symbian::GlesDisplay
  Symbian::GLES2)
symbian_enable_pcm16(oot3d)
symbian_enable_volume_keys(oot3d)
symbian_enable_native_leaves(oot3d SOURCES src/audio/audio_out.cpp)
set_target_properties(oot3d PROPERTIES SYMBIAN_HEAP_MAX 134217728)

# Optimize all C++ translation units while keeping the SDK graphics ABI.
set_property(SOURCE
  src/main_symbian.cpp src/host_thread.cpp src/input.cpp src/controls.cpp
  src/loader.cpp src/stack_tls.cpp
  src/audio/dsp_core.cpp src/audio/audio_out.cpp
  src/gpu/gles2_backend.cpp src/gpu/lighting.cpp src/gpu/geometry.cpp
  src/gpu/pad_overlay.cpp src/gpu/perf_hud.cpp src/gpu/perf_stats.cpp src/cpu_profile.cpp
  src/gpu/block_stats.cpp src/gpu/merge_stats.cpp src/gpu/switch_bench.cpp src/gpu/pica_cmd.cpp src/gpu/renderer.cpp
  src/gpu/shader_dump.cpp src/gpu/tev_shader_gen.cpp src/gpu/texture.cpp
  src/gpu/transfer.cpp src/gpu/vshader_trans.cpp
  src/hle/ipc_router.cpp src/hle/kernel.cpp src/hle/memory.cpp
  src/hle/srv_apt.cpp src/hle/srv_cfg.cpp src/hle/srv_dsp.cpp
  src/hle/srv_fs.cpp src/hle/srv_gsp.cpp src/hle/srv_hid.cpp
  src/hle/srv_misc.cpp src/hle/svc_dispatch.cpp
  APPEND PROPERTY COMPILE_OPTIONS "-O2")

# Thumb-1 cannot encode VFP operations and slows tight 32-bit inner loops.
# Keep main_symbian.cpp and gles2_backend.cpp Thumb for SDK graphics ABI.
if(SYMBIAN_TARGET_FPU STREQUAL "vfpv2")
  set_property(SOURCE src/audio/dsp_core.cpp src/audio/audio_out.cpp
    src/gpu/renderer.cpp src/gpu/vshader_trans.cpp src/gpu/geometry.cpp
    src/gpu/texture.cpp src/gpu/transfer.cpp src/gpu/pica_cmd.cpp
    src/gpu/perf_stats.cpp src/gpu/block_stats.cpp src/gpu/merge_stats.cpp src/gpu/switch_bench.cpp
    src/gpu/lighting.cpp src/gpu/tev_shader_gen.cpp src/controls.cpp
    src/hle/memory.cpp src/hle/kernel.cpp src/hle/svc_dispatch.cpp
    src/hle/ipc_router.cpp src/hle/srv_dsp.cpp src/hle/srv_gsp.cpp
    src/hle/srv_fs.cpp
    APPEND PROPERTY COMPILE_OPTIONS "-marm")
endif()
