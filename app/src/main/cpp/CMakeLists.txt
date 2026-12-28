cmake_minimum_required(VERSION 3.22.1)
project(tod_android LANGUAGES CXX)

if(NOT ANDROID OR NOT ANDROID_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "TOD Jersey requires an Android arm64-v8a toolchain.")
endif()

add_subdirectory(assets)

set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg")
set(FFMPEG_LIB_DIR "${FFMPEG_ROOT}/lib")
set(FFMPEG_INCLUDE_DIR "${FFMPEG_ROOT}/include")

foreach(component IN ITEMS avutil swresample avcodec avformat swscale)
    if(component STREQUAL "avutil")
        set(soname "libavutil.so.59")
    elseif(component STREQUAL "swresample")
        set(soname "libswresample.so.5")
    elseif(component STREQUAL "avcodec")
        set(soname "libavcodec.so.61")
    elseif(component STREQUAL "avformat")
        set(soname "libavformat.so.61")
    elseif(component STREQUAL "swscale")
        set(soname "libswscale.so.8")
    endif()
    if(NOT EXISTS "${FFMPEG_LIB_DIR}/${soname}")
        message(FATAL_ERROR "Missing FFmpeg runtime ${soname}; run scripts/build_ffmpeg_android.sh first.")
    endif()
    add_library(ffmpeg_${component} SHARED IMPORTED)
    set_target_properties(ffmpeg_${component} PROPERTIES
        IMPORTED_LOCATION "${FFMPEG_LIB_DIR}/${soname}"
        IMPORTED_SONAME "${soname}"
    )
endforeach()

add_library(tod_android SHARED
    engine/smoke_engine.cpp
    engine/bink_video_engine.cpp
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

target_include_directories(tod_android PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${FFMPEG_INCLUDE_DIR})
target_compile_options(tod_android PRIVATE -Wall -Wextra -Wpedantic)
target_link_options(tod_android PRIVATE "LINKER:-z,max-page-size=16384")
target_link_libraries(tod_android PRIVATE tod_archive_core ffmpeg_avformat ffmpeg_avcodec ffmpeg_swscale ffmpeg_swresample ffmpeg_avutil android log EGL GLESv3 m dl)
