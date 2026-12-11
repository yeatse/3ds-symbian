cmake_minimum_required(VERSION 3.28)
project(oot3d LANGUAGES CXX ASM)
include(SymbianApp)
symbian_add_executable(oot3d
  src/main_symbian.cpp
  src/loader.cpp
  src/stack_tls.cpp
  src/trampolines.S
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
target_link_libraries(oot3d PRIVATE Symbian::FileServer)
set_target_properties(oot3d PROPERTIES SYMBIAN_HEAP_MAX 8388608)
