# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)
project(s7http2jni LANGUAGES CXX)
find_package(JNI REQUIRED)
find_path(NGHTTP2_INCLUDE nghttp2/nghttp2.h REQUIRED)
find_library(NGHTTP2_LIBRARY NAMES nghttp2 REQUIRED)
set(transport "${CMAKE_CURRENT_SOURCE_DIR}/../../s7l2/s7transport/src")
add_library(s7http2jni SHARED http2_jni.cpp "${transport}/http2_session.cpp" "${transport}/http2_tunnel.cpp")
target_compile_features(s7http2jni PRIVATE cxx_std_20)
target_include_directories(s7http2jni PRIVATE "${transport}" "${NGHTTP2_INCLUDE}" ${JNI_INCLUDE_DIRS})
target_link_libraries(s7http2jni PRIVATE "${NGHTTP2_LIBRARY}")
