# The runtime every game shares. A game's CMakeLists.txt sets its project name,
# includes this and calls
#   ctr_runtime(SOURCES <own sources> ARM <own sources to build as ARM code>)
set(CTR_COMMON ${CMAKE_CURRENT_LIST_DIR}/src)

function(ctr_runtime)
  cmake_parse_arguments(GAME "" "" "SOURCES;ARM" ${ARGN})
  set(target ${PROJECT_NAME})
  file(GLOB_RECURSE common CONFIGURE_DEPENDS
    ${CTR_COMMON}/*.cpp ${CTR_COMMON}/*.S)
  # The SDK takes sources from outside the project only in an adopted target.
  add_executable(${target} ${GAME_SOURCES} ${common})
  symbian_adopt_executable(${target})
  target_include_directories(${target} PRIVATE src ${CTR_COMMON})
  target_link_libraries(${target} PRIVATE Symbian::FileServer
    Symbian::GlesDisplay Symbian::GLES2
    "${SYMBIAN_SDK_PREFIX}/proxies/sensrvclient/sensrvclient.dso"
    "${SYMBIAN_SDK_PREFIX}/proxies/fbscli/fbscli.dso"
    "${SYMBIAN_SDK_PREFIX}/proxies/bitgdi/bitgdi.dso")
  target_link_options(${target} PRIVATE "--wrap=SymbianRuntimeAllocate")
  symbian_enable_pcm16(${target})
  symbian_enable_volume_keys(${target})
  symbian_enable_native_leaves(${target} SOURCES
    ${CTR_COMMON}/audio/audio_out.cpp ${CTR_COMMON}/motion.cpp
    ${CTR_COMMON}/gpu/text_bitmap.cpp)
  set_target_properties(${target} PROPERTIES SYMBIAN_HEAP_MAX 134217728)

  # Crash reports name the build they came from.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS symbian.toml)
  file(READ symbian.toml toml)
  if(NOT toml MATCHES "\nversion = [[]([0-9]+), ([0-9]+), ([0-9]+)[]]")
    message(FATAL_ERROR "symbian.toml has no version")
  endif()
  target_compile_definitions(${target} PRIVATE
    GAME_VERSION="${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")

  target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-O2>
    "-fdebug-prefix-map=${CTR_COMMON}=/symbian-src/common")

  # Thumb-1 cannot encode VFP operations and slows tight 32-bit inner loops.
  # Keep main_symbian.cpp and gles2_backend.cpp Thumb for SDK graphics ABI.
  if(SYMBIAN_TARGET_FPU STREQUAL "vfpv2")
    set(arm audio/dsp_core.cpp audio/audio_out.cpp controls.cpp
      gpu/transfer.cpp gpu/perf_stats.cpp gpu/stall_trace.cpp
      hle/memory.cpp hle/kernel.cpp hle/svc_dispatch.cpp hle/ipc_router.cpp
      hle/srv_dsp.cpp hle/srv_gsp.cpp hle/srv_y2r.cpp)
    list(TRANSFORM arm PREPEND ${CTR_COMMON}/)
    set_property(SOURCE ${arm} ${GAME_ARM}
      APPEND PROPERTY COMPILE_OPTIONS "-marm")
  endif()
endfunction()
