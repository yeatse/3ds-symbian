cmake_minimum_required(VERSION 3.28)
project(oot3d_selftest LANGUAGES CXX ASM)
include(SymbianApp)
symbian_add_executable(oot3d_selftest src/selftest.cpp)
