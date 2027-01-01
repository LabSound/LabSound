# LabSoundTest.cmake
#
# Registration helper for fixture-based LabSound CTest executables.
#
# Example:
#   labsound_add_test(
#       NAME oscillator_node_smoke_test
#       SOURCES oscillator_node_smoke_test.cpp
#       LABELS smoke node oscillator)
#
# Every target created here links labsound_test_support (NodeTestFixture plus
# the audio diff helpers), uses C++17, writes its binary to <build>/bin, and is
# registered with CTest under the "labsound" label plus the caller's labels.
# Optional DEFINES entries are passed as private compile definitions.
function(labsound_add_test)
    cmake_parse_arguments(LST "" "NAME;TIMEOUT"
        "SOURCES;LABELS;DEFINES" ${ARGN})

    if(NOT LST_NAME)
        message(FATAL_ERROR "labsound_add_test: NAME is required")
    endif()
    if(NOT LST_SOURCES)
        message(FATAL_ERROR "labsound_add_test(${LST_NAME}): SOURCES is required")
    endif()
    if(TARGET ${LST_NAME})
        message(FATAL_ERROR "labsound_add_test: target '${LST_NAME}' already exists")
    endif()

    add_executable(${LST_NAME} ${LST_SOURCES})
    target_link_libraries(${LST_NAME} PRIVATE labsound_test_support)
    target_compile_features(${LST_NAME} PRIVATE cxx_std_17)
    if(LST_DEFINES)
        target_compile_definitions(${LST_NAME} PRIVATE ${LST_DEFINES})
    endif()
    if(APPLE)
        target_link_libraries(${LST_NAME} PRIVATE
            "-framework Accelerate" "-framework AudioToolbox"
            "-framework CoreAudio" "-framework AudioUnit")
    endif()
    set_target_properties(${LST_NAME} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

    add_test(NAME ${LST_NAME} COMMAND ${LST_NAME})
    set(_lst_labels "labsound")
    if(LST_LABELS)
        list(APPEND _lst_labels ${LST_LABELS})
    endif()
    set_tests_properties(${LST_NAME} PROPERTIES LABELS "${_lst_labels}")
    if(LST_TIMEOUT)
        set_tests_properties(${LST_NAME} PROPERTIES TIMEOUT ${LST_TIMEOUT})
    endif()
endfunction()
