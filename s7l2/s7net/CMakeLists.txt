# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later

add_library(s7net STATIC
    src/net.cpp
    src/net_frames.cpp
    src/net_arrays.cpp
    src/diagram_deployment.cpp
    src/canonical_json.cpp
    src/deployment_client.cpp
    src/base64url.cpp
)

target_include_directories(s7net PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(s7net PUBLIC s7core s7io s7transport PRIVATE OpenSSL::Crypto)
s7_embed_metadata(s7net resources/element_metadata.json net_metadata)

s7_add_test_executable(s7net_smoke
    tests/net_smoke.cpp
)

target_link_libraries(s7net_smoke PRIVATE s7net)

add_test(NAME s7net_smoke COMMAND s7net_smoke)


s7_add_test_executable(s7net_diagram_deployment_smoke tests/diagram_deployment_smoke.cpp)
target_link_libraries(s7net_diagram_deployment_smoke PRIVATE s7net)
target_compile_definitions(s7net_diagram_deployment_smoke PRIVATE
    S7_WIRE_FIXTURES="${PROJECT_SOURCE_DIR}/s7transport/tests/fixtures/wire_v1.json")
add_test(NAME s7net_diagram_deployment_smoke COMMAND s7net_diagram_deployment_smoke)

s7_add_test_executable(s7net_frame_elements_smoke tests/frame_elements_smoke.cpp)
target_link_libraries(s7net_frame_elements_smoke PRIVATE s7net)
target_compile_definitions(s7net_frame_elements_smoke PRIVATE S7_TEST_CERT_DIR="${PROJECT_SOURCE_DIR}/s7runtime/examples/certs")
s7_enable_project_warnings(s7net_frame_elements_smoke)
add_test(NAME s7net_frame_elements_smoke COMMAND s7net_frame_elements_smoke)
set_tests_properties(s7net_frame_elements_smoke PROPERTIES TIMEOUT 45)

s7_add_test_executable(s7net_causal_schedule_smoke tests/causal_schedule_smoke.cpp)
target_link_libraries(s7net_causal_schedule_smoke PRIVATE s7net Threads::Threads)
s7_enable_project_warnings(s7net_causal_schedule_smoke)
add_test(NAME s7net_causal_schedule_smoke COMMAND s7net_causal_schedule_smoke)
set_tests_properties(s7net_causal_schedule_smoke PROPERTIES TIMEOUT 20)

if(Python3_Interpreter_FOUND)
    s7_add_test_executable(s7net_audio_loop_peer_smoke tests/audio_loop_peer_smoke.cpp)
    target_link_libraries(s7net_audio_loop_peer_smoke PRIVATE s7node s7audio)
    target_compile_definitions(s7net_audio_loop_peer_smoke PRIVATE S7_TEST_CERT_DIR="${PROJECT_SOURCE_DIR}/s7runtime/examples/certs")
    s7_enable_project_warnings(s7net_audio_loop_peer_smoke)
    add_test(NAME s7net_audio_loop_peer_smoke COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/audio_loop_peer.py"
        ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7net_audio_loop_peer_smoke>
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/local_audio_loop.s7diagram")
    set_tests_properties(s7net_audio_loop_peer_smoke PROPERTIES TIMEOUT 45)
endif()
