# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later

# Embed the same headless schema-library resource shipped for inspection/editing.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/schema_elements.s7library")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/resources/schema_elements.s7library" S7_SCHEMA_ELEMENTS_JSON)
configure_file(resources/schema_elements.hpp.in generated/s7_schema_elements.hpp @ONLY)


# Shared, so that the host and every plugin use one copy of the registry and
# element code.
add_library(s7core SHARED
    src/array_descriptor.cpp
    src/array_pool.cpp
    src/array_port.cpp
    src/array_elements.cpp
    src/schema.cpp
    src/schema_library.cpp
    src/validation.cpp
    src/flatten.cpp
    src/compiler.cpp
    src/convolution.cpp
    src/runtime.cpp
    src/round_trip.cpp
    src/elements.cpp
    src/element_registry.cpp
    src/element_catalog.cpp
    src/metadata_json.cpp
    src/signal_values.cpp
    src/builtin_element_registry.cpp
    src/builtin_array_registry.cpp
    src/type_inference.cpp
    src/rate.cpp
    src/resampler.cpp
    src/filter_design.cpp
    src/state_space.cpp
    src/rate_inference.cpp
    src/convert.cpp
    src/platform.cpp
)

# Keep the step scheduler and its hot DSP implementations viable for live I/O
# in a Debug Studio build. Debug symbols and assertions remain enabled.
set_property(SOURCE src/runtime.cpp src/rate.cpp src/resampler.cpp src/builtin_element_registry.cpp
    APPEND PROPERTY COMPILE_OPTIONS "${S7_REALTIME_COMPILE_OPTIONS}")

if (WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    if (CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 23)
        message(FATAL_ERROR "Windows builds require Clang 22: Clang 23 changes the F128 calling convention and is not supported by the current ABI adapter.")
    endif()
    # MinGW does not merge inline RTTI/vtables across an executable and DLL.
    # Clang's pointer-identity optimization of final-class dynamic_casts then
    # fails across modules: client-created Gain/Adder/Multiply in coupled
    # derivative cones, and SchemaPorts created by s7core but cast in s7net's
    # schedule planner (s7ctl, nodes) and Studio. PUBLIC, so every module that
    # links s7core, SDK plugins included, compiles its casts without it.
    target_compile_options(s7core PUBLIC -fno-assume-unique-vtables)
endif()

include(cmake/S7EmbedMetadata.cmake)
s7_embed_metadata(s7core resources/element_metadata.json core_metadata)

set_target_properties(s7core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)
target_compile_features(s7core PUBLIC cxx_std_${CMAKE_CXX_STANDARD})

target_include_directories(s7core PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)

target_include_directories(s7core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(s7core PUBLIC
    Boost::json
    Boost::system
    ZLIB::ZLIB
    ${CMAKE_DL_LIBS}
)
target_link_libraries(s7core PRIVATE Threads::Threads)
if (WIN32)
    # F128 on MinGW (s7/float_types.hpp), used by inline functions too: math
    # from libquadmath, and soft-float routines with Clang's return convention
    # (src/windows_f128_abi.cpp) for every module that links s7core.
    add_library(s7_f128_abi STATIC src/windows_f128_abi.cpp)
    # Each module keeps its own copy: a DLL must not export them (MinGW
    # exports every symbol by default), or an executable linking it would see
    # them twice.
    target_link_options(s7_f128_abi INTERFACE "SHELL:-Xlinker --exclude-symbols=__addtf3,__subtf3,__multf3,__divtf3,__negtf2,__powitf2,__extendsftf2,__extenddftf2,__extendxftf2,__extendhftf2,__floatsitf,__floatunsitf,__floatditf,__floatunditf,__floattitf,__floatuntitf")
    target_link_libraries(s7core PUBLIC s7_f128_abi quadmath)
    set(S7CORE_SDK_TARGETS s7core s7_f128_abi)
else()
    set(S7CORE_SDK_TARGETS s7core)
endif()

# --- SDK: headers, library and CMake package for out-of-tree plugins --------
include(GNUInstallDirs)
install(FILES resources/schema_elements.s7library DESTINATION ${CMAKE_INSTALL_DATADIR}/s7 COMPONENT ${S7_CORE_INSTALL_COMPONENT})
# The SDK is LGPL-3.0-or-later, which is a set of permissions on top of the GPL.
install(FILES
    ${PROJECT_SOURCE_DIR}/../LICENSING.md
    ${PROJECT_SOURCE_DIR}/../LICENSES/LGPL-3.0-or-later.txt
    ${PROJECT_SOURCE_DIR}/../LICENSES/GPL-3.0-or-later.txt
    DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/s7core
    COMPONENT s7sdk
)
include(CMakePackageConfigHelpers)

install(TARGETS ${S7CORE_SDK_TARGETS} EXPORT s7coreTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT ${S7_CORE_INSTALL_COMPONENT}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT ${S7_CORE_INSTALL_COMPONENT} NAMELINK_COMPONENT s7sdk
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT s7sdk
)
install(DIRECTORY include/s7 DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} COMPONENT s7sdk)
install(EXPORT s7coreTargets
    NAMESPACE s7::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/s7core
    COMPONENT s7sdk
)
configure_package_config_file(cmake/s7coreConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/s7coreConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/s7core
)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/s7coreConfigVersion.cmake
    COMPATIBILITY SameMinorVersion
)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/s7coreConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/s7coreConfigVersion.cmake
    cmake/S7EmbedMetadata.cmake
    cmake/metadata_resource.hpp.in
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/s7core
    COMPONENT s7sdk
)

