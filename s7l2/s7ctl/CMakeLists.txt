# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

add_executable(s7ctl src/main.cpp)
target_link_libraries(s7ctl PRIVATE s7net s7io s7plugins)

add_test(NAME s7ctl_smoke COMMAND s7ctl help)

# Stream types of a diagram with a plugin element, inferred offline.
add_test(NAME s7ctl_plugin_types
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/plugin_types_test.sh $<TARGET_FILE:s7ctl> $<TARGET_FILE:s7_test_plugin>)

# Two s7runtime nodes over mTLS, deployed with s7ctl.
add_test(NAME s7_two_node_deployment
    COMMAND ${PROJECT_SOURCE_DIR}/tools/test_two_node_deployment.sh ${CMAKE_BINARY_DIR} ${PROJECT_SOURCE_DIR})
set_tests_properties(s7ctl_plugin_types s7_two_node_deployment PROPERTIES ENVIRONMENT "${S7_SCRIPT_TEST_ENV}")
foreach(data_security IN ITEMS mtls trusted_plaintext)
    add_test(NAME s7_two_node_split_${data_security}
        COMMAND ${PROJECT_SOURCE_DIR}/tools/test_two_node_deployment.sh ${CMAKE_BINARY_DIR} ${PROJECT_SOURCE_DIR} ${data_security})
    set_tests_properties(s7_two_node_split_${data_security} PROPERTIES ENVIRONMENT "${S7_SCRIPT_TEST_ENV}")
endforeach()

