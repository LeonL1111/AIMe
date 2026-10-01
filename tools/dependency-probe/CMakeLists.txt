cmake_minimum_required(VERSION 3.25...3.31)
project(AIMeDependencyProbe LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../shared/third_party"
    "${CMAKE_CURRENT_BINARY_DIR}/dependencies")
add_executable(AIMeDependencyProbe main.cpp)
target_link_libraries(AIMeDependencyProbe PRIVATE MINIZIP::minizip spdlog::spdlog)
enable_testing()
add_test(NAME AIMeDependencyProbe COMMAND AIMeDependencyProbe
    "${CMAKE_CURRENT_BINARY_DIR}/fixtures/store.zip"
    "${CMAKE_CURRENT_BINARY_DIR}/fixtures/deflate.zip"
    "${CMAKE_CURRENT_BINARY_DIR}/fixtures/bzip2.zip"
    "${CMAKE_CURRENT_BINARY_DIR}/fixtures/lzma.zip"
    "${CMAKE_CURRENT_BINARY_DIR}/fixtures/zstd.zip")
