cmake_minimum_required(VERSION 3.28)
project(oot3d LANGUAGES CXX ASM)
include(SymbianApp)
symbian_add_executable(oot3d src/main_symbian.cpp)
target_include_directories(oot3d PRIVATE src)
set(SYMBIAN_ENABLE_ABSEIL_STATUS ON CACHE BOOL "Required by this app" FORCE)
set(SYMBIAN_ENABLE_TIMER_TASKS ON CACHE BOOL "Required by this app" FORCE)
if(NOT TARGET Symbian::AbseilStatusOr OR NOT TARGET Symbian::Stackless OR
   NOT EXISTS "${SYMBIAN_SDK_PREFIX}/cmake/modern_cpp.h")
  message(FATAL_ERROR
    "This app requires modern C++, Abseil Status and timer tasks; "
    "update the SDK")
endif()
target_link_libraries(oot3d PRIVATE Symbian::WindowServer Symbian::Gdi
  Symbian::AbseilStatusOr Symbian::Stackless)
target_compile_definitions(oot3d PRIVATE
  SYMBIAN_ENABLE_ABSEIL_STATUS=1 SYMBIAN_ENABLE_TIMER_TASKS=1)
set(modern_cpp "${SYMBIAN_SDK_PREFIX}/cmake/modern_cpp.h")
target_compile_options(oot3d PRIVATE
  "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include \"${modern_cpp}\">")