# The G2 two-node audio equalizer on this host (tools/run_g2_audio_demo.py):
# every recorded sample checked against independent references and against
# the same graph run in one process. Real-time paced: about a minute.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND AND NOT CMAKE_CROSSCOMPILING)
    add_test(NAME s7ctl_tls_server_name COMMAND Python3::Interpreter
        "${PROJECT_SOURCE_DIR}/tools/check_tls_server_name.py" $<TARGET_FILE:s7ctl>
        "${PROJECT_SOURCE_DIR}/s7runtime/examples/certs")
    set_tests_properties(s7ctl_tls_server_name PROPERTIES TIMEOUT 30)
    add_test(NAME s7_g2_audio_equalizer_local
        COMMAND ${Python3_EXECUTABLE} -B ${PROJECT_SOURCE_DIR}/tools/run_g2_audio_demo.py local
                --runtime $<TARGET_FILE:s7runtime> --ctl $<TARGET_FILE:s7ctl>)
    set_tests_properties(s7_g2_audio_equalizer_local PROPERTIES TIMEOUT 300 LABELS "integration")
    # Failure and recovery (docs/G2_AUDIO_CHAIN.md, section 5): a fault injected on
    # the data path (tools/fault_proxy.py) or a crashed node A; about 30 s each.
    foreach(scenario disconnect stall outage producer-crash)
        add_test(NAME s7_g2_failure_${scenario}
            COMMAND ${Python3_EXECUTABLE} -B ${PROJECT_SOURCE_DIR}/tools/run_g2_audio_demo.py failure --scenario ${scenario}
                    --runtime $<TARGET_FILE:s7runtime> --ctl $<TARGET_FILE:s7ctl>)
        set_tests_properties(s7_g2_failure_${scenario} PROPERTIES TIMEOUT 300 LABELS "integration")
    endforeach()
    # Cross-language checks with the s7py headless node (../s7py), beside s7runtime:
    # s7py's unit and conformance tests, its fixtures against this build's C++
    # planner and runtime, and the two-node scenario with s7py nodes in every
    # data profile. s7py nodes need Python's cryptography package (TLS).
    set(S7PY_DIR ${PROJECT_SOURCE_DIR}/../s7py)
    if(EXISTS ${S7PY_DIR}/s7node)
        add_test(NAME s7py_unit_tests
            COMMAND ${Python3_EXECUTABLE} -B -m unittest discover -s tests
            WORKING_DIRECTORY ${S7PY_DIR})
        add_test(NAME s7py_schedule_fixtures_current
            COMMAND ${Python3_EXECUTABLE} -B ${S7PY_DIR}/tools/gen_schedule_fixtures.py --s7ctl $<TARGET_FILE:s7ctl> --check)
        add_test(NAME s7py_element_fixtures_current
            COMMAND ${Python3_EXECUTABLE} -B ${S7PY_DIR}/tools/gen_element_fixtures.py --runtime $<TARGET_FILE:s7runtime> --check)
        execute_process(COMMAND ${Python3_EXECUTABLE} -c "import cryptography"
                        RESULT_VARIABLE S7PY_CRYPTOGRAPHY OUTPUT_QUIET ERROR_QUIET)
        if(S7PY_CRYPTOGRAPHY EQUAL 0)
            foreach(kinds IN ITEMS cpp-py py-cpp py-py)
                foreach(data_security IN ITEMS shared mtls trusted_plaintext)
                    add_test(NAME s7_two_node_${data_security}_${kinds}
                        COMMAND ${PROJECT_SOURCE_DIR}/tools/test_two_node_deployment.sh ${CMAKE_BINARY_DIR} ${PROJECT_SOURCE_DIR}
                                ${data_security} ${kinds})
                    set_tests_properties(s7_two_node_${data_security}_${kinds} PROPERTIES TIMEOUT 120 LABELS "integration")
                endforeach()
            endforeach()
            # Fan-out to two consumers, a slow consumer (backpressure without loss) and an
            # overflowing one (reported, then recovered), three nodes of mixed kinds
            # (tools/test_mixed_streams.py, about 10 s each).
            foreach(spec IN ITEMS "fanout|cpp,py,cpp" "fanout|py,cpp,py" "fanout|py,py,py"
                                  "backpressure|cpp,py,cpp" "backpressure|py,cpp,py" "backpressure|py,py,cpp"
                                  "overflow|cpp,py,cpp" "overflow|py,py,cpp")
                string(REPLACE "|" ";" parts "${spec}")
                list(GET parts 0 scenario)
                list(GET parts 1 kinds)
                string(REPLACE "," "-" name "${kinds}")
                add_test(NAME s7_mixed_${scenario}_${name}
                    COMMAND ${Python3_EXECUTABLE} -B ${PROJECT_SOURCE_DIR}/tools/test_mixed_streams.py ${scenario}
                            --kinds ${kinds} --build ${CMAKE_BINARY_DIR})
                set_tests_properties(s7_mixed_${scenario}_${name} PROPERTIES TIMEOUT 120 LABELS "integration")
            endforeach()
            foreach(spec IN ITEMS "scalar|cpp,py" "scalar|py,cpp" "refusals|cpp,cpp")
                string(REPLACE "|" ";" parts "${spec}")
                list(GET parts 0 scenario)
                list(GET parts 1 kinds)
                string(REPLACE "," "-" name "${kinds}")
                add_test(NAME s7_explicit_${scenario}_${name}
                    COMMAND ${Python3_EXECUTABLE} -B ${PROJECT_SOURCE_DIR}/tools/test_explicit_boundaries.py ${scenario}
                            --kinds ${kinds} --build ${CMAKE_BINARY_DIR})
                set_tests_properties(s7_explicit_${scenario}_${name} PROPERTIES TIMEOUT 120 LABELS "integration")
            endforeach()
        else()
            message(STATUS "Python cryptography package not found: two-node tests with s7py nodes are not registered")
        endif()
    endif()
    # Explicit network boundaries placed in the diagram, deployed with s7ctl:
    # packet and array pairs, a vector loop across nodes, and refused pairings
    # (tools/test_explicit_boundaries.py, about 10 s each).
    foreach(scenario IN ITEMS scalar array array-feedback)
        add_test(NAME s7_explicit_${scenario}
            COMMAND ${Python3_EXECUTABLE} -B ${PROJECT_SOURCE_DIR}/tools/test_explicit_boundaries.py ${scenario}
                    --build ${CMAKE_BINARY_DIR})
        set_tests_properties(s7_explicit_${scenario} PROPERTIES TIMEOUT 120 LABELS "integration")
    endforeach()
    # The saved example matches its generator (tools/generate_g2_audio_example.py).
    add_test(NAME s7_g2_audio_example_current
        COMMAND ${Python3_EXECUTABLE} -B ${PROJECT_SOURCE_DIR}/tools/generate_g2_audio_example.py --check)
endif()

if(NOT CMAKE_CROSSCOMPILING)
    get_property(s7_integration_tests DIRECTORY PROPERTY TESTS)
    foreach(test IN LISTS s7_integration_tests)
        set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT "S7_QUIC_LIBRARY=$<TARGET_FILE:s7quic>")
    endforeach()
endif()