s7_add_test_executable(s7core_smoke
    tests/core_smoke.cpp
)

target_link_libraries(s7core_smoke PRIVATE s7core)

add_test(NAME s7core_smoke COMMAND s7core_smoke)

s7_add_test_executable(s7core_array_descriptor_smoke tests/array_descriptor_smoke.cpp)
target_link_libraries(s7core_array_descriptor_smoke PRIVATE s7core)
add_test(NAME s7core_array_descriptor_smoke COMMAND s7core_array_descriptor_smoke)

s7_add_test_executable(s7core_array_fixture_smoke tests/array_fixture_smoke.cpp)
target_link_libraries(s7core_array_fixture_smoke PRIVATE s7core)
add_test(NAME s7core_array_fixture_smoke COMMAND s7core_array_fixture_smoke)

s7_add_test_executable(s7core_array_memory_smoke tests/array_memory_smoke.cpp)
target_link_libraries(s7core_array_memory_smoke PRIVATE s7core)
add_test(NAME s7core_array_memory_smoke COMMAND s7core_array_memory_smoke)

s7_add_test_executable(s7core_array_nested_smoke tests/array_nested_smoke.cpp)
target_link_libraries(s7core_array_nested_smoke PRIVATE s7core)
add_test(NAME s7core_array_nested_smoke COMMAND s7core_array_nested_smoke)

s7_add_test_executable(s7core_array_pool_smoke tests/array_pool_smoke.cpp)
target_link_libraries(s7core_array_pool_smoke PRIVATE s7core Threads::Threads)
add_test(NAME s7core_array_pool_smoke COMMAND s7core_array_pool_smoke)

s7_add_test_executable(s7core_array_port_smoke tests/array_port_smoke.cpp)
target_link_libraries(s7core_array_port_smoke PRIVATE s7core)
add_test(NAME s7core_array_port_smoke COMMAND s7core_array_port_smoke)

s7_add_test_executable(s7core_array_rollback_smoke tests/array_rollback_smoke.cpp)
target_link_libraries(s7core_array_rollback_smoke PRIVATE s7core)
add_test(NAME s7core_array_rollback_smoke COMMAND s7core_array_rollback_smoke)

s7_add_test_executable(s7core_array_validation_smoke tests/array_validation_smoke.cpp)
target_link_libraries(s7core_array_validation_smoke PRIVATE s7core)
add_test(NAME s7core_array_validation_smoke COMMAND s7core_array_validation_smoke)

s7_add_test_executable(s7core_test_pattern_frame_smoke tests/test_pattern_frame_smoke.cpp)
target_link_libraries(s7core_test_pattern_frame_smoke PRIVATE s7core)
add_test(NAME s7core_test_pattern_frame_smoke COMMAND s7core_test_pattern_frame_smoke
    ${PROJECT_SOURCE_DIR}/s7runtime/examples/schema_test_pattern_frames.json)

