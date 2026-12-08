cmake_minimum_required(VERSION 3.20)
project(UniversalPluginReaper VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

include(FetchContent)

# QuickJS-ng (MIT) — cross-platform ES2023 engine with interrupt watchdog
set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    quickjs-ng
    GIT_REPOSITORY https://github.com/quickjs-ng/quickjs.git
    GIT_TAG        v0.18.0
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(quickjs-ng)

# CLAP (MIT) — cross-platform plugin ABI natively supported by REAPER
FetchContent_Declare(
    clap
    GIT_REPOSITORY https://github.com/free-audio/clap.git
    GIT_TAG        1.2.11
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(clap)

# Core DSP engine library (QuickJS-ng + cross-platform library fingerprinting)
add_library(up_engine STATIC
    src/engine/JSEngine.cpp
    src/engine/UPFingerprint.cpp
)
target_include_directories(up_engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/engine
)
target_link_libraries(up_engine PUBLIC qjs)
if(MSVC)
    target_compile_definitions(up_engine PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

# Headless renderer for DSP tests (parity with upstream uprender)
add_executable(uprender
    tools/uprender/main.cpp
)
target_link_libraries(uprender PRIVATE up_engine)
if(MINGW)
    target_link_options(uprender PRIVATE -static)
endif()
if(MSVC)
    target_compile_definitions(uprender PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()
set_target_properties(uprender PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}
)
