# Verifies the audiotexture CLI and the AudioTexture utility produce identical
# PNG data for the same input/config.
if(NOT DEFINED CLI OR NOT DEFINED UTIL OR NOT DEFINED INPUT OR NOT DEFINED OUT_DIR)
    message(FATAL_ERROR "CLI, UTIL, INPUT and OUT_DIR are required")
endif()
file(MAKE_DIRECTORY "${OUT_DIR}")
set(cli_png "${OUT_DIR}/cli.png")
set(util_png "${OUT_DIR}/util.png")
execute_process(COMMAND "${CLI}" "${INPUT}" "${cli_png}" 96 24 0 2.0 1.5
                RESULT_VARIABLE cli_rc)
if(NOT cli_rc EQUAL 0)
    message(FATAL_ERROR "audiotexture CLI failed (${cli_rc})")
endif()
execute_process(COMMAND "${UTIL}" --write-png "${util_png}"
                RESULT_VARIABLE util_rc)
if(NOT util_rc EQUAL 0)
    message(FATAL_ERROR "AudioTexture utility failed (${util_rc})")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${cli_png}" "${util_png}"
                RESULT_VARIABLE cmp_rc)
if(NOT cmp_rc EQUAL 0)
    message(FATAL_ERROR "CLI and utility PNG output differ")
endif()
message(STATUS "audiotexture CLI/utility parity OK")
