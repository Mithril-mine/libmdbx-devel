# The memory-model litmus probe (probe/README.md): a standalone
# single-source binary. This project file exists only so the Windows legs
# of .github/workflows/probe-memory-model.yml can compile it the repo's
# MSVC way -- CMake with the Visual Studio generator locates cl.exe
# itself, no vcvars step (the same pattern the ci-windows registry cells
# build with, tests/ci/config.json: the win-msvc/win-cxx `-A ARM64`
# cells). The Linux leg compiles the source directly with g++ and does
# not go through this file.
cmake_minimum_required(VERSION 3.16)
project(memory-model-litmus LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# cl.exe compiles by file extension and does not know `.c++` (the repo's
# source naming rule): hand it a byte-identical `.cpp` copy.
configure_file(memory-model-litmus.c++ memory-model-litmus.cpp COPYONLY)
add_executable(memory-model-litmus
               ${CMAKE_CURRENT_BINARY_DIR}/memory-model-litmus.cpp)
