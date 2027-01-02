include("${CMAKE_CURRENT_SOURCE_DIR}/LabSoundTest.cmake")

find_package(Threads REQUIRED)

add_library(labsound_test_support STATIC
    support/NodeTestFixture.cpp
    support/AudioQuality.cpp
    support/ReferenceOracle.cpp
    support/GoldenCorpus.cpp
    audio_diff.cpp)
target_include_directories(labsound_test_support PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${LABSOUND_ROOT}/include"
    "${LABSOUND_ROOT}/third_party")
target_link_libraries(labsound_test_support PUBLIC
    LabSound
    libnyquist::libnyquist
    Threads::Threads)
target_compile_features(labsound_test_support PUBLIC cxx_std_17)

labsound_add_test(
    NAME node_test_fixture_test
    SOURCES node_test_fixture_test.cpp
    LABELS smoke harness)

labsound_add_test(
    NAME audio_quality_test
    SOURCES audio_quality_test.cpp
    LABELS unit audio quality)

# Minimal NodeTestFixture example; see tests/README.md for the per-node pattern.
labsound_add_test(
    NAME example_node_smoke_test
    SOURCES example_node_smoke_test.cpp
    LABELS smoke example)

labsound_add_test(
    NAME oscillator_node_smoke_test
    SOURCES oscillator_node_smoke_test.cpp
    LABELS smoke node oscillator)

labsound_add_test(
    NAME lifecycle_smoke_test
    SOURCES lifecycle_smoke_test.cpp
    LABELS smoke lifecycle
    DEFINES "LABSOUND_TEST_HRTF_DIR=\"${LABSOUND_ROOT}/assets/hrtf\"")

labsound_add_test(
    NAME concurrency_smoke_test
    SOURCES concurrency_smoke_test.cpp
    LABELS smoke concurrency)

labsound_add_test(
    NAME sampledaudio_node_smoke_test
    SOURCES sampledaudio_node_smoke_test.cpp
    LABELS smoke node sampledaudio
    DEFINES "LABSOUND_TEST_SAMPLE_DIR=\"${LABSOUND_ROOT}/assets/samples\"")

labsound_add_test(
    NAME panner_node_smoke_test
    SOURCES panner_node_smoke_test.cpp
    LABELS smoke node panner)

labsound_add_test(
    NAME pwm_node_smoke_test
    SOURCES pwm_node_smoke_test.cpp
    LABELS smoke node pwm)

labsound_add_test(
    NAME graph_wiring_smoke_test
    SOURCES graph_wiring_smoke_test.cpp
    LABELS smoke graph_wiring)

labsound_add_test(
    NAME noise_node_smoke_test
    SOURCES noise_node_smoke_test.cpp
    LABELS smoke node noise)

labsound_add_test(
    NAME polyblep_node_smoke_test
    SOURCES polyblep_node_smoke_test.cpp
    LABELS smoke node polyblep)

labsound_add_test(
    NAME supersaw_node_smoke_test
    SOURCES supersaw_node_smoke_test.cpp
    LABELS smoke node supersaw)

labsound_add_test(
    NAME sfxr_node_smoke_test
    SOURCES sfxr_node_smoke_test.cpp
    LABELS smoke node sfxr)

labsound_add_test(
    NAME audiobus_mono_mix_regression_test
    SOURCES audiobus_mono_mix_regression_test.cpp
    LABELS rigor regression audiobus)

labsound_add_test(
    NAME recorder_node_regression_test
    SOURCES recorder_node_regression_test.cpp
    LABELS rigor regression recorder)

labsound_add_test(
    NAME nodeoutput_scratch_regression_test
    SOURCES nodeoutput_scratch_regression_test.cpp
    LABELS rigor regression nodeoutput)

labsound_add_test(
    NAME parameter_sweep_rigor_test
    SOURCES parameter_sweep_rigor_test.cpp
    LABELS rigor parameter sweep nodes)

labsound_add_test(
    NAME spec_cross_impl_oracle_test
    SOURCES spec_cross_impl_oracle_test.cpp
    LABELS oracle rigor spec crossimpl
    DEFINES "LABSOUND_REFERENCE_DATA_DIR=\"${LABSOUND_ROOT}/tests/reference_data\"")

