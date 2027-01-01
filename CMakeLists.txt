
cmake_minimum_required(VERSION 3.15)

# Allow overriding of MSVC runtime library linkage via the standard CMake variable
# e.g. -DCMAKE_MSVC_RUNTIME_LIBRARY="MultiThreaded"
cmake_policy(SET CMP0091 NEW)

include_guard()

project(LabSound)

include(CTest)

option(LABSOUND_ENABLE_TSAN "Instrument LabSound and tests with ThreadSanitizer" OFF)
if(LABSOUND_ENABLE_TSAN)
    if(MSVC)
        message(FATAL_ERROR "LABSOUND_ENABLE_TSAN is not wired for MSVC in this build")
    endif()
    message(STATUS "LabSound: enabling ThreadSanitizer instrumentation")
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=thread)
endif()

set(_LABSOUND_IS_TOP_LEVEL OFF)
if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(_LABSOUND_IS_TOP_LEVEL ON)
endif()
option(LABSOUND_BUILD_TESTS "Build LabSound tests (CTest)" ${_LABSOUND_IS_TOP_LEVEL})
option(LABSOUND_BUILD_TOOLS "Build LabSound command-line tools" ${_LABSOUND_IS_TOP_LEVEL})

set(LABSOUND_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(CMAKE_INSTALL_MESSAGE LAZY)

# default backend set up

if (WIN32)
elseif (APPLE)
elseif (ANDROID)
else()
    if (NOT LABSOUND_JACK AND NOT LABSOUND_PULSE AND NOT LABSOUND_ASOUND)
        message(STATUS "No Linux backend specified, defaulting to Pulse.")
        set(LABSOUND_PULSE ON)
    endif()
endif()

if (LABSOUND_ASOUND)
    set(LIBNYQUIST_ASOUND ON)
elseif (LABSOUND_JACK)
    set(LIBNYQUIST_JACK ON)
elseif (LABSOUND_PULSE)
    set(LIBNYQUIST_PULSE ON)
endif()

set(CMAKE_CXX_STANDARD 14)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/libnyquist.cmake)
labsound_find_libnyquist()
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/miniaudio.cmake)
labsound_find_miniaudio()

include(cmake/LabSound.cmake)

if (NOT ANDROID AND NOT IOS)
    include(cmake/examples.cmake)
    if (LABSOUND_BUILD_TOOLS)
        add_subdirectory(tools)
    endif()
endif()

if (LABSOUND_BUILD_TESTS AND BUILD_TESTING)
    add_subdirectory(tests)
endif()

set_property(GLOBAL PROPERTY USE_FOLDERS ON)

add_definitions(${_LAB_CXX_DEFINITIONS})
set(CMAKE_CXX_FLAGS "${_LAB_CXX_FLAGS} ${CMAKE_CXX_FLAGS}")
