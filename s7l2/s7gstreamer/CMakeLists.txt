# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

# Opt-in GStreamer media adapters (0.3.0 gate H6), built against an installed
# S7 SDK. The main S7 build never depends on GStreamer.
#   - libs7gstreamer-provider: hardware provider module, backend "gstreamer",
#     for saved AudioSource/AudioSink diagrams (s7hw --provider-library).
#   - s7gst-video: whole-frame host binding GStreamer frames to a saved
#     PackedFrameSource model and its Gray8 output.
cmake_minimum_required(VERSION 3.20)
project(s7gstreamer VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)

include(GNUInstallDirs)
find_package(s7hardware 0.3 CONFIG REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GST REQUIRED IMPORTED_TARGET gstreamer-1.0>=1.24 gstreamer-base-1.0>=1.24
                  gstreamer-app-1.0>=1.24 gstreamer-audio-1.0>=1.24 gstreamer-video-1.0>=1.24)

set(s7gst_warnings -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
add_library(s7gst_common STATIC src/gst_common.cpp)
set_target_properties(s7gst_common PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(s7gst_common PUBLIC src)
target_link_libraries(s7gst_common PUBLIC PkgConfig::GST)
target_compile_options(s7gst_common PRIVATE ${s7gst_warnings})

add_library(s7gstreamer_provider MODULE src/audio_provider.cpp src/realtime_threads.cpp)
set_target_properties(s7gstreamer_provider PROPERTIES PREFIX "lib" OUTPUT_NAME "s7gstreamer-provider")
target_link_libraries(s7gstreamer_provider PRIVATE s7gst_common s7::s7hardware)
# GS-A2 live duplex (pipewiresrc/pipewiresink) reads the PipeWire registry for
# same-clock evidence through the SDK's native PipeWire query interface.
if(TARGET s7::s7audio_pipewire)
    pkg_check_modules(S7GST_PIPEWIRE IMPORTED_TARGET libpipewire-0.3>=0.3.65)
endif()
if(TARGET PkgConfig::S7GST_PIPEWIRE)
    target_sources(s7gstreamer_provider PRIVATE src/live_pipewire.cpp)
    target_link_libraries(s7gstreamer_provider PRIVATE s7::s7audio_pipewire PkgConfig::S7GST_PIPEWIRE)
    target_compile_definitions(s7gstreamer_provider PRIVATE S7GST_HAVE_PIPEWIRE=1)
else()
    message(STATUS "GStreamer live duplex (GS-A2) requires a PipeWire-enabled S7 SDK and libpipewire development files")
endif()
target_compile_options(s7gstreamer_provider PRIVATE ${s7gst_warnings})
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # GStreamer keeps process-wide threads and type registrations; it cannot be
    # unloaded safely. Unloading the provider module leaves its code mapped.
    target_link_options(s7gstreamer_provider PRIVATE "LINKER:-z,nodelete")
    set_target_properties(s7gstreamer_provider PROPERTIES INSTALL_RPATH "$ORIGIN/../..")
endif()
install(TARGETS s7gstreamer_provider LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/s7/providers)

# The frame binding interface is header-only (s7video/packed_frame.hpp).
add_executable(s7gst_video src/s7gst_video.cpp src/packed_capture.cpp src/video_bridge.cpp src/realtime_threads.cpp)
set_target_properties(s7gst_video PROPERTIES OUTPUT_NAME "s7gst-video")
target_link_libraries(s7gst_video PRIVATE s7gst_common s7::s7plugins s7::s7packed_frame s7::s7hardware)
target_compile_options(s7gst_video PRIVATE ${s7gst_warnings})
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_target_properties(s7gst_video PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
endif()
install(TARGETS s7gst_video RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES examples/gs_a1_identity.s7diagram examples/gs_a1_gain.s7diagram examples/gs_a1_delay.s7diagram
    examples/gs_v2_camera.s7diagram
    DESTINATION ${CMAKE_INSTALL_DATADIR}/s7/examples/gstreamer)

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_program(S7GST_S7HW s7hw HINTS ${CMAKE_PREFIX_PATH} PATH_SUFFIXES bin REQUIRED)
    find_program(S7GST_VIDEO_RECORDER s7video_record HINTS ${CMAKE_PREFIX_PATH} PATH_SUFFIXES bin)
    find_file(S7GST_VIDEO_PLUGIN libs7video-elements.so HINTS ${CMAKE_PREFIX_PATH}
              PATH_SUFFIXES ${CMAKE_INSTALL_LIBDIR}/s7/plugins lib/s7/plugins lib64/s7/plugins)

    add_executable(s7gst_audio_smoke tests/audio_smoke.cpp)
    target_link_libraries(s7gst_audio_smoke PRIVATE s7::s7hardware)
    target_compile_options(s7gst_audio_smoke PRIVATE ${s7gst_warnings} -UNDEBUG)
    add_dependencies(s7gst_audio_smoke s7gstreamer_provider)
    add_test(NAME s7gst_audio_provider COMMAND s7gst_audio_smoke $<TARGET_FILE:s7gstreamer_provider>)

    add_executable(s7gst_live_smoke tests/live_smoke.cpp)
    target_include_directories(s7gst_live_smoke PRIVATE src)
    target_link_libraries(s7gst_live_smoke PRIVATE s7::s7hardware PkgConfig::GST)
    target_compile_options(s7gst_live_smoke PRIVATE ${s7gst_warnings} -UNDEBUG)
    add_dependencies(s7gst_live_smoke s7gstreamer_provider)
    add_test(NAME s7gst_live COMMAND s7gst_live_smoke $<TARGET_FILE:s7gstreamer_provider>)

    find_file(S7GST_TEST_PCM stereo.pcm16.txt HINTS ${CMAKE_PREFIX_PATH}
              PATH_SUFFIXES ${CMAKE_INSTALL_DATADIR}/s7/education/mit-audio/AU02)
    if(S7GST_TEST_PCM)
        add_test(NAME s7gst_gs_a1 COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/gs_a1.py
            ${S7GST_S7HW} $<TARGET_FILE:s7gstreamer_provider> ${CMAKE_CURRENT_SOURCE_DIR}/examples ${S7GST_TEST_PCM})
    endif()

    add_executable(s7gst_call_smoke tests/call_smoke.cpp)
    target_link_libraries(s7gst_call_smoke PRIVATE s7gst_common)
    target_compile_options(s7gst_call_smoke PRIVATE ${s7gst_warnings} -UNDEBUG)
    add_test(NAME s7gst_call COMMAND s7gst_call_smoke)

    add_executable(s7gst_video_bridge_smoke tests/video_bridge_smoke.cpp src/video_bridge.cpp src/realtime_threads.cpp)
    target_link_libraries(s7gst_video_bridge_smoke PRIVATE s7gst_common s7::s7packed_frame s7::s7hardware)
    target_compile_options(s7gst_video_bridge_smoke PRIVATE ${s7gst_warnings} -UNDEBUG)
    add_test(NAME s7gst_video_bridge COMMAND s7gst_video_bridge_smoke)

    find_path(S7GST_VIDEO_EXAMPLES br_v.s7diagram HINTS ${CMAKE_PREFIX_PATH}
              PATH_SUFFIXES ${CMAKE_INSTALL_DATADIR}/s7/examples/video)
    if(S7GST_VIDEO_PLUGIN AND S7GST_VIDEO_EXAMPLES)
        set(gs_v1_args $<TARGET_FILE:s7gst_video> ${S7GST_VIDEO_PLUGIN} ${S7GST_VIDEO_EXAMPLES})
        if(S7GST_VIDEO_RECORDER)
            list(APPEND gs_v1_args ${S7GST_VIDEO_RECORDER})
        endif()
        add_test(NAME s7gst_gs_v1 COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/gs_v1.py
            ${gs_v1_args})
        # Only affects sanitized builds: a GStreamer GL leak when glimagesink links.
        set_tests_properties(s7gst_gs_v1 PROPERTIES
            ENVIRONMENT "LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/lsan.supp")
    else()
        message(STATUS "GS-V1 graph test requires the installed s7video plugin and examples")
    endif()
endif()