execute_process(
    COMMAND git -C "${LABSOUND_ROOT}" rev-parse HEAD
    OUTPUT_VARIABLE LABSOUND_GOLDEN_PINNED_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if(NOT LABSOUND_GOLDEN_PINNED_COMMIT)
    set(LABSOUND_GOLDEN_PINNED_COMMIT "0000000000000000000000000000000000000000")
endif()

labsound_add_test(
    NAME golden_corpus_gate_test
    SOURCES golden_corpus_gate_test.cpp
    LABELS rigor golden corpus gate
    DEFINES
        "LABSOUND_GOLDEN_DIR=\"${LABSOUND_ROOT}/tests/golden/v1\""
        "LABSOUND_GOLDEN_PINNED_COMMIT=\"${LABSOUND_GOLDEN_PINNED_COMMIT}\"")

labsound_add_test(
    NAME soak_lifecycle_test
    SOURCES soak_lifecycle_test.cpp
    LABELS rigor soak lifecycle
    DEFINES
        "LABSOUND_TEST_HRTF_DIR=\"${LABSOUND_ROOT}/assets/hrtf\""
        "LABSOUND_TEST_SAMPLE_DIR=\"${LABSOUND_ROOT}/assets/samples\"")

labsound_add_test(
    NAME audio_io_codecs_test
    SOURCES audio_io_codecs_test.cpp
    LABELS rigor audio io codecs media
    DEFINES
        "LABSOUND_TEST_CODEC_DIR=\"${LABSOUND_ROOT}/tests/assets\"")

labsound_add_test(
    NAME sampledaudio_scheduling_regression_test
    SOURCES sampledaudio_scheduling_regression_test.cpp
    LABELS rigor regression node sampledaudio)

labsound_add_test(
    NAME waveshaper_node_regression_test
    SOURCES waveshaper_node_regression_test.cpp
    LABELS rigor regression node waveshaper quality dsp)

labsound_add_test(
    NAME diode_node_regression_test
    SOURCES diode_node_regression_test.cpp
    LABELS rigor regression node diode)

labsound_add_test(
    NAME clip_powermonitor_regression_test
    SOURCES clip_powermonitor_regression_test.cpp
    LABELS rigor regression node clip powermonitor)

labsound_add_test(
    NAME gain_range_regression_test
    SOURCES gain_range_regression_test.cpp
    LABELS rigor regression node gain)

labsound_add_test(
    NAME dynamicscompressor_fanin_regression_test
    SOURCES dynamicscompressor_fanin_regression_test.cpp
    LABELS rigor regression node dynamicscompressor)

labsound_add_test(
    NAME resources_performance_test
    SOURCES resources_performance_test.cpp
    LABELS rigor resources performance budget
    DEFINES
        "LABSOUND_TEST_HRTF_DIR=\"${LABSOUND_ROOT}/assets/hrtf\""
        "LABSOUND_TEST_CODEC_DIR=\"${LABSOUND_ROOT}/tests/assets\"")

labsound_add_test(
    NAME realtime_callback_audit_test
    SOURCES realtime_callback_audit_test.cpp
    LABELS rigor realtime callback threading audit)
target_link_libraries(realtime_callback_audit_test PRIVATE LabSoundMock)

labsound_add_test(
    NAME hrtf_objective_quality_test
    SOURCES hrtf_objective_quality_test.cpp
    LABELS rigor hrtf quality spatial objective
    DEFINES
        "LABSOUND_TEST_HRTF_DIR=\"${LABSOUND_ROOT}/assets/hrtf\"")
target_include_directories(hrtf_objective_quality_test PRIVATE "${LABSOUND_ROOT}/src")

labsound_add_test(
    NAME hrtf_loader_regression_test
    SOURCES hrtf_loader_regression_test.cpp
    LABELS rigor regression hrtf
    DEFINES "LABSOUND_TEST_HRTF_DIR=\"${LABSOUND_ROOT}/assets/hrtf\"")
target_include_directories(hrtf_loader_regression_test PRIVATE "${LABSOUND_ROOT}/src")

labsound_add_test(
    NAME sfxr_node_oracle_test
    SOURCES sfxr_node_oracle_test.cpp
    LABELS oracle node sfxr baseline)

labsound_add_test(
    NAME adsr_node_smoke_test
    SOURCES adsr_node_smoke_test.cpp
    LABELS smoke node adsr)

labsound_add_test(
    NAME gain_node_smoke_test
    SOURCES gain_node_smoke_test.cpp
    LABELS smoke node gain)

labsound_add_test(
    NAME biquadfilter_node_smoke_test
    SOURCES biquadfilter_node_smoke_test.cpp
    LABELS smoke node biquadfilter)

labsound_add_test(
    NAME convolver_node_smoke_test
    SOURCES convolver_node_smoke_test.cpp
    LABELS smoke node convolver)

labsound_add_test(
    NAME delay_node_smoke_test
    SOURCES delay_node_smoke_test.cpp
    LABELS smoke node delay)

labsound_add_test(
    NAME dynamicscompressor_node_smoke_test
    SOURCES dynamicscompressor_node_smoke_test.cpp
    LABELS smoke node dynamicscompressor)

labsound_add_test(
    NAME peakcomp_node_smoke_test
    SOURCES peakcomp_node_smoke_test.cpp
    LABELS smoke node peakcomp)

labsound_add_test(
    NAME stereopanner_node_smoke_test
    SOURCES stereopanner_node_smoke_test.cpp
    LABELS smoke node stereopanner)

labsound_add_test(
    NAME audiodestination_node_smoke_test
    SOURCES audiodestination_node_smoke_test.cpp
    LABELS smoke node audiodestination)

labsound_add_test(
    NAME node_wiring_smoke_test
    SOURCES node_wiring_smoke_test.cpp
    LABELS smoke node wiring)

labsound_add_test(
    NAME pwm_node_oracle_test
    SOURCES pwm_node_oracle_test.cpp
    LABELS oracle node pwm)

labsound_add_test(
    NAME gain_node_oracle_test
    SOURCES gain_node_oracle_test.cpp
    LABELS oracle node gain)

labsound_add_test(
    NAME delay_node_oracle_test
    SOURCES delay_node_oracle_test.cpp
    LABELS oracle node delay)

labsound_add_test(
    NAME stereopanner_node_oracle_test
    SOURCES stereopanner_node_oracle_test.cpp
    LABELS oracle node stereopanner)

labsound_add_test(
    NAME audiodestination_node_oracle_test
    SOURCES audiodestination_node_oracle_test.cpp
    LABELS oracle node audiodestination)

labsound_add_test(
    NAME oscillator_node_oracle_test
    SOURCES oscillator_node_oracle_test.cpp
    LABELS oracle node oscillator)

labsound_add_test(
    NAME biquadfilter_node_oracle_test
    SOURCES biquadfilter_node_oracle_test.cpp
    LABELS oracle node biquadfilter)

labsound_add_test(
    NAME noise_node_oracle_test
    SOURCES noise_node_oracle_test.cpp
    LABELS oracle node noise)

labsound_add_test(
    NAME panner_node_oracle_test
    SOURCES panner_node_oracle_test.cpp
    LABELS oracle node panner)

labsound_add_test(
    NAME sampledaudio_node_oracle_test
    SOURCES sampledaudio_node_oracle_test.cpp
    LABELS oracle node sampledaudio)

labsound_add_test(
    NAME adsr_node_oracle_test
    SOURCES adsr_node_oracle_test.cpp
    LABELS oracle node adsr)

labsound_add_test(
    NAME polyblep_node_oracle_test
    SOURCES polyblep_node_oracle_test.cpp
    LABELS oracle node polyblep)

labsound_add_test(
    NAME convolver_node_oracle_test
    SOURCES convolver_node_oracle_test.cpp
    LABELS oracle node convolver)

labsound_add_test(
    NAME supersaw_node_oracle_test
    SOURCES supersaw_node_oracle_test.cpp
    LABELS oracle node supersaw)

labsound_add_test(
    NAME peakcomp_node_oracle_test
    SOURCES peakcomp_node_oracle_test.cpp
    LABELS oracle node peakcomp baseline)

labsound_add_test(
    NAME dynamicscompressor_node_oracle_test
    SOURCES dynamicscompressor_node_oracle_test.cpp
    LABELS oracle node dynamicscompressor baseline)

labsound_add_test(
    NAME diagnostics_errors_smoke_test
    SOURCES diagnostics_errors_smoke_test.cpp
    LABELS smoke diagnostics errors
    DEFINES
        "LABSOUND_TEST_SAMPLE_DIR=\"${LABSOUND_ROOT}/assets/samples\""
        "LABSOUND_TEST_HRTF_DIR=\"${LABSOUND_ROOT}/assets/hrtf\"")

labsound_add_test(
    NAME oscillator_periodic_wave_test
    SOURCES oscillator_periodic_wave_test.cpp
    LABELS smoke node oscillator periodic_wave)

labsound_add_test(
    NAME logging_smoke_test
    SOURCES logging_smoke_test.cpp
    LABELS smoke logging)

labsound_add_test(
    NAME logging_policy_test
    SOURCES logging_policy_test.cpp
    LABELS rigor logging policy
    DEFINES "LABSOUND_SOURCE_DIR=\"${LABSOUND_ROOT}\"")

add_executable(audio_diff_test
    audio_diff_test.cpp
    audio_diff.cpp)
target_include_directories(audio_diff_test PRIVATE
    "${LABSOUND_ROOT}/include"
    "${LABSOUND_ROOT}/third_party")
target_link_libraries(audio_diff_test PRIVATE
    LabSound
    libnyquist::libnyquist)
if(APPLE)
    target_link_libraries(audio_diff_test PRIVATE "-framework Accelerate")
endif()
target_compile_features(audio_diff_test PRIVATE cxx_std_17)
set_target_properties(audio_diff_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY bin)
add_test(NAME audio_diff_test COMMAND audio_diff_test)
set_tests_properties(audio_diff_test PROPERTIES LABELS "labsound;unit;audio")

add_executable(audio_texture_test audio_texture_test.cpp)
target_include_directories(audio_texture_test PRIVATE
    "${LABSOUND_ROOT}/include"
    "${LABSOUND_ROOT}/third_party")
target_link_libraries(audio_texture_test PRIVATE
    LabSound
    libnyquist::libnyquist)
target_compile_definitions(audio_texture_test PRIVATE
    LABSOUND_TEST_SAMPLE_DIR="${LABSOUND_ROOT}/assets/samples")
if(APPLE)
    target_link_libraries(audio_texture_test PRIVATE
        "-framework Accelerate" "-framework AudioToolbox" "-framework CoreAudio" "-framework AudioUnit")
endif()
target_compile_features(audio_texture_test PRIVATE cxx_std_17)
set_target_properties(audio_texture_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_test(NAME audio_texture_test COMMAND audio_texture_test)
set_tests_properties(audio_texture_test PROPERTIES LABELS "labsound;unit;texture")

if(TARGET audiotexture)
    add_test(NAME audio_texture_cli_parity_test
        COMMAND "${CMAKE_COMMAND}"
            "-DCLI=$<TARGET_FILE:audiotexture>"
            "-DUTIL=$<TARGET_FILE:audio_texture_test>"
            "-DINPUT=${LABSOUND_ROOT}/assets/samples/sin440-22050.wav"
            "-DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/audio_texture_cli_parity"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/audio_texture_cli_parity.cmake")
    set_tests_properties(audio_texture_cli_parity_test PROPERTIES
        LABELS "labsound;unit;texture;parity")
endif()

add_executable(pwm_node_test pwm_node_test.cpp)
target_include_directories(pwm_node_test PRIVATE
    "${LABSOUND_ROOT}/include"
    "${LABSOUND_ROOT}/third_party")
target_link_libraries(pwm_node_test PRIVATE LabSound)
if(APPLE)
    target_link_libraries(pwm_node_test PRIVATE
        "-framework Accelerate" "-framework AudioToolbox"
        "-framework CoreAudio" "-framework AudioUnit")
endif()
target_compile_features(pwm_node_test PRIVATE cxx_std_17)
set_target_properties(pwm_node_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_test(NAME pwm_node_test COMMAND pwm_node_test)
set_tests_properties(pwm_node_test PROPERTIES LABELS "labsound;smoke;node;pwm")