s7_add_test_executable(s7core_vector_adapters_smoke tests/vector_adapters_smoke.cpp)
target_link_libraries(s7core_vector_adapters_smoke PRIVATE s7core)
add_test(NAME s7core_vector_adapters_smoke COMMAND s7core_vector_adapters_smoke
    ${PROJECT_SOURCE_DIR}/s7runtime/examples/schema_vector_adapters.json)

s7_add_test_executable(s7core_vector_delay_smoke tests/vector_delay_smoke.cpp)
target_link_libraries(s7core_vector_delay_smoke PRIVATE s7core)
add_test(NAME s7core_vector_delay_smoke COMMAND s7core_vector_delay_smoke)

s7_add_test_executable(s7core_indexed_execution_smoke tests/indexed_execution_smoke.cpp)
target_link_libraries(s7core_indexed_execution_smoke PRIVATE s7core)
add_test(NAME s7core_indexed_execution_smoke COMMAND s7core_indexed_execution_smoke)

s7_add_test_executable(s7core_nested_schema_bindings_smoke tests/nested_schema_bindings_smoke.cpp)
target_link_libraries(s7core_nested_schema_bindings_smoke PRIVATE s7core)
add_test(NAME s7core_nested_schema_bindings_smoke COMMAND s7core_nested_schema_bindings_smoke)

s7_add_test_executable(s7core_step_rollback_smoke tests/step_rollback_smoke.cpp)
target_link_libraries(s7core_step_rollback_smoke PRIVATE s7core)
add_test(NAME s7core_step_rollback_smoke COMMAND s7core_step_rollback_smoke)

s7_add_test_executable(s7core_causal_order_smoke tests/causal_order_smoke.cpp)
target_link_libraries(s7core_causal_order_smoke PRIVATE s7core)
add_test(NAME s7core_causal_order_smoke COMMAND s7core_causal_order_smoke)

s7_add_test_executable(s7core_local_conformance_smoke tests/local_conformance_smoke.cpp)
target_link_libraries(s7core_local_conformance_smoke PRIVATE s7core)
add_test(NAME s7core_local_conformance_ab COMMAND s7core_local_conformance_smoke AB)
add_test(NAME s7core_local_conformance_ba COMMAND s7core_local_conformance_smoke BA)

s7_add_test_executable(s7core_platform_smoke tests/platform_smoke.cpp)
target_link_libraries(s7core_platform_smoke PRIVATE s7core)
add_test(NAME s7core_platform_smoke COMMAND s7core_platform_smoke)
add_test(NAME s7core_utf8_arguments COMMAND s7core_platform_smoke --utf8-argument "S7 тест ü 测试")

s7_add_test_executable(s7core_robustness_smoke tests/robustness_smoke.cpp)
target_link_libraries(s7core_robustness_smoke PRIVATE s7core Threads::Threads)
add_test(NAME s7core_robustness_smoke COMMAND s7core_robustness_smoke)

