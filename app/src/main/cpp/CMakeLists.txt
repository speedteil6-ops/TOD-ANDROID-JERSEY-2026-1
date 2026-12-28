cmake_minimum_required(VERSION 3.22.1)
project(tod_android LANGUAGES CXX)

if(NOT ANDROID OR NOT ANDROID_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "TOD Jersey requires an Android arm64-v8a toolchain.")
endif()

add_subdirectory(assets)

add_library(tod_android SHARED
    engine/smoke_engine.cpp
    engine/gles_mesh_buffer.cpp
    platform/egl_session.cpp
    platform/jni_bridge.cpp
    platform/render_thread.cpp
)

set_target_properties(tod_android PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
)

target_include_directories(tod_android PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(tod_android PRIVATE -Wall -Wextra -Wpedantic)
target_link_options(tod_android PRIVATE "LINKER:-z,max-page-size=16384")
target_link_libraries(tod_android PRIVATE tod_archive_core android log EGL GLESv3)
