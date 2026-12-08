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

# CHOC (ISC) — header-only cross-platform WebView (WebView2 / WKWebView / WebKitGTK)
FetchContent_Declare(
    choc
    GIT_REPOSITORY https://github.com/Tracktion/choc.git
    GIT_TAG        80dac825ed75fc0d44dfe5cf79439f7b5344cbb4
    GIT_SHALLOW    TRUE
)
FetchContent_Populate(choc)

# Core DSP engine library (QuickJS-ng + cross-platform library fingerprinting)
add_library(up_engine STATIC
    src/engine/JSEngine.cpp
    src/engine/UPFingerprint.cpp
)
target_include_directories(up_engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/engine
)
target_link_libraries(up_engine PUBLIC qjs)
if(NOT MSVC)
    target_compile_options(qjs PRIVATE $<$<CONFIG:Release>:-O3>)
    target_compile_options(up_engine PRIVATE $<$<CONFIG:Release>:-O3>)
endif()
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

# Cross-platform REAPER CLAP plugin (UniversalPlugin.clap)
add_library(UniversalPlugin MODULE
    src/files/UPStore.cpp
    src/plugin/UPPlugin.cpp
    src/ui/UPEditor.cpp
)
target_include_directories(UniversalPlugin PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${choc_SOURCE_DIR}
)
target_link_libraries(UniversalPlugin PRIVATE up_engine clap)

if(WIN32)
    target_link_libraries(UniversalPlugin PRIVATE ole32 shell32 user32 gdi32 shlwapi version advapi32)
    if(MINGW)
        target_link_options(UniversalPlugin PRIVATE -static)
    endif()
    if(MSVC)
        target_compile_definitions(UniversalPlugin PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
    endif()
    set_target_properties(UniversalPlugin PROPERTIES
        PREFIX ""
        SUFFIX ".clap"
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
        LIBRARY_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}
        RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}
    )
elseif(APPLE)
    enable_language(OBJCXX)
    set_source_files_properties(src/ui/UPEditor.cpp PROPERTIES COMPILE_FLAGS "-x objective-c++ -fobjc-arc")
    target_link_libraries(UniversalPlugin PRIVATE
        "-framework Cocoa"
        "-framework WebKit"
    )
    set_target_properties(UniversalPlugin PROPERTIES
        BUNDLE TRUE
        BUNDLE_EXTENSION "clap"
        PREFIX ""
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.inkandswitch.universal-plugin.reaper"
        MACOSX_BUNDLE_BUNDLE_NAME "UniversalPlugin"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
        LIBRARY_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}
    )
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GTK3 REQUIRED gtk+-3.0)
    pkg_check_modules(WEBKIT REQUIRED webkit2gtk-4.1)
    target_include_directories(UniversalPlugin PRIVATE ${GTK3_INCLUDE_DIRS} ${WEBKIT_INCLUDE_DIRS})
    target_link_libraries(UniversalPlugin PRIVATE ${GTK3_LIBRARIES} ${WEBKIT_LIBRARIES} dl)
    set_target_properties(UniversalPlugin PROPERTIES
        PREFIX ""
        SUFFIX ".clap"
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
        LIBRARY_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}
    )
endif()

# Copy resources next to the built plugin (and inside the macOS .clap bundle)
if(APPLE)
    add_custom_command(TARGET UniversalPlugin POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/resources
            $<TARGET_BUNDLE_CONTENT_DIR:UniversalPlugin>/Resources
    )
else()
    add_custom_command(TARGET UniversalPlugin POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/resources
            ${CMAKE_BINARY_DIR}/resources
    )
endif()

# Dynamic CLAP host validation smoke test
add_executable(clap_smoke_test
    tests/clap_smoke_test.cpp
)
target_link_libraries(clap_smoke_test PRIVATE clap)
if(UNIX AND NOT APPLE)
    target_link_libraries(clap_smoke_test PRIVATE dl)
endif()
if(MINGW)
    target_link_options(clap_smoke_test PRIVATE -static)
endif()
set_target_properties(clap_smoke_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}
)
