# Idempotent patch for the fetched libnyquist WavDecoder chunk scanner.
#
# nqr::ScanForChunk() iterates i < fileData.size()/2 while reading
# d[i+1..i+3], over-reading up to 6 bytes past the vector end (detected by
# AddressSanitizer for any WAV, valid or malformed). Require a full 4xuint16
# chunk header before reading.
if(NOT DEFINED ROOT)
    message(FATAL_ERROR "patch_libnyquist.cmake requires -DROOT=<libnyquist source dir>")
endif()
set(_common "${ROOT}/include/libnyquist/Common.h")
if(NOT EXISTS "${_common}")
    message(FATAL_ERROR "libnyquist Common.h not found at ${_common}")
endif()
file(READ "${_common}" _contents)
string(FIND "${_contents}" "i + 3 < count" _already)
if(_already EQUAL -1)
    string(REPLACE
        "for (size_t i = 0; i < fileData.size() / sizeof(uint16_t); i++)"
        "const size_t count = fileData.size() / sizeof(uint16_t);\n    for (size_t i = 0; i + 3 < count; i++)"
        _patched "${_contents}")
    if(_patched STREQUAL _contents)
        message(FATAL_ERROR "patch_libnyquist.cmake: expected ScanForChunk loop not found in ${_common}")
    endif()
    file(WRITE "${_common}" "${_patched}")
    message(STATUS "libnyquist: applied ScanForChunk bounds patch")
else()
    message(STATUS "libnyquist: ScanForChunk bounds patch already applied")
endif()