# Biquad and AnalogPrototypeFilter against independent analytic references
# and SciPy's designs (tools/gen_filter_fixtures.py).
s7_add_test_executable(s7core_filter_design_smoke tests/filter_design_smoke.cpp)
target_link_libraries(s7core_filter_design_smoke PRIVATE s7core)
target_compile_definitions(s7core_filter_design_smoke PRIVATE
    S7_FILTER_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/filter_design_scipy.json")
add_test(NAME s7core_filter_design_smoke COMMAND s7core_filter_design_smoke)

# FrequencyShifter and ControlledFrequencyShifter against exact rational phases.
s7_add_test_executable(s7core_sampling_state_space_smoke tests/sampling_state_space_smoke.cpp)
target_link_libraries(s7core_sampling_state_space_smoke PRIVATE s7core)
target_compile_definitions(s7core_sampling_state_space_smoke PRIVATE
    S7_ELEMENT_REFERENCE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/sampling_state_space_reference.json")
add_test(NAME s7core_sampling_state_space_smoke COMMAND s7core_sampling_state_space_smoke)

s7_add_test_executable(s7core_frequency_shifter_smoke tests/frequency_shifter_smoke.cpp)
target_link_libraries(s7core_frequency_shifter_smoke PRIVATE s7core)
add_test(NAME s7core_frequency_shifter_smoke COMMAND s7core_frequency_shifter_smoke)

s7_add_test_executable(s7core_design_rate_smoke tests/design_rate_smoke.cpp)
target_link_libraries(s7core_design_rate_smoke PRIVATE s7core)
add_test(NAME s7core_design_rate_smoke COMMAND s7core_design_rate_smoke)

s7_add_test_executable(s7core_resampler_smoke tests/resampler_smoke.cpp)
target_link_libraries(s7core_resampler_smoke PRIVATE s7core)
add_test(NAME s7core_resampler_smoke COMMAND s7core_resampler_smoke)

s7_add_test_executable(s7core_nested_flattening_smoke tests/nested_flattening_smoke.cpp)
target_link_libraries(s7core_nested_flattening_smoke PRIVATE s7core)
add_test(NAME s7core_nested_flattening_smoke COMMAND s7core_nested_flattening_smoke)

s7_add_test_executable(s7core_signal_types_smoke tests/signal_types_smoke.cpp)
target_link_libraries(s7core_signal_types_smoke PRIVATE s7core)
add_test(NAME s7core_signal_types_smoke COMMAND s7core_signal_types_smoke)

s7_add_test_executable(s7core_type_inference_smoke tests/type_inference_smoke.cpp)
target_link_libraries(s7core_type_inference_smoke PRIVATE s7core)
add_test(NAME s7core_type_inference_smoke COMMAND s7core_type_inference_smoke)

s7_add_test_executable(s7core_rate_inference_smoke tests/rate_inference_smoke.cpp)
target_link_libraries(s7core_rate_inference_smoke PRIVATE s7core)
add_test(NAME s7core_rate_inference_smoke COMMAND s7core_rate_inference_smoke)

# Plugins may build in strict ISO mode: the type headers must work there too.
s7_add_test_executable(s7core_signal_types_strict_smoke tests/signal_types_smoke.cpp)
target_include_directories(s7core_signal_types_strict_smoke PRIVATE include)
set_target_properties(s7core_signal_types_strict_smoke PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(s7core_signal_types_strict_smoke PRIVATE -Wall -Wextra -Wpedantic)
if (WIN32)
    target_link_libraries(s7core_signal_types_strict_smoke PRIVATE s7_f128_abi quadmath)
endif()
add_test(NAME s7core_signal_types_strict_smoke COMMAND s7core_signal_types_strict_smoke)


s7_add_test_executable(s7core_trapezoid_smoke tests/trapezoid_smoke.cpp)
target_link_libraries(s7core_trapezoid_smoke PRIVATE s7core)
add_test(NAME s7core_trapezoid_smoke COMMAND s7core_trapezoid_smoke)

s7_add_test_executable(s7core_integrators_smoke tests/integrators_smoke.cpp)
target_link_libraries(s7core_integrators_smoke PRIVATE s7core)
add_test(NAME s7core_integrators_smoke COMMAND s7core_integrators_smoke)

s7_add_test_executable(s7core_coupled_integration_smoke tests/coupled_integration_smoke.cpp)
target_link_libraries(s7core_coupled_integration_smoke PRIVATE s7core)
add_test(NAME s7core_coupled_integration_smoke COMMAND s7core_coupled_integration_smoke)

add_executable(s7core_coupled_integration_bench EXCLUDE_FROM_ALL tests/coupled_integration_bench.cpp)
target_link_libraries(s7core_coupled_integration_bench PRIVATE s7core)

s7_add_test_executable(s7core_pwm_smoke tests/pwm_smoke.cpp)
target_link_libraries(s7core_pwm_smoke PRIVATE s7core)
target_compile_definitions(s7core_pwm_smoke PRIVATE S7_PWM_EXAMPLE="${PROJECT_SOURCE_DIR}/examples/pwm_pid_rlc.s7diagram")
add_test(NAME s7core_pwm_smoke COMMAND s7core_pwm_smoke)

s7_add_test_executable(s7core_sources_smoke tests/sources_smoke.cpp)
target_link_libraries(s7core_sources_smoke PRIVATE s7core)
add_test(NAME s7core_sources_smoke COMMAND s7core_sources_smoke)

s7_add_test_executable(s7core_control_elements_smoke tests/control_elements_smoke.cpp)
target_link_libraries(s7core_control_elements_smoke PRIVATE s7core)
add_test(NAME s7core_control_elements_smoke COMMAND s7core_control_elements_smoke)

s7_add_test_executable(s7core_schema_elements_smoke tests/schema_elements_smoke.cpp)
target_link_libraries(s7core_schema_elements_smoke PRIVATE s7core)
add_test(NAME s7core_schema_elements_smoke COMMAND s7core_schema_elements_smoke)
# The bundled AudioEqualizer matches its generator (tools/generate_audio_equalizer.py).
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME s7core_audio_equalizer_resource
        COMMAND ${Python3_EXECUTABLE} -B ${PROJECT_SOURCE_DIR}/tools/generate_audio_equalizer.py --check)
    # The designed-filter examples match their generator (tools/generate_filter_examples.py).
    add_test(NAME s7core_filter_examples_current
        COMMAND ${Python3_EXECUTABLE} -B ${PROJECT_SOURCE_DIR}/tools/generate_filter_examples.py --check)
endif()

s7_add_test_executable(s7core_model_time_smoke tests/model_time_smoke.cpp)
target_link_libraries(s7core_model_time_smoke PRIVATE s7core)
add_test(NAME s7core_model_time_smoke COMMAND s7core_model_time_smoke)

s7_add_test_executable(s7core_metadata_json_smoke tests/metadata_json_smoke.cpp)
target_link_libraries(s7core_metadata_json_smoke PRIVATE s7core)
target_include_directories(s7core_metadata_json_smoke PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/metadata-generated)
add_test(NAME s7core_metadata_json_smoke COMMAND s7core_metadata_json_smoke)

s7_add_test_executable(s7core_convolution_smoke tests/convolution_smoke.cpp)
target_link_libraries(s7core_convolution_smoke PRIVATE s7core)
add_test(NAME s7core_convolution_smoke COMMAND s7core_convolution_smoke)

# Opt-in branch workload using the existing scalar FIR element.
add_executable(s7core_fir_branch_benchmark EXCLUDE_FROM_ALL benchmarks/fir_branches.cpp)
target_link_libraries(s7core_fir_branch_benchmark PRIVATE s7core Threads::Threads)
s7_enable_project_warnings(s7core_fir_branch_benchmark)

# Opt-in production NodeRuntime benchmark; kept outside normal CTest execution.
add_executable(s7core_indexed_benchmark EXCLUDE_FROM_ALL benchmarks/indexed_execution.cpp)
target_link_libraries(s7core_indexed_benchmark PRIVATE s7core)
target_compile_definitions(s7core_indexed_benchmark PRIVATE
    S7_PENDULUM_DIAGRAM="${PROJECT_SOURCE_DIR}/examples/double_pendulum_full.s7diagram")
s7_enable_project_warnings(s7core_indexed_benchmark)

# Opt-in buffered FFT convolution workload for studying expensive independent
# branches. FFTW remains optional and is not a runtime/core dependency.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(S7_BENCH_FFTW3 QUIET IMPORTED_TARGET fftw3)
    if(S7_BENCH_FFTW3_FOUND)
        add_executable(s7core_fft_convolution_benchmark EXCLUDE_FROM_ALL
            benchmarks/fft_convolution_branches.cpp)
        target_link_libraries(s7core_fft_convolution_benchmark PRIVATE
            PkgConfig::S7_BENCH_FFTW3 Threads::Threads)
        s7_enable_project_warnings(s7core_fft_convolution_benchmark)
    endif()
endif()

s7_add_test_executable(s7core_grid_scan_smoke tests/grid_scan_smoke.cpp)
target_link_libraries(s7core_grid_scan_smoke PRIVATE s7core)
add_test(NAME s7core_grid_scan_smoke COMMAND s7core_grid_scan_smoke)

s7_add_test_executable(s7core_round_trip_smoke tests/round_trip_smoke.cpp)
target_link_libraries(s7core_round_trip_smoke PRIVATE s7core)
s7_enable_project_warnings(s7core_round_trip_smoke)
add_test(NAME s7core_round_trip_smoke COMMAND s7core_round_trip_smoke)
