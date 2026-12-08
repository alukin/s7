# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later

add_library(s7io STATIC
    src/io.cpp
    src/wav_elements.cpp
)

target_include_directories(s7io PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(s7io PUBLIC s7core)
s7_embed_metadata(s7io resources/element_metadata.json io_metadata)

s7_add_test_executable(s7io_smoke
    tests/io_smoke.cpp
)

target_link_libraries(s7io_smoke PRIVATE s7io)

add_test(NAME s7io_smoke COMMAND s7io_smoke)


s7_add_test_executable(s7io_replay_smoke tests/replay_smoke.cpp)
target_link_libraries(s7io_replay_smoke PRIVATE s7io)
add_test(NAME s7io_replay_smoke COMMAND s7io_replay_smoke)

if(Python3_Interpreter_FOUND)
    add_test(NAME s7io_wav_identity
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/wav_identity.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_wav_tone_eq
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/wav_tone_eq.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_wav_echo
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/wav_echo.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_audio_modulated_delay
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-audio/AU08/check_effects.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_audio_tremolo_vibrato
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-audio/AU09/check_effects.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_audio_overdrive
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-audio/AU06/check_overdrive.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_audio_pitch_time
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-audio/AU10/check_transform.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_audio_pedalboard
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-audio/AU12/check_pedalboard.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_audio_reverb
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-audio/AU05/check_reverb.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_wav_noise_gate
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/wav_noise_gate.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_wav_compressor
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/wav_compressor.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_wav_limiter
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/wav_limiter.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_iq_rotation
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/sdr_iq_rotation.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_ofdm
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR20/check_ofdm.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_pilots
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR21/check_pilots.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_audio_fft_convolution
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-audio/AU11/check_convolution.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    set_tests_properties(s7io_audio_fft_convolution s7io_sdr_ofdm s7io_sdr_pilots PROPERTIES FIXTURES_REQUIRED s7spectral_plugin SKIP_RETURN_CODE 77
        ENVIRONMENT "S7_EDUCATION_SPECTRAL_PLUGIN=${PROJECT_BINARY_DIR}/s7runtime/plugin_sdk_test/build/libs7spectral${CMAKE_SHARED_MODULE_SUFFIX}")
    add_test(NAME s7io_sdr_clocks
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR24/check_clocks.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_link_bench
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR22/check_bench.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_channel_estimation
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR19/check_channel.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_frame_acquisition
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR18/check_frames.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_symbol_timing
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR17/check_timing.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_carrier_recovery
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR16/check_carrier.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_error_rates
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR15/check_rates.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_rrc
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR14/check_rrc.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_qam
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR13/check_qam.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_pam
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR12/check_pam.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_fsk
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR11/check_fsk.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_ook
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR10/check_ook.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_gain_control
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR07/check_agc.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_decimation
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR06/check_decimation.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_heterodyne
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR05/check_heterodyne.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_receiver
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/education/mit-sdr/SDR04/check_receiver.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
    add_test(NAME s7io_sdr_sampling
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/sdr_sampling.py"
                ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:s7runtime>)
endif()
