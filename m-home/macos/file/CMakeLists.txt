# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.30)
project(DolphinMacKioFileWorker LANGUAGES C CXX)

if(NOT KIO_SOURCE_DIR)
    message(FATAL_ERROR "Pass -DKIO_SOURCE_DIR=<pinned KIO source checkout>")
endif()

find_package(Git REQUIRED)
execute_process(
    COMMAND "${GIT_EXECUTABLE}" -C "${KIO_SOURCE_DIR}" rev-parse HEAD
    OUTPUT_VARIABLE KIO_SOURCE_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE KIO_GIT_RESULT
)
if(NOT KIO_GIT_RESULT EQUAL 0 OR NOT KIO_SOURCE_COMMIT STREQUAL "4a93c0a703bd132da1628b73c22f4a5a08ae988f")
    message(FATAL_ERROR "KIO_SOURCE_DIR must be the pinned KIO 6.32.0 checkout")
endif()

set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_DESIGNERPLUGIN OFF CACHE BOOL "" FORCE)
add_subdirectory("${KIO_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/kio-build")

find_library(KF6KIOCORE_INSTALLED_LIBRARY
    NAMES KF6KIOCore
    HINTS ${CMAKE_PREFIX_PATH}
    PATH_SUFFIXES lib
    REQUIRED
)

# Apply changes only to copies. git apply can silently skip paths in a nested
# build directory, so patch the exact input file with the macOS patch tool.
function(patch_kio target directory source patch)
    set(input "${KIO_SOURCE_DIR}/src/${directory}/${source}")
    set(outdir "${CMAKE_CURRENT_BINARY_DIR}/src/${directory}")
    set(output "${outdir}/${source}")
    file(MAKE_DIRECTORY "${outdir}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}" "${CMAKE_CURRENT_SOURCE_DIR}/${patch}")
    execute_process(
        COMMAND /usr/bin/patch -s -f -F 0 -o "${output}.new" "${input}" "${CMAKE_CURRENT_SOURCE_DIR}/${patch}"
        WORKING_DIRECTORY "${outdir}"
        COMMAND_ERROR_IS_FATAL ANY
    )
    configure_file("${output}.new" "${output}" COPYONLY)
    get_target_property(type ${target} TYPE)
    if(type STREQUAL "INTERFACE_LIBRARY")
        set(property INTERFACE_SOURCES)
    else()
        set(property SOURCES)
    endif()
    get_target_property(sources ${target} ${property})
    list(REMOVE_ITEM sources "${source}" "${input}")
    list(APPEND sources "${output}")
    set_property(TARGET ${target} PROPERTY ${property} "${sources}")
endfunction()
patch_kio(kio_file kioworkers/file file_unix.cpp file_unix-macos.patch)
patch_kio(kio_file kioworkers/file file_unix_copy.cpp safe-overwrite.patch)
patch_kio(KF6KIOCore core kfileitem.cpp kfileitem-macos.patch)
patch_kio(KF6KIOCore core kmountpoint.cpp kmountpoint.cpp-macos-smb.patch)
patch_kio(KF6KIOCore core kcoredirlister.cpp kcoredirlister.cpp-macos-smb.patch)
patch_kio(KF6KIOCore core kcoredirlister_p.h kcoredirlister_p.h-macos-smb.patch)
# The copied translation unit includes the moc output for both adjacent headers.
configure_file("${KIO_SOURCE_DIR}/src/core/kcoredirlister.h" src/core/kcoredirlister.h COPYONLY)
target_sources(KF6KIOCore PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/macsmbdirectorywatcher.h")
patch_kio(KF6KIOCore core worker.cpp worker.cpp-macos-smb.patch)
patch_kio(KF6KIOCore core scheduler.cpp scheduler.cpp-macos-smb.patch)
foreach(header worker_p.h scheduler.h scheduler_p.h)
    configure_file("${KIO_SOURCE_DIR}/src/core/${header}" "src/core/${header}" COPYONLY)
endforeach()
patch_kio(KF6KIOCore core socketconnectionbackend.cpp socketconnectionbackend-macos.patch)
# Keep the model, its private item class and the associated moc inputs together.
patch_kio(KF6KIOFileWidgets filewidgets kfileplacesmodel.cpp kfileplacesmodel-macos.patch)
patch_kio(KF6KIOFileWidgets filewidgets kfileplacesitem.cpp kfileplacesitem-macos.patch)
patch_kio(KF6KIOFileWidgets filewidgets kfileplacesitem_p.h kfileplacesitem_p.h-macos.patch)
configure_file("${KIO_SOURCE_DIR}/src/filewidgets/kfileplacesmodel.h" src/filewidgets/kfileplacesmodel.h COPYONLY)
target_include_directories(KF6KIOFileWidgets PRIVATE "${KIO_SOURCE_DIR}/src/filewidgets")
patch_kio(trash_common_unix kioworkers/trash trashimpl.cpp trashimpl-macos.patch)
target_include_directories(kio_trash PRIVATE "${KIO_SOURCE_DIR}/src/kioworkers/trash" "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(KF6KIOCore PRIVATE
    "${KIO_SOURCE_DIR}/src/core"
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../src"
)
find_path(KF6_KIOCORE_INCLUDE_DIR
    NAMES KFileItem
    HINTS ${CMAKE_PREFIX_PATH}
    PATH_SUFFIXES include/KF6/KIOCore
    REQUIRED
)
find_path(KF6_KIO_VERSION_INCLUDE_DIR
    NAMES kio_version.h
    HINTS ${CMAKE_PREFIX_PATH}
    PATH_SUFFIXES include/KF6/KIO
    REQUIRED
)
file(STRINGS "${KF6_KIO_VERSION_INCLUDE_DIR}/kio_version.h" kio_version_line REGEX "^#define KIO_VERSION_STRING ")
if(NOT kio_version_line STREQUAL "#define KIO_VERSION_STRING \"6.32.0\"")
    message(FATAL_ERROR "This file worker requires Craft KF6KIO 6.32.0. Found: ${kio_version_line}")
endif()
target_include_directories(kio_file PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${KIO_SOURCE_DIR}/src/kioworkers/file"
    "${KIO_SOURCE_DIR}/src/kioworkers"
    "${KIO_SOURCE_DIR}/src/core"
    "${KIO_SOURCE_DIR}/src"
    "${KF6_KIOCORE_INCLUDE_DIR}"
    "${KF6_KIO_VERSION_INCLUDE_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}/kio-build/src"
    "${CMAKE_CURRENT_BINARY_DIR}/kio-build/src/core"
    "${CMAKE_CURRENT_BINARY_DIR}/kio-build/src/kioworkers/file"
)

# Use the Craft-installed KIOCore ABI, not the KIOCore library configured from this checkout.
get_target_property(KIO_FILE_LIBRARIES kio_file LINK_LIBRARIES)
list(REMOVE_ITEM KIO_FILE_LIBRARIES KF6::KIOCore)
list(APPEND KIO_FILE_LIBRARIES "${KF6KIOCORE_INSTALLED_LIBRARY}")
set_property(TARGET kio_file PROPERTY LINK_LIBRARIES "${KIO_FILE_LIBRARIES}")
set_property(TARGET kio_file APPEND PROPERTY LINK_LIBRARIES KF6::CoreAddons)

set_target_properties(kio_file PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/kf6/kio"
    OUTPUT_NAME kio_file
    PREFIX ""
    SUFFIX ".so"
)
