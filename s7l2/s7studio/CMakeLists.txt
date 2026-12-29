# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets PrintSupport)
# Observation viewers: Qt Graphs (2D) and Qt Quick 3D in QQuickWidget. 6.9 is
# the first release with GraphsView.plotArea, which cursor-anchored zooming
# needs (src/viewers/qml/LinePlot.qml).
find_package(Qt6 6.9 REQUIRED COMPONENTS Qml Quick QuickWidgets Graphs Quick3D)

# Diagram model, scene, router and file format: shared by Studio and its tests.
# Printing and PDF export (docs/STUDIO_PRINTING_0.2.0.md): shared page
# rendering for diagrams and viewers.
add_library(s7studio_print STATIC
    src/printing/print_document.cpp src/printing/print_document.hpp
    src/printing/print_actions.cpp src/printing/print_actions.hpp
    src/printing/preview_dialog.cpp src/printing/preview_dialog.hpp
)
target_include_directories(s7studio_print PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(s7studio_print PUBLIC Qt6::Core Qt6::Gui Qt6::Widgets Qt6::PrintSupport)
set_target_properties(s7studio_print PROPERTIES AUTOMOC ON)
add_dependencies(s7studio_print s7studio_build_identity)
target_include_directories(s7studio_print PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
s7_enable_project_warnings(s7studio_print)

add_library(s7studio_diagram STATIC
    src/diagram_print.cpp
    src/diagram_print.hpp
    src/diagram_print_dialog.cpp
    src/diagram_print_dialog.hpp
    src/diagram/items.cpp
    src/diagram/items.hpp
    src/diagram/element_ports.cpp
    src/diagram/element_ports.hpp
    src/diagram/net_model.cpp
    src/diagram/net_model.hpp
    src/diagram/wire_router.cpp
    src/diagram/wire_router.hpp
    src/diagram/clipboard.cpp
    src/diagram/connection_planner.cpp
    src/diagram/connection_planner.hpp
    src/diagram/diagram_change.hpp
    src/diagram/diagram_edit_policy.cpp
    src/diagram/diagram_edit_policy.hpp
    src/diagram/diagram_geometry.cpp
    src/diagram/diagram_geometry.hpp
    src/diagram/diagram_interaction.cpp
    src/diagram/diagram_interaction.hpp
    src/diagram/diagram_routing.cpp
    src/diagram/diagram_routing.hpp
    src/diagram/wire_removal_planner.cpp
    src/diagram/wire_removal_planner.hpp
    src/diagram/wire_context_menu.cpp
    src/diagram/wire_context_menu.hpp
    src/diagram/diagram_scene.cpp
    src/diagram/diagram_scene.hpp
    src/diagram_document.cpp
    src/diagram_document.hpp
    src/diagram_format.hpp
    src/scene_serializer.cpp
    src/scene_serializer.hpp
    src/wire_type_labels.cpp
    src/wire_type_labels.hpp
    src/element_requirements.cpp
    src/element_requirements.hpp
)
target_include_directories(s7studio_diagram PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${PROJECT_SOURCE_DIR}/s7core/include
    ${PROJECT_SOURCE_DIR}/s7net/include
    ${PROJECT_SOURCE_DIR}/s7observe/include
    ${PROJECT_SOURCE_DIR}/s7runtime/include
    ${PROJECT_SOURCE_DIR}/s7transport/include
)
target_link_libraries(s7studio_diagram PUBLIC
    s7studio_print
    s7io
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    qschematic-static
    s7core
    s7net
    s7observe
    s7plugins
    Boost::json
)
set_target_properties(s7studio_diagram PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_diagram)

# Observation viewers (docs/STUDIO_OBSERVATION_VIEWERS.md): the viewer
# registry, manager and shared plot/3D components, and the Scope, Phase
# Portrait and 3D Phase Trajectory windows. Shared by Studio and its tests.
add_library(s7studio_observation STATIC
    src/observation/live_acquisition.cpp src/observation/live_acquisition.hpp
    src/observation/live_trigger.cpp
    src/observation/observation_source.cpp
    src/observation/observation_source.hpp
    src/observation/run_metadata.cpp src/observation/run_metadata.hpp
)
target_include_directories(s7studio_observation PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(s7studio_observation PUBLIC Qt6::Core s7core PRIVATE Boost::headers)
s7_enable_project_warnings(s7studio_observation)

add_custom_target(s7studio_build_identity
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/generated/s7studio_build_identity.hpp"
    COMMAND ${CMAKE_COMMAND} "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/generated/s7studio_build_identity.hpp"
        "-DVERSION=${CMAKE_PROJECT_VERSION}"
        "-DCOMPILER=${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_identity.cmake"
    VERBATIM)
add_library(s7studio_run_provenance STATIC src/run_provenance.cpp src/run_provenance.hpp)
add_dependencies(s7studio_run_provenance s7studio_build_identity)
target_include_directories(s7studio_run_provenance PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(s7studio_run_provenance PUBLIC s7studio_observation s7core s7net Qt6::Core Boost::json)
s7_enable_project_warnings(s7studio_run_provenance)
target_link_libraries(s7studio_diagram PUBLIC s7studio_run_provenance)

add_library(s7studio_local_runner STATIC src/local_schema_runner.cpp src/local_schema_runner.hpp
    src/observation/probe_block_ring.hpp)
target_include_directories(s7studio_local_runner PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${PROJECT_SOURCE_DIR}/s7hardware/include ${PROJECT_SOURCE_DIR}/s7transport/include)
target_link_libraries(s7studio_local_runner PUBLIC s7studio_run_provenance s7observe s7node Threads::Threads)
set_target_properties(s7studio_local_runner PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_local_runner)

add_library(s7studio_results STATIC
    src/scope_recording.cpp src/scope_recording.hpp
    src/observation/scope_results.cpp src/observation/scope_results.hpp
)
target_include_directories(s7studio_results PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(s7studio_results PUBLIC s7studio_observation Qt6::Core)
s7_enable_project_warnings(s7studio_results)

# Studio analysis is independent of the out-of-tree s7spectral runtime plugin.
# find_path/find_library obey the Windows toolchain's sysroot search policy.
find_path(S7STUDIO_FFTW_INCLUDE_DIR fftw3.h REQUIRED)
find_library(S7STUDIO_FFTW_LIBRARY NAMES fftw3 libfftw3-3 REQUIRED)
add_library(s7studio_analysis STATIC
    src/analysis/result_file.cpp src/analysis/result_file.hpp
    src/analysis/surface_grid.cpp src/analysis/surface_grid.hpp
    src/analysis/fft.cpp src/analysis/fft.hpp
    src/analysis/spectrum.cpp src/analysis/spectrum.hpp
    src/analysis/live_spectrum.cpp src/analysis/live_spectrum.hpp
    src/analysis/spectrum_worker.cpp src/analysis/spectrum_worker.hpp
    src/analysis/time_view_worker.cpp src/analysis/time_view_worker.hpp)
target_sources(s7studio_analysis PRIVATE
    src/analysis/window_inspection.cpp src/analysis/window_inspection.hpp
    src/analysis/worker_pool.cpp src/analysis/worker_pool.hpp
    src/analysis/pair_analysis.cpp src/analysis/pair_analysis.hpp src/analysis/pair_worker.cpp)
target_include_directories(s7studio_analysis PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src PRIVATE ${S7STUDIO_FFTW_INCLUDE_DIR})
target_link_libraries(s7studio_analysis PUBLIC s7studio_observation PRIVATE ${S7STUDIO_FFTW_LIBRARY})
s7_enable_project_warnings(s7studio_analysis)

add_library(s7studio_viewers STATIC
    src/viewers/analysis_action.hpp
    src/viewers/analysis_preview.cpp src/viewers/analysis_preview.hpp
    src/viewers/time_frequency_window.cpp src/viewers/time_frequency_window.hpp
    src/viewers/response_window.cpp src/viewers/response_window.hpp
    src/viewers/surface_plot.cpp src/viewers/surface_plot.hpp
    src/viewers/surface_window.cpp src/viewers/surface_window.hpp
    src/viewers/sweep_window.cpp src/viewers/sweep_window.hpp
    src/viewers/signal_statistics_window.cpp src/viewers/signal_statistics_window.hpp
    src/viewers/observer_presentation.cpp src/viewers/observer_presentation.hpp
    src/viewers/trajectory_plot.cpp src/viewers/trajectory_plot.hpp
    src/instrument_controls.cpp src/instrument_controls.hpp
    src/viewers/observation_viewer.hpp
    src/viewers/observation_viewer.cpp
    src/viewers/array_viewer.cpp
    src/viewers/plot_print.cpp src/viewers/plot_print.hpp
    src/viewers/viewer_print.cpp src/viewers/viewer_print.hpp
    src/viewers/video_frame.cpp
    src/viewers/waterfall_history.cpp
    src/viewers/waterfall_view.cpp
    src/viewers/viewer_registry.cpp
    src/viewers/viewer_registry.hpp
    src/viewers/viewer_manager.cpp
    src/viewers/viewer_manager.hpp
    src/observation/step_aligner.hpp
    src/viewers/line_plot_view.cpp
    src/viewers/line_plot_view.hpp
    src/viewers/spectrum_view.cpp src/viewers/spectrum_view.hpp
    src/viewers/pair_analysis_view.cpp src/viewers/pair_analysis_view.hpp
    src/viewers/window_inspection_panel.cpp src/viewers/window_inspection_panel.hpp
    src/viewers/quick_support.cpp
    src/viewers/quick_support.hpp
    src/viewers/trajectory_geometry.cpp
    src/viewers/trajectory_geometry.hpp
    src/scope_sample.hpp
    src/live_oscilloscope_window.cpp src/live_oscilloscope_window.hpp
    src/viewers/live_spectrum_window.cpp src/viewers/live_spectrum_window.hpp
    src/scope_view_window.cpp
    src/scope_view_window.hpp
    src/phase_portrait_view_window.cpp
    src/phase_portrait_view_window.hpp
    src/phase_trajectory_3d_view_window.cpp
    src/phase_trajectory_3d_view_window.hpp
)
qt_add_resources(s7studio_viewers s7studio_viewers_qml
    PREFIX /s7studio/viewers
    BASE src/viewers/qml
    FILES
        src/viewers/qml/LinePlot.qml
        src/viewers/qml/Trajectory3D.qml
        src/viewers/qml/Surface3D.qml
)
target_include_directories(s7studio_viewers PRIVATE ${PROJECT_SOURCE_DIR}/s7spectral/include ${PROJECT_SOURCE_DIR}/s7wavelet/include)
target_include_directories(s7studio_viewers PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(s7studio_viewers PUBLIC
    s7core s7observe
    s7studio_observation s7studio_results s7studio_analysis
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::PrintSupport
    s7studio_print
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickWidgets
    Qt6::Graphs
    Qt6::Quick3D
)
set_target_properties(s7studio_viewers PROPERTIES AUTOMOC ON)
s7_embed_metadata(s7studio_viewers resources/observer_metadata.json observer_metadata)
s7_enable_project_warnings(s7studio_viewers)

add_library(s7studio_app OBJECT
    src/editor_actions.cpp src/editor_actions.hpp
    src/help_dialogs.cpp src/help_dialogs.hpp
    src/lab_workspace.cpp src/lab_workspace.hpp
    src/parameter_editor.cpp src/parameter_editor.hpp
    src/element_documentation.cpp src/element_documentation.hpp
    src/library_element.cpp src/library_element.hpp
    src/schema_tabs.cpp src/schema_tabs.hpp
    src/main_window.cpp
    src/main_window_network.cpp
    src/document_session.cpp src/document_session.hpp
    src/main_window.hpp
    src/main_window_builder.cpp
    src/main_window_builder.hpp
    src/model_run_controller.cpp
    src/network_task_runner.cpp src/network_task_runner.hpp
    src/studio_control_client.cpp src/studio_control_client.hpp
    src/studio_network_service.cpp src/studio_network_service.hpp
    src/is_schema_runner.hpp
    src/model_run_controller.hpp
    src/json_utils.hpp
    src/local_runtime_v2.hpp
    src/element_picker_panel.cpp
    src/element_picker_panel.hpp
    src/headless_nodes_panel.cpp
    src/headless_nodes_panel.hpp
    src/node_discovery.cpp src/node_discovery.hpp
    resources/icons.qrc
    resources/demo_startup.s7diagram
    src/deployment_support.cpp
    src/deployment_support.hpp
    src/diagram_editor.hpp
    src/diagram_editor.cpp
    src/diagram_ruler.hpp
    src/diagram_ruler.cpp
    src/tool_windows.hpp
    src/tool_windows.cpp
    src/tool_panels.hpp
    src/tool_panels.cpp
    src/observers_panel.cpp src/observers_panel.hpp
    src/ui_icons.hpp
    src/ui_icons.cpp
)

add_dependencies(s7studio_app s7studio_build_identity)
add_dependencies(s7studio_app s7noise s7audio_plugin)
target_compile_definitions(s7studio_app PRIVATE
    S7_STUDIO_NOISE_PLUGIN="$<TARGET_FILE_NAME:s7noise>"
    S7_STUDIO_AUDIO_PLUGIN="$<TARGET_FILE_NAME:s7audio_plugin>"
    # File suffix of the analysis plugins built out of tree.
    S7_STUDIO_MODULE_SUFFIX="${CMAKE_SHARED_MODULE_SUFFIX}")
if(TARGET s7sdr_plugin)
    add_dependencies(s7studio_app s7sdr_plugin s7radio_plugin)
    target_compile_definitions(s7studio_app PRIVATE
        S7_STUDIO_SDR_PLUGIN="$<TARGET_FILE_NAME:s7sdr_plugin>"
        S7_STUDIO_RADIO_PLUGIN="$<TARGET_FILE_NAME:s7radio_plugin>")
endif()
target_compile_definitions(s7studio_app PRIVATE S7STUDIO_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples")
target_include_directories(s7studio_app PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(GLOB_RECURSE S7STUDIO_EXAMPLE_HELP CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/examples/*.md)
file(GLOB_RECURSE S7STUDIO_EDUCATION_HELP CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/education/*.md)
qt_add_resources(s7studio_app s7studio_help
    PREFIX /s7studio/help BASE ${PROJECT_SOURCE_DIR}
    FILES
        ${PROJECT_SOURCE_DIR}/docs/STUDIO_USER_GUIDE.md
        ${PROJECT_SOURCE_DIR}/docs/DIAGRAM_SYMBOLS.md
        ${PROJECT_SOURCE_DIR}/docs/SIGNAL_SOURCES.md
        ${PROJECT_SOURCE_DIR}/docs/INTEGRATORS.md
        ${PROJECT_SOURCE_DIR}/docs/INTEGRATOR_REFERENCES.md
        ${PROJECT_SOURCE_DIR}/docs/TRAPEZOID_INTEGRATION.md
        ${PROJECT_SOURCE_DIR}/docs/COUPLED_INTEGRATION.md
        ${PROJECT_SOURCE_DIR}/docs/STATE_SPACE_ELEMENTS.md
        ${PROJECT_SOURCE_DIR}/docs/SAMPLING_ELEMENTS.md
        ${PROJECT_SOURCE_DIR}/docs/images/euler_delay_realizations.png
        ${PROJECT_SOURCE_DIR}/docs/images/integrator_mappings.png
        ${PROJECT_SOURCE_DIR}/docs/images/integrator_oscillators.png
        ${PROJECT_SOURCE_DIR}/docs/images/basic_symbols.png
        ${PROJECT_SOURCE_DIR}/docs/images/basic_symbols_compact.png
        ${PROJECT_SOURCE_DIR}/docs/LIVE_OSCILLOSCOPE_PROTOTYPE.md
        ${PROJECT_SOURCE_DIR}/docs/STUDIO_SPECTRUM.md
        ${PROJECT_SOURCE_DIR}/docs/CONVOLUTION.md
        ${PROJECT_SOURCE_DIR}/docs/STUDIO_PAIR_ANALYSIS.md
        ${PROJECT_SOURCE_DIR}/docs/STUDIO_WINDOW_INSPECTION.md
        ${PROJECT_SOURCE_DIR}/docs/STUDIO_TRIGGERING.md
        ${PROJECT_SOURCE_DIR}/docs/LIVE_OSCILLOSCOPE_DESIGN.md
        ${PROJECT_SOURCE_DIR}/docs/STUDIO_EXAMPLES.md
        ${PROJECT_SOURCE_DIR}/docs/SCOPE_RESULTS.md
        ${PROJECT_SOURCE_DIR}/docs/STUDIO_ANALYSIS_TESTING.md
        ${PROJECT_SOURCE_DIR}/docs/STUDIO_OBSERVATION_VIEWERS.md
        ${PROJECT_SOURCE_DIR}/docs/STUDIO_OBSERVERS_DOCK.md
        ${PROJECT_SOURCE_DIR}/docs/NUMERICAL_VALIDATION_MATRIX.md
        ${PROJECT_SOURCE_DIR}/docs/NUMERICAL_RESULTS_INDEX.md
        ${PROJECT_SOURCE_DIR}/docs/RELEASE_0.2.0_NOTES.md
        ${PROJECT_SOURCE_DIR}/docs/RELEASE_0.3.0_NOTES.md
        ${PROJECT_SOURCE_DIR}/docs/RELEASE_0.3.1_NOTES.md
        ${PROJECT_SOURCE_DIR}/docs/RELEASE_0.3.1.md
        ${PROJECT_SOURCE_DIR}/docs/RELEASE_0.3.1_WORKPLAN.md
        ${PROJECT_SOURCE_DIR}/docs/PLUGIN_INTERFACE.md
        ${PROJECT_SOURCE_DIR}/docs/RECORDING_FORMAT.md
        ${PROJECT_SOURCE_DIR}/docs/INSTALL.md
        ${PROJECT_SOURCE_DIR}/docs/RELEASE_0.3.0.md
        ${PROJECT_SOURCE_DIR}/docs/RELEASE_0.3.0_GSTREAMER.md
        ${PROJECT_SOURCE_DIR}/docs/RELEASE_0.3.0_WORKPLAN.md
        ${PROJECT_SOURCE_DIR}/docs/HARDWARE_IO.md
        ${PROJECT_SOURCE_DIR}/docs/HARDWARE_IO_LIVE_TESTS.md
        ${PROJECT_SOURCE_DIR}/docs/VIDEO_IO_FRAME_DESIGN.md
        ${PROJECT_SOURCE_DIR}/docs/VIDEO_IO_FULL_HD.md
        ${PROJECT_SOURCE_DIR}/docs/OPEN_PROBLEMS.md
        ${PROJECT_SOURCE_DIR}/docs/NATIVE_LINUX_PACKAGES.md
        ${PROJECT_SOURCE_DIR}/docs/WINDOWS_BUILD.md
        ${PROJECT_SOURCE_DIR}/s7gstreamer/README.md
        ${PROJECT_SOURCE_DIR}/tools/linux/NOTES.md
        ${S7STUDIO_EXAMPLE_HELP}
        ${S7STUDIO_EDUCATION_HELP}
)
qt_add_resources(s7studio_app s7studio_legal
    PREFIX /s7studio/legal BASE ${PROJECT_SOURCE_DIR}/..
    FILES
        ${PROJECT_SOURCE_DIR}/../LICENSING.md
        ${PROJECT_SOURCE_DIR}/../THIRD_PARTY_NOTICES.md
        ${PROJECT_SOURCE_DIR}/../LICENSES/GPL-3.0-or-later.txt
)

target_include_directories(s7studio_app PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${PROJECT_SOURCE_DIR}/s7core/include
    ${PROJECT_SOURCE_DIR}/s7net/include
    ${PROJECT_SOURCE_DIR}/s7observe/include
    ${PROJECT_SOURCE_DIR}/s7runtime/include
    ${PROJECT_SOURCE_DIR}/s7transport/include
)

target_link_libraries(s7studio_app PUBLIC
    s7studio_local_runner
    s7studio_diagram
    s7studio_viewers
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    qschematic-static
    s7core
    s7net
    s7observe
    Boost::json
    ${CMAKE_DL_LIBS}
    Threads::Threads
)

set_target_properties(s7studio_app PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

if (TARGET s7noise)
    add_dependencies(s7studio_app s7noise)
endif()

s7_enable_project_warnings(s7studio_app)

add_executable(s7studio src/main.cpp)
add_dependencies(s7studio s7runtime)
target_compile_definitions(s7studio PRIVATE S7STUDIO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    S7STUDIO_VERSION="${CMAKE_PROJECT_VERSION}")
target_link_libraries(s7studio PRIVATE s7studio_app)
# --help, --version and unknown options answer without opening a window.
add_test(NAME s7studio_cli_help COMMAND s7studio --help)
add_test(NAME s7studio_cli_version COMMAND s7studio --version)
add_test(NAME s7studio_cli_unknown_option COMMAND s7studio --no-such-option)
set_tests_properties(s7studio_cli_help PROPERTIES PASS_REGULAR_EXPRESSION "Usage: s7studio" TIMEOUT 20)
set_tests_properties(s7studio_cli_version PROPERTIES PASS_REGULAR_EXPRESSION "^S7 Studio ${CMAKE_PROJECT_VERSION}\n$" TIMEOUT 20)
# The message, not just a failure: with no display a window also fails.
set_tests_properties(s7studio_cli_unknown_option PROPERTIES
    PASS_REGULAR_EXPRESSION "unknown option '--no-such-option'" TIMEOUT 20)
# With no display, a window would fail to start; these must not need one.
set_tests_properties(s7studio_cli_help s7studio_cli_version s7studio_cli_unknown_option
    PROPERTIES ENVIRONMENT "DISPLAY=;WAYLAND_DISPLAY=;QT_QPA_PLATFORM=")
add_test(NAME s7studio_bundled_demo COMMAND s7studio --bundled-demo-check)
set_tests_properties(s7studio_bundled_demo PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

add_test(NAME s7studio_smoke COMMAND s7studio --smoke)
add_test(NAME s7studio_wire_types
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/wire_types_test.sh $<TARGET_FILE:s7studio> ${CMAKE_CURRENT_SOURCE_DIR}/tests)

add_test(NAME s7studio_deployment_diagram
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/deployment_diagram_test.sh $<TARGET_FILE:s7studio> ${CMAKE_CURRENT_SOURCE_DIR}/tests)
set_tests_properties(s7studio_wire_types s7studio_deployment_diagram PROPERTIES ENVIRONMENT "${S7_SCRIPT_TEST_ENV}")

add_test(NAME s7studio_edit_check
    COMMAND s7studio --edit-check ${CMAKE_CURRENT_SOURCE_DIR}/tests/wire_types_ok.json)
set_tests_properties(s7studio_edit_check PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Trust shown by the Headless Nodes panel, against fake nodes (honest,
# impostor, plain) in the test process.
s7_add_test_executable(s7studio_nodes_panel_test
    tests/nodes_panel_test.cpp
    src/headless_nodes_panel.cpp
    src/headless_nodes_panel.hpp
    src/node_discovery.cpp src/node_discovery.hpp
    src/studio_control_client.cpp src/studio_control_client.hpp
    src/network_task_runner.cpp src/network_task_runner.hpp
)
target_include_directories(s7studio_nodes_panel_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/s7transport/include)
target_link_libraries(s7studio_nodes_panel_test PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets s7transport Boost::json Threads::Threads)
target_compile_definitions(s7studio_nodes_panel_test PRIVATE S7_TEST_CERT_DIR="${PROJECT_SOURCE_DIR}/s7runtime/examples/certs")
set_target_properties(s7studio_nodes_panel_test PROPERTIES AUTOMOC ON)
add_test(NAME s7studio_nodes_panel_trust COMMAND s7studio_nodes_panel_test)
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND AND NOT CMAKE_CROSSCOMPILING)
    add_test(NAME s7studio_tls_server_name COMMAND Python3::Interpreter
        "${PROJECT_SOURCE_DIR}/tools/check_tls_server_name.py" $<TARGET_FILE:s7studio_nodes_panel_test>
        "${PROJECT_SOURCE_DIR}/s7runtime/examples/certs" --studio)
    set_tests_properties(s7studio_tls_server_name PROPERTIES TIMEOUT 30)
endif()

s7_add_test_executable(s7studio_node_discovery_test tests/node_discovery_test.cpp)
target_link_libraries(s7studio_node_discovery_test PRIVATE s7studio_app)
s7_enable_project_warnings(s7studio_node_discovery_test)
add_test(NAME s7studio_node_discovery COMMAND s7studio_node_discovery_test)

s7_add_test_executable(s7studio_network_service_test tests/studio_network_service_test.cpp)
target_link_libraries(s7studio_network_service_test PRIVATE s7studio_app)
target_compile_definitions(s7studio_network_service_test PRIVATE S7_TEST_CERT_DIR="${PROJECT_SOURCE_DIR}/s7runtime/examples/certs")
s7_enable_project_warnings(s7studio_network_service_test)
add_test(NAME s7studio_network_service COMMAND s7studio_network_service_test)
if(WIN32 AND CMAKE_CROSSCOMPILING)
    # Avoid overlapping these short control tests with GUI processes in the
    # shared Wine prefix: the parallel qualification stalled, isolated runs did not.
    set_tests_properties(s7studio_node_discovery s7studio_network_service
        PROPERTIES RUN_SERIAL TRUE TIMEOUT 90)
endif()

foreach(layout_case wire_types_ok layout_loops)
    add_test(NAME s7studio_layout_${layout_case}
        COMMAND s7studio --layout-check ${CMAKE_CURRENT_SOURCE_DIR}/tests/${layout_case}.json)
    set_tests_properties(s7studio_layout_${layout_case} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endforeach()

# Diagram editing: connection rules, wire trees, routing, undo, file round trips.
s7_add_test_executable(s7studio_array_persistence_test tests/array_persistence_test.cpp)
target_compile_definitions(s7studio_array_persistence_test PRIVATE S7_ARRAY_VIEW_EXAMPLES="${PROJECT_SOURCE_DIR}/examples")
target_link_libraries(s7studio_array_persistence_test PRIVATE s7studio_diagram s7studio_local_runner s7studio_viewers s7audio s7net)
s7_add_test_executable(s7studio_diagram_print_test tests/diagram_print_test.cpp)
target_compile_definitions(s7studio_diagram_print_test PRIVATE S7_PRINT_TEST_EXAMPLES="${PROJECT_SOURCE_DIR}/examples")
target_link_libraries(s7studio_diagram_print_test PRIVATE s7studio_diagram s7studio_print)
s7_enable_project_warnings(s7studio_diagram_print_test)
add_test(NAME s7studio_diagram_print COMMAND s7studio_diagram_print_test)
set_tests_properties(s7studio_diagram_print PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
s7_add_test_executable(s7studio_plot_print_test tests/plot_print_test.cpp)
target_link_libraries(s7studio_plot_print_test PRIVATE s7studio_viewers s7studio_print)
s7_enable_project_warnings(s7studio_plot_print_test)
add_test(NAME s7studio_plot_print COMMAND s7studio_plot_print_test)
set_tests_properties(s7studio_plot_print PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_test(NAME s7studio_array_persistence COMMAND s7studio_array_persistence_test)
set_tests_properties(s7studio_array_persistence PROPERTIES TIMEOUT 30 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Waterfall PSD and audio block PSD need the s7spectral plugin, which
# s7spectral_sdk_smoke builds against the installed SDK.
add_test(NAME s7studio_array_persistence_spectral COMMAND s7studio_array_persistence_test)
set_tests_properties(s7studio_array_persistence_spectral PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77
    FIXTURES_REQUIRED s7spectral_plugin
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;S7_ARRAY_TEST_SPECTRAL_PLUGIN=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/build/libs7spectral${CMAKE_SHARED_MODULE_SUFFIX}")

s7_add_test_executable(s7studio_diagram_test tests/diagram_test.cpp)
target_link_libraries(s7studio_diagram_test PRIVATE s7studio_diagram ${CMAKE_DL_LIBS} Threads::Threads)
set_target_properties(s7studio_diagram_test PROPERTIES AUTOMOC ON)
add_test(NAME s7studio_diagram COMMAND s7studio_diagram_test)
set_tests_properties(s7studio_diagram PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
if (TARGET s7noise)
    # Finding a required plugin on load (element_requirements).
    add_dependencies(s7studio_diagram_test s7noise)
    target_compile_definitions(s7studio_diagram_test PRIVATE S7_TEST_NOISE_PLUGIN_DIR="$<TARGET_FILE_DIR:s7noise>")
endif()

s7_add_test_executable(s7studio_scope_view_test tests/scope_view_test.cpp)
target_link_libraries(s7studio_scope_view_test PRIVATE s7studio_viewers)
set_target_properties(s7studio_scope_view_test PROPERTIES AUTOMOC ON)
add_test(NAME s7studio_scope_view COMMAND s7studio_scope_view_test)
set_tests_properties(s7studio_scope_view PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_test(NAME s7studio_scope_run COMMAND s7studio --scope-run-check)
set_tests_properties(s7studio_scope_run PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

s7_add_test_executable(s7studio_coupled_pendulum_test
    tests/coupled_pendulum_test.cpp
)
target_include_directories(s7studio_coupled_pendulum_test PRIVATE ${PROJECT_SOURCE_DIR}/s7tests)
target_link_libraries(s7studio_coupled_pendulum_test PRIVATE s7studio_local_runner s7studio_diagram s7studio_observation Threads::Threads)
target_compile_definitions(s7studio_coupled_pendulum_test PRIVATE
    S7_PENDULUM_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples/double_pendulum")
set_target_properties(s7studio_coupled_pendulum_test PROPERTIES AUTOMOC ON)
add_test(NAME s7studio_coupled_pendulum COMMAND s7studio_coupled_pendulum_test)
set_tests_properties(s7studio_coupled_pendulum PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 600)

s7_add_test_executable(s7studio_nonlinear_pendulum_test
    tests/nonlinear_pendulum_test.cpp
)
target_include_directories(s7studio_nonlinear_pendulum_test PRIVATE ${PROJECT_SOURCE_DIR}/s7tests)
target_link_libraries(s7studio_nonlinear_pendulum_test PRIVATE s7studio_local_runner s7studio_diagram s7studio_viewers Threads::Threads)
target_compile_definitions(s7studio_nonlinear_pendulum_test PRIVATE
    S7_SINGLE_PENDULUM_DIR="${PROJECT_SOURCE_DIR}/examples/pendulum"
    S7_SINGLE_PENDULUM_STUDIO_REPORT_DIR="${CMAKE_CURRENT_BINARY_DIR}/nonlinear_pendulum")
set_target_properties(s7studio_nonlinear_pendulum_test PROPERTIES AUTOMOC ON)
add_test(NAME s7studio_nonlinear_pendulum COMMAND s7studio_nonlinear_pendulum_test)
set_tests_properties(s7studio_nonlinear_pendulum PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 600)

s7_add_test_executable(s7studio_scope_lifecycle_test
    tests/scope_lifecycle_test.cpp
)
target_include_directories(s7studio_scope_lifecycle_test PRIVATE ${PROJECT_SOURCE_DIR}/s7tests)
target_link_libraries(s7studio_scope_lifecycle_test PRIVATE s7studio_local_runner s7studio_diagram s7studio_viewers Threads::Threads)
target_compile_definitions(s7studio_scope_lifecycle_test PRIVATE
    S7_SINGLE_PENDULUM_DIR="${PROJECT_SOURCE_DIR}/examples/pendulum")
set_target_properties(s7studio_scope_lifecycle_test PROPERTIES AUTOMOC ON)
add_test(NAME s7studio_scope_lifecycle COMMAND s7studio_scope_lifecycle_test)
set_tests_properties(s7studio_scope_lifecycle PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

add_test(NAME s7studio_recent_diagrams COMMAND s7studio --recent-diagrams-check)
set_tests_properties(s7studio_recent_diagrams PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

add_test(NAME s7studio_phase_portrait COMMAND s7studio --phase-portrait-check)
set_tests_properties(s7studio_phase_portrait PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 180)

add_test(NAME s7studio_phase_trajectory_3d COMMAND s7studio --phase-trajectory-3d-check)
set_tests_properties(s7studio_phase_trajectory_3d PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 180)

# Viewer registry, manager routing and lifecycle, step alignment, Qt Graphs
# plot state and the Qt Quick 3D trajectory geometry.
s7_add_test_executable(s7studio_viewers_test tests/viewers_test.cpp)
target_link_libraries(s7studio_viewers_test PRIVATE s7studio_viewers)
set_target_properties(s7studio_viewers_test PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_viewers_test)
add_test(NAME s7studio_viewers COMMAND s7studio_viewers_test)
set_tests_properties(s7studio_viewers PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

s7_add_test_executable(s7studio_element_picker_test tests/element_picker_test.cpp)
target_link_libraries(s7studio_element_picker_test PRIVATE s7studio_app)
s7_enable_project_warnings(s7studio_element_picker_test)
add_test(NAME s7studio_element_picker COMMAND s7studio_element_picker_test)
set_tests_properties(s7studio_element_picker PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

s7_add_test_executable(s7studio_schema_elements_test tests/schema_elements_test.cpp)
target_link_libraries(s7studio_schema_elements_test PRIVATE s7studio_app)
if(TARGET s7sdr_plugin)
    target_compile_definitions(s7studio_schema_elements_test PRIVATE S7_TEST_SDR_PICKER=1
        S7_FM_EXAMPLE="${PROJECT_SOURCE_DIR}/examples/sdr/fm_receiver.s7diagram")
endif()
add_test(NAME s7studio_schema_elements COMMAND s7studio_schema_elements_test)
set_tests_properties(s7studio_schema_elements PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

s7_add_test_executable(s7studio_atomic_file_test tests/atomic_file_test.cpp)
target_include_directories(s7studio_atomic_file_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(s7studio_atomic_file_test PRIVATE Qt6::Core)
add_test(NAME s7studio_atomic_file COMMAND s7studio_atomic_file_test)

s7_add_test_executable(s7studio_document_safety_test tests/document_safety_test.cpp)
target_link_libraries(s7studio_document_safety_test PRIVATE s7studio_app)
add_test(NAME s7studio_document_safety COMMAND s7studio_document_safety_test)
set_tests_properties(s7studio_document_safety PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

s7_add_test_executable(s7studio_network_task_runner_test tests/network_task_runner_test.cpp)
target_link_libraries(s7studio_network_task_runner_test PRIVATE s7studio_app)
add_test(NAME s7studio_network_task_runner COMMAND s7studio_network_task_runner_test)

s7_add_test_executable(s7studio_document_session_test tests/document_session_test.cpp)
target_link_libraries(s7studio_document_session_test PRIVATE s7studio_app)
s7_enable_project_warnings(s7studio_document_session_test)
add_test(NAME s7studio_document_session COMMAND s7studio_document_session_test)

# Real GUI interaction/rendering gates are native-Linux tests. Cross/Wine and
# existing offscreen tests keep their own separately documented coverage.
set(s7_gui_tests_default OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
    set(s7_gui_tests_default ON)
endif()
option(S7_BUILD_GUI_REGRESSION_TESTS "Build native Linux Qt Test/Quick Test GUI suite" ${s7_gui_tests_default})
if(S7_BUILD_GUI_REGRESSION_TESTS)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR "S7 GUI regression wrapper currently supports native Linux only")
    endif()
    find_package(Qt6 6.9 REQUIRED COMPONENTS Test QuickTest)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    s7_add_test_executable(s7studio_gui_capture tests/gui/capture.cpp)
    target_link_libraries(s7studio_gui_capture PRIVATE Qt6::Gui)
    s7_add_test_executable(s7studio_gui_workflows_test tests/gui/workflows_test.cpp)
    add_dependencies(s7studio_gui_workflows_test s7runtime)
    target_include_directories(s7studio_gui_workflows_test PRIVATE "${PROJECT_SOURCE_DIR}/s7tests")
    target_link_libraries(s7studio_gui_workflows_test PRIVATE s7studio_app Qt6::Test)
    target_compile_definitions(s7studio_gui_workflows_test PRIVATE
        S7_GUI_HAS_RADIO=$<BOOL:${S7_BUILD_SDR}>
        S7_GUI_VERSION="${CMAKE_PROJECT_VERSION}"
        S7_GUI_PYTHON="${Python3_EXECUTABLE}"
        S7_GUI_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples"
        S7_GUI_EDUCATION_DIR="${PROJECT_SOURCE_DIR}/education/labs"
        S7_TEST_CERT_DIR="${PROJECT_SOURCE_DIR}/s7runtime/examples/certs")
    set_target_properties(s7studio_gui_workflows_test PROPERTIES AUTOMOC ON)
    s7_add_test_executable(s7studio_gui_quick_test tests/gui/quick_test.cpp)
    target_link_libraries(s7studio_gui_quick_test PRIVATE s7studio_viewers Qt6::Test Qt6::QuickTest)
    target_compile_definitions(s7studio_gui_quick_test PRIVATE S7_GUI_QML_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/gui/qml")
    set_target_properties(s7studio_gui_quick_test PROPERTIES AUTOMOC ON)
    foreach(suite workflows lineplot trajectory)
        set(gui_args)
        set(gui_timeout 120)
        if(suite STREQUAL "workflows")
            set(gui_target s7studio_gui_workflows_test)
            # Includes the viewer open/close/quit and unchanged-run matrix.
            # The education viewer checks include full and selected-interval analysis.
            # The expanded audio/SDR collection takes over six minutes on Fedora.
            # This serial whole-suite limit leaves individual action deadlines intact.
            set(gui_timeout 540)
        else()
            set(gui_target s7studio_gui_quick_test)
            list(APPEND gui_args -input "${CMAKE_CURRENT_SOURCE_DIR}/tests/gui/qml/tst_${suite}.qml")
        endif()
        set(graphics_args)
        if(suite STREQUAL "trajectory")
            list(APPEND graphics_args --graphics)
        endif()
        add_test(NAME s7studio_gui_${suite}
            COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
                --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/${suite}"
                --capture $<TARGET_FILE:s7studio_gui_capture> --timeout ${gui_timeout} ${graphics_args}
                -- $<TARGET_FILE:${gui_target}> ${gui_args})
        math(EXPR gui_ctest_timeout "${gui_timeout} + 30")
        set_tests_properties(s7studio_gui_${suite} PROPERTIES
            LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT ${gui_ctest_timeout})
    endforeach()
    set_property(TEST s7studio_gui_trajectory APPEND PROPERTY LABELS "rendering;quick3d")
    set_tests_properties(s7studio_gui_workflows PROPERTIES RUN_SERIAL TRUE)
    if(TARGET s7radio_plugin)
        set(adsb_gui_test educationSdrAdsb)
    endif()
    add_test(NAME s7studio_gui_education_media
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-media"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test>
                educationAudioToneEq educationAudioEcho educationAudioReverb educationAudioModulatedDelay educationAudioTremoloVibrato educationAudioPitchTime educationAudioPedalboard educationAudioNoiseGate
                educationAudioCompressor educationAudioLimiter educationSdrSpectrum educationSdrReceiver educationSdrGainControl educationSdrAm educationSdrFm educationSdrOok educationSdrFsk educationSdrPam educationSdrQam educationSdrRrc educationSdrErrorRates educationSdrCarrierRecovery educationSdrSymbolTiming educationSdrFrameAcquisition educationSdrEqualization educationSdrClocks ${adsb_gui_test})
    set_tests_properties(s7studio_gui_education_media PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150)
    add_test(NAME s7studio_gui_sdr_psd
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/sdr-psd"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 90
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationSdrPeriodogram)
    set_tests_properties(s7studio_gui_sdr_psd PROPERTIES LABELS "gui;qt-regression"
        FIXTURES_REQUIRED s7spectral_plugin SKIP_RETURN_CODE 77 TIMEOUT 120
        ENVIRONMENT "S7_EDUCATION_SPECTRAL_PLUGIN=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/build/libs7spectral${CMAKE_SHARED_MODULE_SUFFIX}")
    add_test(NAME s7studio_gui_audio_fft
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/audio-fft"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 90
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationAudioFftConvolution)
    set_tests_properties(s7studio_gui_audio_fft PROPERTIES LABELS "gui;qt-regression"
        FIXTURES_REQUIRED s7spectral_plugin SKIP_RETURN_CODE 77 TIMEOUT 120
        ENVIRONMENT "S7_EDUCATION_SPECTRAL_PLUGIN=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/build/libs7spectral${CMAKE_SHARED_MODULE_SUFFIX};S7_PLUGIN_PATH=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/build")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
        set(gstreamer_sdk "${PROJECT_BINARY_DIR}/s7gstreamer-sdk-test/sdk/${CMAKE_INSTALL_LIBDIR}/s7")
        add_test(NAME s7studio_gui_gstreamer_audio
            COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
                --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/gstreamer-audio"
                --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 40
                -- $<TARGET_FILE:s7studio_gui_workflows_test> gstreamerAudioProvider)
        set_tests_properties(s7studio_gui_gstreamer_audio PROPERTIES LABELS "gui;qt-regression"
            FIXTURES_REQUIRED gstreamer_sdk SKIP_RETURN_CODE 77 TIMEOUT 60
            SKIP_REGULAR_EXPRESSION "The optional GStreamer provider module is unavailable"
            ENVIRONMENT "S7_HARDWARE_PROVIDER_PATH=${gstreamer_sdk}/providers/libs7gstreamer-provider.so;S7_PLUGIN_PATH=${gstreamer_sdk}/plugins")
    endif()
    add_test(NAME s7studio_gui_sdr_ofdm
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/sdr-ofdm"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 90
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationSdrOfdm educationSdrPilots)
    set_tests_properties(s7studio_gui_sdr_ofdm PROPERTIES LABELS "gui;qt-regression"
        FIXTURES_REQUIRED s7spectral_plugin SKIP_RETURN_CODE 77 TIMEOUT 120
        ENVIRONMENT "S7_EDUCATION_SPECTRAL_PLUGIN=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/build/libs7spectral${CMAKE_SHARED_MODULE_SUFFIX}")
    add_test(NAME s7studio_gui_education_sp06
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-sp06"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test>
                helpExternalBrowserLinks diagramFrameLinks educationFirEditAndRerun)
    set_tests_properties(s7studio_gui_education_sp06 PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150)
    add_test(NAME s7studio_gui_education_foundations
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-foundations"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationFoundations)
    set_tests_properties(s7studio_gui_education_foundations PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150)
    add_test(NAME s7studio_gui_education_linear
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-linear"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationLinear)
    set_tests_properties(s7studio_gui_education_linear PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150)
    add_test(NAME s7studio_gui_education_physics
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-physics"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationPhysics)
    set_tests_properties(s7studio_gui_education_physics PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150)
    add_test(NAME s7studio_gui_education_signals_later
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-signals-later"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 180
            -- $<TARGET_FILE:s7studio_gui_workflows_test>
                educationSignalsLater:SP02 educationSignalsLater:SP04 educationSignalsLater:SP13)
    set_tests_properties(s7studio_gui_education_signals_later PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 210)
    add_test(NAME s7studio_gui_education_wavelet_stft
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-wavelet-stft"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationSignalsLater:SP12)
    set_tests_properties(s7studio_gui_education_wavelet_stft PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150 FIXTURES_REQUIRED s7spectral_plugin
        ENVIRONMENT "S7_EDUCATION_SPECTRAL_PLUGIN=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/build/libs7spectral${CMAKE_SHARED_MODULE_SUFFIX};S7_EDUCATION_WAVELET_PLUGIN=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/wavelet/libs7wavelet${CMAKE_SHARED_MODULE_SUFFIX}")
    add_test(NAME s7studio_gui_education_stochastic
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-stochastic"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 180
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationStochastic)
    set_tests_properties(s7studio_gui_education_stochastic PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 210)
    add_test(NAME s7studio_gui_education_stochastic_xcorr
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-stochastic-xcorr"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationStochastic:IN02)
    set_tests_properties(s7studio_gui_education_stochastic_xcorr PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150 FIXTURES_REQUIRED s7spectral_plugin
        ENVIRONMENT "S7_PLUGIN_PATH=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/build;S7_GUI_SPECTRAL_PLUGIN=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/build/libs7spectral${CMAKE_SHARED_MODULE_SUFFIX}")
    add_test(NAME s7studio_gui_education_state_space
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-state-space"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 180
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationStateSpace)
    set_tests_properties(s7studio_gui_education_state_space PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 210)
    add_test(NAME s7studio_gui_education_estimation
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-estimation"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 240
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationEstimation)
    set_tests_properties(s7studio_gui_education_estimation PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 270
        FIXTURES_REQUIRED s7spectral_plugin
        ENVIRONMENT "S7_EDUCATION_SPECTRAL_PLUGIN=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/build/libs7spectral${CMAKE_SHARED_MODULE_SUFFIX}")
    add_test(NAME s7studio_gui_education_signals
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-signals"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationSignals)
    set_tests_properties(s7studio_gui_education_signals PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150)
    add_test(NAME s7studio_gui_education_lti
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-lti"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationLti)
    set_tests_properties(s7studio_gui_education_lti PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150)
    add_test(NAME s7studio_gui_education_spectral
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-spectral"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationSpectral)
    set_tests_properties(s7studio_gui_education_spectral PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150)
    add_test(NAME s7studio_gui_education_convolution
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-convolution"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> finishedAnalysisFramesStopWaiting educationConvolution)
    set_tests_properties(s7studio_gui_education_convolution PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150)
    add_test(NAME s7studio_gui_education_stft
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-stft"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> hiddenPlotReplacementClearsOldCurves educationStft)
    set_tests_properties(s7studio_gui_education_stft PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 150)
    add_test(NAME s7studio_gui_education_control
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-control"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationControl)
    set_tests_properties(s7studio_gui_education_control PROPERTIES
        ENVIRONMENT "S7_TEST_NO_WELCOME=1" TIMEOUT 150 LABELS "gui;qt-regression")
    add_test(NAME s7studio_gui_education_loop
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-loop"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationLoop)
    set_tests_properties(s7studio_gui_education_loop PROPERTIES TIMEOUT 150 LABELS "gui;qt-regression")
    add_test(NAME s7studio_gui_education_compensator
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-compensator"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationCompensator)
    set_tests_properties(s7studio_gui_education_compensator PROPERTIES TIMEOUT 150 LABELS "gui;qt-regression")
    add_test(NAME s7studio_gui_education_am
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-am"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 120
            -- $<TARGET_FILE:s7studio_gui_workflows_test> educationAm)
    set_tests_properties(s7studio_gui_education_am PROPERTIES TIMEOUT 150 LABELS "gui;qt-regression")
    add_test(NAME s7studio_gui_education_navigation
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/education-navigation"
            --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 90
            -- $<TARGET_FILE:s7studio_gui_workflows_test>
                helpExternalBrowserLinks helpExampleLinks helpExamplePathContainment labWorkspaceCopies exampleReplacementSafety)
    set_tests_properties(s7studio_gui_education_navigation PROPERTIES TIMEOUT 120 LABELS "gui;qt-regression")
    # Every bundled example: open, run as documented, inspect each observer
    # window and analysis tab. Several minutes per shard; label "examples".
    set(s7_gui_example_shards 4)
    math(EXPR s7_gui_example_last "${s7_gui_example_shards} - 1")
    foreach(shard RANGE ${s7_gui_example_last})
        add_test(NAME s7studio_gui_examples_${shard}
            COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
                --artifacts "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/examples-${shard}"
                --capture $<TARGET_FILE:s7studio_gui_capture> --timeout 1700
                -- $<TARGET_FILE:s7studio_gui_workflows_test> bundledExamplesRunAndRender)
        # Studio loads the plugins s7spectral_sdk_smoke builds by itself; the
        # paths only tell the test whether they were built.
        set_tests_properties(s7studio_gui_examples_${shard} PROPERTIES
            LABELS "gui;qt-regression;examples" SKIP_RETURN_CODE 77 TIMEOUT 1800 FIXTURES_REQUIRED s7spectral_plugin
            ENVIRONMENT "S7_GUI_EXAMPLES=${shard}/${s7_gui_example_shards};S7_GUI_SPECTRAL_PLUGIN=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/build/libs7spectral${CMAKE_SHARED_MODULE_SUFFIX};S7_GUI_WAVELET_PLUGIN=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/wavelet/libs7wavelet${CMAKE_SHARED_MODULE_SUFFIX}")
    endforeach()
endif()
if(S7_BUILD_GUI_REGRESSION_TESTS)
    add_test(NAME s7studio_gui_failure_artifacts
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/check_gui_artifacts.py"
            "${PROJECT_SOURCE_DIR}/tools/run_gui_test.py"
            $<TARGET_FILE:s7studio_gui_capture> $<TARGET_FILE:s7studio_gui_workflows_test>
            "${CMAKE_CURRENT_BINARY_DIR}/gui-artifacts/injected-failure")
    set_tests_properties(s7studio_gui_failure_artifacts PROPERTIES
        LABELS "gui;qt-regression" SKIP_RETURN_CODE 77 TIMEOUT 180)
endif()

find_package(Qt6 REQUIRED COMPONENTS Test)
s7_add_test_executable(s7studio_run_lifecycle_test
    tests/run_lifecycle_test.cpp src/model_run_controller.cpp)
target_link_libraries(s7studio_run_lifecycle_test PRIVATE s7studio_local_runner s7studio_diagram s7studio_observation Qt6::Test Threads::Threads)
set_target_properties(s7studio_run_lifecycle_test PROPERTIES AUTOMOC ON)
add_test(NAME s7studio_run_lifecycle COMMAND s7studio_run_lifecycle_test)
set_tests_properties(s7studio_run_lifecycle PROPERTIES TIMEOUT 60)

s7_add_test_executable(s7studio_window_lifecycle_test tests/window_lifecycle_test.cpp)
target_link_libraries(s7studio_window_lifecycle_test PRIVATE s7studio_app Qt6::Test)
set_target_properties(s7studio_window_lifecycle_test PROPERTIES AUTOMOC ON)
add_test(NAME s7studio_window_lifecycle COMMAND s7studio_window_lifecycle_test)
set_tests_properties(s7studio_window_lifecycle PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;XDG_CACHE_HOME=${CMAKE_CURRENT_BINARY_DIR}/lifecycle-cache;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/lifecycle-config" TIMEOUT 60)

s7_add_test_executable(s7studio_observation_source_test tests/observation_source_test.cpp)
target_link_libraries(s7studio_observation_source_test PRIVATE s7studio_observation Qt6::Test)
set_target_properties(s7studio_observation_source_test PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_observation_source_test)
add_test(NAME s7studio_observation_source COMMAND s7studio_observation_source_test)
set_tests_properties(s7studio_observation_source PROPERTIES TIMEOUT 60)

s7_add_test_executable(s7studio_observation_capture_test
    tests/observation_capture_test.cpp)
target_link_libraries(s7studio_observation_capture_test PRIVATE s7studio_local_runner s7studio_diagram s7studio_results Qt6::Test Threads::Threads)
set_target_properties(s7studio_observation_capture_test PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_observation_capture_test)
add_test(NAME s7studio_observation_capture COMMAND s7studio_observation_capture_test)
set_tests_properties(s7studio_observation_capture PROPERTIES TIMEOUT 60)

s7_add_test_executable(s7studio_model_time_test
    tests/model_time_test.cpp src/model_run_controller.cpp)
target_include_directories(s7studio_model_time_test PRIVATE ${PROJECT_SOURCE_DIR}/s7tests)
target_compile_definitions(s7studio_model_time_test PRIVATE S7_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(s7studio_model_time_test PRIVATE s7studio_local_runner s7studio_diagram s7studio_observation Qt6::Test Threads::Threads)
set_target_properties(s7studio_model_time_test PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_model_time_test)
add_test(NAME s7studio_model_time COMMAND s7studio_model_time_test)
set_tests_properties(s7studio_model_time PROPERTIES TIMEOUT 180)

s7_add_test_executable(s7studio_run_provenance_test
    tests/run_provenance_test.cpp)
target_include_directories(s7studio_run_provenance_test PRIVATE ${PROJECT_SOURCE_DIR}/s7tests)
target_compile_definitions(s7studio_run_provenance_test PRIVATE S7_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(s7studio_run_provenance_test PRIVATE s7studio_local_runner s7studio_diagram s7studio_results s7noise Qt6::Test Threads::Threads)
set_target_properties(s7studio_run_provenance_test PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_run_provenance_test)
add_test(NAME s7studio_run_provenance COMMAND s7studio_run_provenance_test)
set_tests_properties(s7studio_run_provenance PROPERTIES TIMEOUT 60)

# Opt-in measurement tool: wall-clock budgets describe a measured machine,
# not a portable performance assertion in the ordinary regression suite.
add_executable(s7studio_operational_acceptance EXCLUDE_FROM_ALL tests/operational_acceptance.cpp)
target_link_libraries(s7studio_operational_acceptance PRIVATE s7studio_app)

# Bounded live acquisition and prototype interaction, including real runner routing.
s7_add_test_executable(s7studio_live_oscilloscope_test tests/live_oscilloscope_test.cpp
    src/model_run_controller.cpp)
target_link_libraries(s7studio_live_oscilloscope_test PRIVATE s7studio_local_runner s7studio_diagram s7studio_viewers Qt6::Test Threads::Threads)
set_target_properties(s7studio_live_oscilloscope_test PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_live_oscilloscope_test)
add_test(NAME s7studio_live_oscilloscope COMMAND s7studio_live_oscilloscope_test)
set_tests_properties(s7studio_live_oscilloscope PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 90)

s7_add_test_executable(s7studio_spectrum_test tests/spectrum_test.cpp)
target_link_libraries(s7studio_spectrum_test PRIVATE s7studio_analysis Qt6::Test)
set_target_properties(s7studio_spectrum_test PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_spectrum_test)
add_test(NAME s7studio_spectrum COMMAND s7studio_spectrum_test)
set_tests_properties(s7studio_spectrum PROPERTIES TIMEOUT 60)

s7_add_test_executable(s7studio_live_spectrum_viewer_test tests/live_spectrum_viewer_test.cpp)
target_link_libraries(s7studio_live_spectrum_viewer_test PRIVATE s7studio_viewers s7studio_analysis Qt6::Test)
set_target_properties(s7studio_live_spectrum_viewer_test PROPERTIES AUTOMOC ON)
add_test(NAME s7studio_live_spectrum_viewer COMMAND s7studio_live_spectrum_viewer_test)
set_tests_properties(s7studio_live_spectrum_viewer PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

s7_add_test_executable(s7studio_pair_analysis_test tests/pair_analysis_test.cpp)
target_link_libraries(s7studio_pair_analysis_test PRIVATE s7studio_analysis Qt6::Test)
set_target_properties(s7studio_pair_analysis_test PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_pair_analysis_test)
add_test(NAME s7studio_pair_analysis COMMAND s7studio_pair_analysis_test)
set_tests_properties(s7studio_pair_analysis PROPERTIES TIMEOUT 60)

s7_add_test_executable(s7studio_window_inspection_test tests/window_inspection_test.cpp)
target_link_libraries(s7studio_window_inspection_test PRIVATE s7studio_analysis Qt6::Test)
set_target_properties(s7studio_window_inspection_test PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_window_inspection_test)
add_test(NAME s7studio_window_inspection COMMAND s7studio_window_inspection_test)
set_tests_properties(s7studio_window_inspection PROPERTIES TIMEOUT 60)

s7_add_test_executable(s7studio_live_trigger_test tests/live_trigger_test.cpp)
target_link_libraries(s7studio_live_trigger_test PRIVATE s7studio_observation Qt6::Test Threads::Threads)
set_target_properties(s7studio_live_trigger_test PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_live_trigger_test)
add_test(NAME s7studio_live_trigger COMMAND s7studio_live_trigger_test)
set_tests_properties(s7studio_live_trigger PROPERTIES TIMEOUT 60)

add_test(NAME s7studio_live_spectrum COMMAND s7studio --live-spectrum-check)
set_tests_properties(s7studio_live_spectrum PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

# Opt-in backend timing; deliberately excluded from build-tests and CTest.
s7_add_test_executable(s7studio_observer_presentations_test tests/observer_presentations_test.cpp)
target_link_libraries(s7studio_observer_presentations_test PRIVATE s7studio_app Qt6::Test)
set_target_properties(s7studio_observer_presentations_test PROPERTIES AUTOMOC ON)
s7_enable_project_warnings(s7studio_observer_presentations_test)
add_test(NAME s7studio_observer_presentations COMMAND s7studio_observer_presentations_test)
set_tests_properties(s7studio_observer_presentations PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software" TIMEOUT 90)

# Opt-in backend timing; deliberately excluded from build-tests and CTest.
add_executable(s7studio_spectrum_benchmark EXCLUDE_FROM_ALL tests/spectrum_benchmark.cpp)
target_link_libraries(s7studio_spectrum_benchmark PRIVATE s7studio_analysis)
s7_enable_project_warnings(s7studio_spectrum_benchmark)

# Opt-in acquisition/trigger performance and bounded-memory workload.
add_executable(s7studio_observer_panel_benchmark EXCLUDE_FROM_ALL tests/observer_panel_benchmark.cpp)
target_link_libraries(s7studio_observer_panel_benchmark PRIVATE s7studio_app)
s7_enable_project_warnings(s7studio_observer_panel_benchmark)

# Opt-in acquisition/trigger performance and bounded-memory workload.
add_executable(s7studio_live_trigger_benchmark EXCLUDE_FROM_ALL tests/live_trigger_benchmark.cpp)
target_link_libraries(s7studio_live_trigger_benchmark PRIVATE s7studio_observation Threads::Threads)
s7_enable_project_warnings(s7studio_live_trigger_benchmark)

# Opt-in probe/viewer load on local runs (performance plan WP0);
# tools/run_observation_benchmark.py drives the measurement matrix.
add_executable(s7studio_observation_load_benchmark EXCLUDE_FROM_ALL tests/observation_load_benchmark.cpp)
target_link_libraries(s7studio_observation_load_benchmark PRIVATE s7studio_local_runner Threads::Threads)
s7_enable_project_warnings(s7studio_observation_load_benchmark)

s7_add_test_executable(s7studio_surface_test tests/surface_test.cpp)
target_link_libraries(s7studio_surface_test PRIVATE s7studio_viewers s7core s7net s7observe Boost::json)
target_compile_definitions(s7studio_surface_test PRIVATE S7_SURFACE_EXAMPLE_DIR="${PROJECT_SOURCE_DIR}/examples")
add_test(NAME s7studio_surface COMMAND s7studio_surface_test)
set_tests_properties(s7studio_surface PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

s7_add_test_executable(s7studio_response_test tests/response_test.cpp)
target_link_libraries(s7studio_response_test PRIVATE s7studio_viewers s7core s7net s7observe Boost::json)
target_compile_definitions(s7studio_response_test PRIVATE S7_RESPONSE_DIR="${PROJECT_SOURCE_DIR}/examples/frequency_response")
add_test(NAME s7studio_response COMMAND s7studio_response_test)
set_tests_properties(s7studio_response PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

s7_add_test_executable(s7studio_time_frequency_test tests/time_frequency_test.cpp)
target_link_libraries(s7studio_time_frequency_test PRIVATE s7studio_viewers)
add_test(NAME s7studio_time_frequency COMMAND s7studio_time_frequency_test)
set_tests_properties(s7studio_time_frequency PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

s7_add_test_executable(s7studio_waterfall_history_test tests/waterfall_history_test.cpp)
target_link_libraries(s7studio_waterfall_history_test PRIVATE s7studio_viewers)
s7_enable_project_warnings(s7studio_waterfall_history_test)
add_test(NAME s7studio_waterfall_history COMMAND s7studio_waterfall_history_test)

s7_add_test_executable(s7studio_display_worker_test tests/display_worker_test.cpp)
target_link_libraries(s7studio_display_worker_test PRIVATE s7studio_analysis Qt6::Test)
set_target_properties(s7studio_display_worker_test PROPERTIES AUTOMOC ON)
add_test(NAME s7studio_display_worker COMMAND s7studio_display_worker_test)
set_tests_properties(s7studio_display_worker PROPERTIES TIMEOUT 30)

# Keep this block last: it applies to every test defined above it.
# Under Wine (the Windows cross build), Qt Quick, Qt Graphs and Qt Quick 3D
# render through Direct3D 11 in wined3d whatever QT_QUICK_BACKEND says: on a
# desktop that opens real windows that can hang the test, and under Xvfb it
# crashes. The tests check behavior, not pixels, so they get Qt's null RHI and
# no display (wine-run.sh unsets it), and a run never touches the user's
# desktop. Rendering is checked
# on Windows itself (docs/WINDOWS_BUILD.md).
if (WIN32 AND CMAKE_CROSSCOMPILING)
	get_property(s7studio_tests DIRECTORY PROPERTY TESTS)
	foreach(s7studio_test IN LISTS s7studio_tests)
		get_test_property(${s7studio_test} ENVIRONMENT s7studio_test_environment)
		if (NOT s7studio_test_environment)
			set(s7studio_test_environment "")
		endif()
		list(APPEND s7studio_test_environment "QSG_RHI_BACKEND=null" "S7_WINE_HEADLESS=1")
		set_tests_properties(${s7studio_test} PROPERTIES ENVIRONMENT "${s7studio_test_environment}")
		# Every Wine process goes through one wineserver, so a GUI test slows
		# several times over while CPU-heavy tests run beside it (window
		# lifecycle: 4.6 s alone, over 60 s next to the pendulum runs).
		get_test_property(${s7studio_test} TIMEOUT s7studio_test_timeout)
		if (s7studio_test_timeout)
			math(EXPR s7studio_test_timeout "${s7studio_test_timeout} * 3")
			set_tests_properties(${s7studio_test} PROPERTIES TIMEOUT ${s7studio_test_timeout})
		endif()
	endforeach()
endif()
