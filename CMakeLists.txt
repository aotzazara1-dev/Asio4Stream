cmake_minimum_required(VERSION 3.20)
project(StreamASIO LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Statically link MSVC runtime so the DLL has zero external VC++ redistributable dependencies
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(StreamASIO_x64 SHARED
    src/dllmain.cpp
    src/stream_asio.cpp
    src/config.cpp
    src/wasapi_tap.cpp
    src/control_panel.cpp
    src/exports.def
)

target_include_directories(StreamASIO_x64 PRIVATE src)
target_compile_definitions(StreamASIO_x64 PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(StreamASIO_x64 PRIVATE
    ole32
    oleaut32
    advapi32
    user32
    gdi32
    comctl32
    shell32
    avrt
    mmdevapi
    ksuser
    uuid
)

set_target_properties(StreamASIO_x64 PROPERTIES
    PREFIX ""
    OUTPUT_NAME "StreamASIO_x64"
)

# Standalone verification tool to test COM loading, passthrough & Auto Zero-Echo selection
add_executable(StreamASIO_Check
    src/verify_tool.cpp
    src/wasapi_tap.cpp
)
target_include_directories(StreamASIO_Check PRIVATE src)
target_compile_definitions(StreamASIO_Check PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)
target_link_libraries(StreamASIO_Check PRIVATE
    ole32
    advapi32
    avrt
    mmdevapi
    ksuser
    uuid
)
