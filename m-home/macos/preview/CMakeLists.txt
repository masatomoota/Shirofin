# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.24)
project(DolphinMacPdfThumbnail LANGUAGES CXX)

option(BUILD_TESTING "Build local preview tests" OFF)
option(DOLPHIN_MAC_PREVIEW_SMOKE "Build the KIO preview smoke executables" OFF)

if (CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}/stage" CACHE PATH "Local PDF thumbnail staging prefix" FORCE)
endif()

if (NOT APPLE)
    message(FATAL_ERROR "The macOS thumbnail creators require CoreGraphics and AVFoundation")
endif()

enable_language(OBJCXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(ECM 6.23 CONFIG REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH "${ECM_MODULE_PATH}")
include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(ECMQtDeclareLoggingCategory)

find_package(Qt6 6.5 CONFIG REQUIRED COMPONENTS Core Gui Widgets)
find_package(KF6 6.23 REQUIRED COMPONENTS CoreAddons IconThemes I18n KIO)
find_library(COREGRAPHICS_FRAMEWORK CoreGraphics REQUIRED)
find_library(AVFOUNDATION_FRAMEWORK AVFoundation REQUIRED)
find_library(COREMEDIA_FRAMEWORK CoreMedia REQUIRED)
find_library(FOUNDATION_FRAMEWORK Foundation REQUIRED)

set(KIO_EXTRAS_SOURCE_DIR "" CACHE PATH "Pinned kio-extras checkout")
if (NOT KIO_EXTRAS_SOURCE_DIR AND CMAKE_PREFIX_PATH)
    list(GET CMAKE_PREFIX_PATH 0 _craft_prefix)
    get_filename_component(_developer_root "${_craft_prefix}" DIRECTORY)
    set(KIO_EXTRAS_SOURCE_DIR "${_developer_root}/kio-extras" CACHE PATH "Pinned kio-extras checkout" FORCE)
endif()
if (NOT EXISTS "${KIO_EXTRAS_SOURCE_DIR}/thumbnail/thumbnail.cpp")
    message(FATAL_ERROR "Pinned kio-extras thumbnail sources not found at ${KIO_EXTRAS_SOURCE_DIR}/thumbnail")
endif()
set(_thumbnail_source_dir "${CMAKE_CURRENT_BINARY_DIR}/upstream")
file(MAKE_DIRECTORY "${_thumbnail_source_dir}")
foreach(_file IN ITEMS thumbnail.cpp thumbnail.h imagefilter.cpp imagefilter.h thumbnail.json.in config-thumbnail.h.cmake)
    configure_file("${KIO_EXTRAS_SOURCE_DIR}/thumbnail/${_file}" "${_thumbnail_source_dir}/${_file}" COPYONLY)
endforeach()

# This worker can run without a KDE platform theme. Initialize KIconTheme
# before QApplication so QIcon::fromTheme used for folder previews is valid.
set(_thumbnail_cpp "${_thumbnail_source_dir}/thumbnail.cpp")
set(_thumbnail_patch "${CMAKE_CURRENT_SOURCE_DIR}/thumbnail-macos.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_thumbnail_patch}")
execute_process(
    COMMAND /usr/bin/patch -s -f -F 0 -o "${_thumbnail_cpp}.patched" "${_thumbnail_cpp}" "${_thumbnail_patch}"
    WORKING_DIRECTORY "${_thumbnail_source_dir}"
    COMMAND_ERROR_IS_FATAL ANY
)
configure_file("${_thumbnail_cpp}.patched" "${_thumbnail_cpp}" COPYONLY)
file(READ "${_thumbnail_cpp}" _thumbnail_contents)
string(REPLACE "#include <QIcon>" "#include <QIcon>\n#include <KIconTheme>" _thumbnail_contents "${_thumbnail_contents}")
string(REPLACE "    QApplication app(argc, argv);" "    KIconTheme::initTheme();\n    QApplication app(argc, argv);" _thumbnail_contents "${_thumbnail_contents}")
if (NOT _thumbnail_contents MATCHES "KIconTheme::initTheme\(\)")
    message(FATAL_ERROR "Could not initialize KIconTheme in the isolated thumbnail worker source")
endif()
file(WRITE "${_thumbnail_cpp}" "${_thumbnail_contents}")

remove_definitions(-DQT_NO_CAST_FROM_ASCII)
set(HAVE_KEXIV2 FALSE)
if (KF6_VERSION VERSION_GREATER_EQUAL 6.33)
    set(THUMBNAIL_DRAW_FOLDER_BACKGROUND FALSE)
    set(THUMBNAIL_WORKER_CAPABILITY "\"SupportsProvidedFolderIcon\"")
else()
    set(THUMBNAIL_DRAW_FOLDER_BACKGROUND TRUE)
    set(THUMBNAIL_WORKER_CAPABILITY "")
endif()
configure_file("${_thumbnail_source_dir}/config-thumbnail.h.cmake" "${CMAKE_CURRENT_BINARY_DIR}/config-thumbnail.h")
configure_file("${_thumbnail_source_dir}/thumbnail.json.in" "${CMAKE_CURRENT_BINARY_DIR}/thumbnail.json" @ONLY)

add_library(kio_thumbnail MODULE "${_thumbnail_cpp}" "${_thumbnail_source_dir}/imagefilter.cpp")
target_include_directories(kio_thumbnail PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${_thumbnail_source_dir}")
ecm_qt_declare_logging_category(kio_thumbnail
    HEADER thumbnail-logsettings.h
    IDENTIFIER KIO_THUMBNAIL_LOG
    CATEGORY_NAME kf.kio.workers.thumbnail
    OLD_CATEGORY_NAMES log_kio_thumbnail kf.kio.slaves.thumbnail
    DESCRIPTION "KIO thumbnail worker"
    EXPORT KIO_EXTRAS
)
target_link_libraries(kio_thumbnail PRIVATE Qt6::Widgets KF6::CoreAddons KF6::IconThemes KF6::KIOCore KF6::KIOGui KF6::I18n)
set_target_properties(kio_thumbnail PROPERTIES
    OUTPUT_NAME thumbnail
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/kf6/kio"
    SUFFIX ".so"
)
install(TARGETS kio_thumbnail LIBRARY DESTINATION "lib/kf6/kio")

kcoreaddons_add_plugin(pdfthumbnail
    INSTALL_NAMESPACE "kf6/thumbcreator"
    SOURCES pdfthumbnail.cpp pdfpage.cpp
)
target_include_directories(pdfthumbnail PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../thumbnails"
)
target_link_libraries(pdfthumbnail PRIVATE
    Qt6::Core
    Qt6::Gui
    KF6::CoreAddons
    KF6::KIOGui
    "${COREGRAPHICS_FRAMEWORK}"
)
set_target_properties(pdfthumbnail PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/kf6/thumbcreator"
    SUFFIX ".so"
)
install(TARGETS pdfthumbnail LIBRARY DESTINATION "lib/kf6/thumbcreator")

# Retain the plugin ID saved in existing Dolphin profiles.
kcoreaddons_add_plugin(ffmpegthumbs
    INSTALL_NAMESPACE "kf6/thumbcreator"
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/../../thumbnails/avfoundationthumbnail.mm"
)
set_target_properties(ffmpegthumbs PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/kf6/thumbcreator"
    OBJCXX_STANDARD 20
    OBJCXX_STANDARD_REQUIRED ON
    SUFFIX ".so"
)
target_compile_options(ffmpegthumbs PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
target_link_libraries(ffmpegthumbs PRIVATE
    Qt6::Gui
    KF6::CoreAddons
    KF6::KIOGui
    "${AVFOUNDATION_FRAMEWORK}"
    "${COREGRAPHICS_FRAMEWORK}"
    "${COREMEDIA_FRAMEWORK}"
    "${FOUNDATION_FRAMEWORK}"
)
install(TARGETS ffmpegthumbs LIBRARY DESTINATION "lib/kf6/thumbcreator")

if (BUILD_TESTING AND DOLPHIN_MAC_PREVIEW_SMOKE)
    find_program(FFMPEG_EXECUTABLE
        NAMES ffmpeg
        HINTS ${CMAKE_PREFIX_PATH}
        PATH_SUFFIXES bin
        REQUIRED
    )

    add_executable(pdfthumbnail_smoke pdfthumbnail_smoke.cpp pdfpage.cpp)
    target_include_directories(pdfthumbnail_smoke PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(pdfthumbnail_smoke PRIVATE Qt6::Core Qt6::Gui "${COREGRAPHICS_FRAMEWORK}")

    add_executable(thumbnail_preview_smoke "${CMAKE_CURRENT_SOURCE_DIR}/../../thumbnails/thumbnail_preview_smoke.cpp")
    target_link_libraries(thumbnail_preview_smoke PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets KF6::KIOCore KF6::KIOGui "${COREGRAPHICS_FRAMEWORK}")
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/../../../logo.png" PROPERTIES QT_RESOURCE_ALIAS "logo.png")
    qt_add_resources(thumbnail_preview_smoke thumbnail_test_assets
        PREFIX "/testassets"
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../../logo.png"
    )

    set(_embedded_video "${CMAKE_CURRENT_BINARY_DIR}/testdata/thumbnail-smoke.mp4")
    add_custom_command(
        OUTPUT "${_embedded_video}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/testdata"
        COMMAND "${FFMPEG_EXECUTABLE}" -hide_banner -loglevel error -y
            -f lavfi -i "testsrc2=size=160x120:rate=5:duration=3"
            -an -c:v mpeg4 -q:v 5 -pix_fmt yuv420p -movflags +faststart "${_embedded_video}"
        DEPENDS "${FFMPEG_EXECUTABLE}"
        VERBATIM
        COMMENT "Generating the local video preview fixture"
    )
    add_custom_target(thumbnail_video_fixture DEPENDS "${_embedded_video}")
    add_dependencies(thumbnail_preview_smoke thumbnail_video_fixture)
    target_compile_definitions(thumbnail_preview_smoke PRIVATE
        "DOLPHIN_MAC_VIDEO_FIXTURE=\"${_embedded_video}\"")
endif()
