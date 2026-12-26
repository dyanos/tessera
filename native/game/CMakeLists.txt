cmake_minimum_required(VERSION 3.24)
project(TesseraGame LANGUAGES C)

include(FetchContent)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
FetchContent_Declare(raylib
    URL https://codeload.github.com/raysan5/raylib/tar.gz/refs/tags/5.5
    URL_HASH SHA256=aea98ecf5bc5c5e0b789a76de0083a21a70457050ea4cc2aec7566935f5e258e
)
FetchContent_Declare(raygui
    URL https://codeload.github.com/raysan5/raygui/tar.gz/refs/tags/4.0
    URL_HASH SHA256=299c8fcabda68309a60dc858741b76c32d7d0fc533cdc2539a55988cee236812
    SOURCE_SUBDIR src
)
FetchContent_MakeAvailable(raylib raygui)

add_library(TesseraGame SHARED game.c)
target_compile_features(TesseraGame PRIVATE c_std_11)
target_include_directories(TesseraGame PRIVATE "${raygui_SOURCE_DIR}/src")
target_link_libraries(TesseraGame PRIVATE raylib)
