# libnyquist — find or fetch the libnyquist library.
#
# To use a local checkout, configure with:
#   -DLIBNYQUIST_SOURCE_DIR=/path/to/libnyquist
# After the first successful fetch, FETCHCONTENT_UPDATES_DISCONNECTED_LIBNYQUIST
# skips the upstream-currency check on subsequent configures so re-configuring
# offline does not trip a network round-trip.

include(FetchContent)
set(FETCHCONTENT_UPDATES_DISCONNECTED_LIBNYQUIST ON)

# Pinned upstream commit: upgrade deliberately via tests/tools/verify_pinned_gate.py
# and the upgrade criteria in docs/CI_AND_RELEASE_CHECKS.md.
set(LABSOUND_LIBNYQUIST_GIT_TAG "e687b0ed3e68e2cfd82fb9d4caa652dbdce2b762"
    CACHE STRING "Pinned libnyquist git commit")

function(labsound_find_libnyquist)
    find_package(libnyquist QUIET)
    if(NOT TARGET libnyquist)
        set(LIBNYQUIST_BUILD_EXAMPLE OFF)
        if(LIBNYQUIST_SOURCE_DIR AND EXISTS "${LIBNYQUIST_SOURCE_DIR}/CMakeLists.txt")
            message(STATUS "libnyquist: using local source ${LIBNYQUIST_SOURCE_DIR}")
            add_subdirectory(${LIBNYQUIST_SOURCE_DIR}
                             ${CMAKE_BINARY_DIR}/_deps/libnyquist-build)
            set(libnyquist_SOURCE_DIR "${LIBNYQUIST_SOURCE_DIR}" PARENT_SCOPE)
        else()
            FetchContent_Declare(libnyquist
                    GIT_REPOSITORY https://github.com/LabSound/libnyquist.git
                    GIT_TAG        ${LABSOUND_LIBNYQUIST_GIT_TAG})
            FetchContent_MakeAvailable(libnyquist)
            execute_process(
                COMMAND "${CMAKE_COMMAND}" "-DROOT=${libnyquist_SOURCE_DIR}"
                        -P "${LABSOUND_ROOT}/cmake/patch_libnyquist.cmake"
                RESULT_VARIABLE _labsound_patch_result)
            if(NOT _labsound_patch_result EQUAL 0)
                message(FATAL_ERROR "Failed to patch fetched libnyquist sources")
            endif()
            if(TARGET libnyquist AND LABSOUND_ENABLE_UBSAN)
                # Scoped third-party UBSan waiver: bundled libFLAC bitreader.c
                # sign-extends via signed left shift (shift-base UB) while
                # decoding valid FLAC streams. Keep ASan/LSan/TSan enabled for
                # libnyquist; LabSound/tests remain fully UBSan-instrumented.
                target_compile_options(libnyquist PRIVATE -fno-sanitize=undefined)
            endif()
            set(libnyquist_SOURCE_DIR "${libnyquist_SOURCE_DIR}" PARENT_SCOPE)
        endif()
    endif()
endfunction()
