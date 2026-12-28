# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later

add_executable(s7runtime src/simulation_cli.cpp)
target_link_libraries(s7runtime PRIVATE s7observe)
s7_enable_project_warnings(s7runtime)
install(PROGRAMS "${PROJECT_SOURCE_DIR}/tools/analyze_sweep.py"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/s7/tools COMPONENT s7runtime)
if(Python3_Interpreter_FOUND)
    add_test(NAME s7runtime_simulation_cli
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/simulation_cli.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    set_tests_properties(s7runtime_simulation_cli PROPERTIES TIMEOUT 120)
    if(WIN32 AND CMAKE_CROSSCOMPILING)
        # The script starts the runtime for each independent experiment.
        set_tests_properties(s7runtime_simulation_cli PROPERTIES TIMEOUT 300)
    endif()
endif()

if(S7_LOCAL_ONLY)
    target_sources(s7runtime PRIVATE src/main_local.cpp)
    set_target_properties(s7runtime PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    install(TARGETS s7runtime RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT s7runtime)
    add_dependencies(build-tests s7runtime)
    return()
endif()

# Plugin discovery and loading (PLUGIN_INTERFACE.md), shared by nodes, Studio and tools.
add_library(s7plugins STATIC src/plugin_loader.cpp)
target_include_directories(s7plugins PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(s7plugins PUBLIC s7core Boost::json ${CMAKE_DL_LIBS})
s7_enable_project_warnings(s7plugins)
install(TARGETS s7plugins EXPORT s7coreTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT s7sdk)
install(FILES include/s7/plugin_loader.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/s7 COMPONENT s7sdk)

# The S7 node (ADR-030): used by the headless s7runtime executable, its tests
# and Studio's embedded node.
add_library(s7node STATIC
    src/runtime_service.cpp
    src/control_plane.cpp
)
target_include_directories(s7node PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${PROJECT_SOURCE_DIR}/s7core/include
    ${PROJECT_SOURCE_DIR}/s7net/include
    ${PROJECT_SOURCE_DIR}/s7io/include
    ${PROJECT_SOURCE_DIR}/s7transport/include
)
target_link_libraries(s7node PUBLIC
    s7core
    s7net
    s7transport
    s7io
    s7plugins
    s7hardware
    Boost::json
    Boost::system
    Threads::Threads
)
# Nodes report the release they were built from (control plane, registry library).
target_compile_definitions(s7node PUBLIC S7_PROJECT_VERSION="${PROJECT_VERSION}")
s7_enable_project_warnings(s7node)

target_sources(s7runtime PRIVATE src/main.cpp)
target_compile_definitions(s7runtime PRIVATE
    S7RUNTIME_DEFAULT_SCHEMA_PATH="${CMAKE_CURRENT_SOURCE_DIR}/examples/schema_minimal.json"
)
target_link_libraries(s7runtime PRIVATE s7node)

# Numeric options name the option and the refused text; a valid one still runs.
foreach(case "step_rate_word;--step-rate;None" "step_rate_suffix;--step-rate;12abc" "serve_negative;--serve-seconds;-1")
    list(GET case 0 name)
    list(GET case 1 option)
    list(GET case 2 value)
    add_test(NAME s7runtime_cli_${name} COMMAND s7runtime --state-dir ${CMAKE_CURRENT_BINARY_DIR}/cli-state ${option} ${value})
    set_tests_properties(s7runtime_cli_${name} PROPERTIES
        PASS_REGULAR_EXPRESSION "${option} needs a number, got '${value}'" TIMEOUT 30)
endforeach()
add_test(NAME s7runtime_cli_valid_numbers
    COMMAND s7runtime --state-dir ${CMAKE_CURRENT_BINARY_DIR}/cli-state --serve-seconds 1 --step-rate 100.5)
set_tests_properties(s7runtime_cli_valid_numbers PROPERTIES
    PASS_REGULAR_EXPRESSION "runtime.execution=stepping step_rate_hz=100.5" TIMEOUT 30)

s7_add_test_executable(s7runtime_control_smoke tests/control_plane_smoke.cpp)
target_link_libraries(s7runtime_control_smoke PRIVATE s7node s7http2)

target_compile_definitions(s7runtime_control_smoke PRIVATE
    S7_TEST_CERT_DIR="${PROJECT_SOURCE_DIR}/s7runtime/examples/certs"
)

add_test(NAME s7runtime_control_smoke COMMAND s7runtime_control_smoke)

s7_add_test_executable(s7runtime_deployment_smoke tests/deployment_smoke.cpp)
target_link_libraries(s7runtime_deployment_smoke PRIVATE s7node)

target_compile_definitions(s7runtime_deployment_smoke PRIVATE
    S7_TEST_CERT_DIR="${PROJECT_SOURCE_DIR}/s7runtime/examples/certs"
)

add_test(NAME s7runtime_deployment_smoke COMMAND s7runtime_deployment_smoke)
add_test(NAME s7runtime_array_schema_smoke COMMAND s7runtime_deployment_smoke --array-schema)

# Studio's embedded node receiving a deployed producer's stream (ADR-030).
s7_add_test_executable(s7runtime_embedded_node_smoke tests/embedded_node_smoke.cpp)
target_link_libraries(s7runtime_embedded_node_smoke PRIVATE s7node)
target_compile_definitions(s7runtime_embedded_node_smoke PRIVATE S7_TEST_CERT_DIR="${PROJECT_SOURCE_DIR}/s7runtime/examples/certs")
add_test(NAME s7runtime_embedded_node_smoke COMMAND s7runtime_embedded_node_smoke)
set_tests_properties(s7runtime_embedded_node_smoke PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

# The control protocol conformance script, run against the control plane.
s7_add_test_executable(s7runtime_control_fixtures_smoke tests/control_fixtures_smoke.cpp)
target_link_libraries(s7runtime_control_fixtures_smoke PRIVATE s7node)
target_compile_definitions(s7runtime_control_fixtures_smoke PRIVATE
    S7_TEST_CERT_DIR="${PROJECT_SOURCE_DIR}/s7runtime/examples/certs"
    S7_CONTROL_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/control_v1.json")
add_test(NAME s7runtime_control_fixtures_smoke COMMAND s7runtime_control_fixtures_smoke)
find_package(Python3 COMPONENTS Interpreter)
if (Python3_Interpreter_FOUND)
    add_test(NAME s7runtime_control_fixtures_current
        COMMAND sh -c "${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/gen_control_fixtures.py \"$1\" > /dev/null && cmp \"$1\" ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/control_v1.json"
            sh ${CMAKE_CURRENT_BINARY_DIR}/control_v1.generated.json)
endif()


# Third-party plugin path: build s7spectral against the installed SDK and load it.
s7_add_test_executable(s7runtime_plugin_sdk_smoke tests/plugin_sdk_smoke.cpp)
target_link_libraries(s7runtime_plugin_sdk_smoke PRIVATE s7plugins)
add_test(NAME s7spectral_sdk_smoke
    COMMAND ${PROJECT_SOURCE_DIR}/tools/test_third_party_plugin.sh
        ${CMAKE_BINARY_DIR} ${PROJECT_SOURCE_DIR}
        $<TARGET_FILE:s7runtime_plugin_sdk_smoke> ${CMAKE_CURRENT_BINARY_DIR}/plugin_sdk_test
)
set_tests_properties(s7spectral_sdk_smoke PROPERTIES
    SKIP_RETURN_CODE 77
    FIXTURES_SETUP s7spectral_plugin
    ENVIRONMENT "CXX=${CMAKE_CXX_COMPILER};S7_SANITIZE=${S7_SANITIZE};${S7_SCRIPT_TEST_ENV}"
)

# Transactional plugin registration.
add_library(s7_test_plugin MODULE EXCLUDE_FROM_ALL tests/test_plugin.cpp)
target_link_libraries(s7_test_plugin PRIVATE s7core)
add_library(s7_test_plugin_f128 MODULE EXCLUDE_FROM_ALL tests/test_plugin_f128.cpp)
target_link_libraries(s7_test_plugin_f128 PRIVATE s7core)
if(WIN32)
    add_library(s7_test_dependency SHARED EXCLUDE_FROM_ALL tests/test_plugin_dependency.cpp)
    add_library(s7_test_nested_plugin MODULE EXCLUDE_FROM_ALL tests/test_plugin.cpp)
    target_link_libraries(s7_test_nested_plugin PRIVATE s7core s7_test_dependency)
    target_compile_definitions(s7_test_nested_plugin PRIVATE S7_TEST_PLUGIN_DEPENDENCY)
endif()
add_library(s7_test_plugin_failing MODULE EXCLUDE_FROM_ALL tests/test_plugin.cpp)
target_link_libraries(s7_test_plugin_failing PRIVATE s7core)
target_compile_definitions(s7_test_plugin_failing PRIVATE S7_TEST_PLUGIN_FAIL)
add_library(s7_test_plugin_wrong_abi MODULE EXCLUDE_FROM_ALL tests/test_plugin.cpp)
target_link_libraries(s7_test_plugin_wrong_abi PRIVATE s7core)
target_compile_definitions(s7_test_plugin_wrong_abi PRIVATE S7_TEST_PLUGIN_WRONG_ABI)
s7_add_test_executable(s7runtime_plugin_loader_smoke tests/plugin_loader_smoke.cpp)
target_link_libraries(s7runtime_plugin_loader_smoke PRIVATE s7plugins)
target_compile_definitions(s7runtime_plugin_loader_smoke PRIVATE
    S7_TEST_PLUGIN="$<TARGET_FILE:s7_test_plugin>"
    S7_TEST_PLUGIN_F128="$<TARGET_FILE:s7_test_plugin_f128>"
    S7_FAILING_PLUGIN="$<TARGET_FILE:s7_test_plugin_failing>"
    S7_WRONG_ABI_PLUGIN="$<TARGET_FILE:s7_test_plugin_wrong_abi>")
add_dependencies(s7runtime_plugin_loader_smoke s7_test_plugin s7_test_plugin_f128 s7_test_plugin_failing s7_test_plugin_wrong_abi)
if(WIN32)
    add_dependencies(s7runtime_plugin_loader_smoke s7_test_nested_plugin)
    target_compile_definitions(s7runtime_plugin_loader_smoke PRIVATE
        S7_NESTED_PLUGIN="$<TARGET_FILE:s7_test_nested_plugin>")
endif()
add_test(NAME s7runtime_plugin_loader_smoke COMMAND s7runtime_plugin_loader_smoke)

# Explicit headless control experiment; the spectral plugin itself stays out of tree.
add_executable(s7analysis_lab src/analysis_lab.cpp)
target_include_directories(s7analysis_lab PRIVATE ${PROJECT_SOURCE_DIR}/s7spectral/include)
target_link_libraries(s7analysis_lab PRIVATE s7core Boost::json)
s7_enable_project_warnings(s7analysis_lab)
install(TARGETS s7analysis_lab RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT s7runtime)
add_test(NAME s7analysis_damping_sweep COMMAND s7analysis_lab ${CMAKE_CURRENT_BINARY_DIR}/damping_surface.csv)
add_dependencies(build-tests s7analysis_lab)
