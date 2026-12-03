# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later
add_library(s7radio STATIC src/radio.cpp src/mode_s.cpp)
set_target_properties(s7radio PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(s7radio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(s7radio PUBLIC s7core)
# The demodulator and stereo decoder run at the IF sample rate in live graphs.
target_compile_options(s7radio PRIVATE "${S7_REALTIME_COMPILE_OPTIONS}")
s7_enable_project_warnings(s7radio)

add_library(s7radio_plugin MODULE src/plugin.cpp)
target_link_libraries(s7radio_plugin PRIVATE s7radio)
set_target_properties(s7radio_plugin PROPERTIES OUTPUT_NAME s7radio-elements INSTALL_RPATH "$ORIGIN/../..")
install(TARGETS s7radio_plugin LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/s7/plugins COMPONENT s7hardware)

s7_add_test_executable(s7radio_modulation_smoke tests/modulation_smoke.cpp)
target_link_libraries(s7radio_modulation_smoke PRIVATE s7radio)
s7_enable_project_warnings(s7radio_modulation_smoke)
add_test(NAME s7radio_modulation_smoke COMMAND s7radio_modulation_smoke)

# SDR channel selection offline: FrequencyShifter + declared Resampler + FM demodulator.
s7_add_test_executable(s7radio_channel_select_smoke tests/channel_select_smoke.cpp)
target_link_libraries(s7radio_channel_select_smoke PRIVATE s7radio)
s7_enable_project_warnings(s7radio_channel_select_smoke)
add_test(NAME s7radio_channel_select_smoke COMMAND s7radio_channel_select_smoke)

# The offline channel-selection example matches its generator.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME s7radio_sdr_adsb
        COMMAND ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR23/check_frames.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime> --plugin-dir $<TARGET_FILE_DIR:s7radio_plugin>)
    add_test(NAME s7radio_sdr_fm_deviation
        COMMAND ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR09/check_fm.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime> --plugin-dir $<TARGET_FILE_DIR:s7radio_plugin>)
    add_test(NAME s7radio_sdr_am_detectors
        COMMAND ${Python3_EXECUTABLE} -B "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR08/check_am.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime> --plugin-dir $<TARGET_FILE_DIR:s7radio_plugin>)
    add_test(NAME s7radio_fm_channel_example_current
        COMMAND ${Python3_EXECUTABLE} -B ${PROJECT_SOURCE_DIR}/tools/generate_fm_channel_example.py --check)
endif()
