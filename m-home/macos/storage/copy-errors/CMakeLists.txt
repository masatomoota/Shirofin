# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.30)
project(DolphinCopyErrorTests LANGUAGES C CXX)

# Only this separate build uses the simulated errors. No hook is compiled
# into the worker staged by build_and_run.sh.
add_subdirectory(../../file file)
set(original "${CMAKE_CURRENT_BINARY_DIR}/file/src/kioworkers/file/file_unix_copy.cpp")
set(test_source "${CMAKE_CURRENT_BINARY_DIR}/copy_with_errors.cpp")
file(READ "${original}" code)
foreach(call IN ITEMS fsync close)
    if(NOT code MATCHES "::${call}\\(destFd\\)")
        message(FATAL_ERROR "No ${call} on the copy destination in the pinned file worker")
    endif()
    string(REPLACE "::${call}(destFd)" "test_${call}(destFd)" code "${code}")
endforeach()
file(CONFIGURE OUTPUT "${test_source}" CONTENT "#include \"copy_errors.h\"\n@code@" @ONLY)
set_source_files_properties("${original}" TARGET_DIRECTORY kio_file PROPERTIES HEADER_FILE_ONLY TRUE)
target_sources(kio_file PRIVATE "${test_source}")
target_include_directories(kio_file PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
