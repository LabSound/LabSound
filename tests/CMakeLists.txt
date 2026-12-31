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

add_test(NAME audio_texture_cli_parity_test
    COMMAND "${CMAKE_COMMAND}"
        "-DCLI=$<TARGET_FILE:audiotexture>"
        "-DUTIL=$<TARGET_FILE:audio_texture_test>"
        "-DINPUT=${LABSOUND_ROOT}/assets/samples/sin440-22050.wav"
        "-DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/audio_texture_cli_parity"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/audio_texture_cli_parity.cmake")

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
