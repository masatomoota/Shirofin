# SPDX-License-Identifier: CC0-1.0
cmake_minimum_required(VERSION 3.21)
project(DolphinMHomeFileNameSearch LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
# kcoreaddons_add_plugin otherwise builds a static archive on a fresh configure.
set(BUILD_SHARED_LIBS ON)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lib")

find_package(ECM 6.0 REQUIRED NO_MODULE)
list(PREPEND CMAKE_MODULE_PATH "${ECM_MODULE_PATH}")
# Stage plugins where Dolphin's portable packaging expects them.
set(KDE_INSTALL_PLUGINDIR "lib/plugins" CACHE STRING "KDE plugin install directory" FORCE)
include(ECMQtDeclareLoggingCategory)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core DBus Network)
find_package(KF6 6.0 REQUIRED COMPONENTS CoreAddons DBusAddons I18n KIO)

if(NOT KIO_EXTRAS_SOURCE_DIR)
    set(KIO_EXTRAS_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../build-search-src")
endif()
if(NOT EXISTS "${KIO_EXTRAS_SOURCE_DIR}/filenamesearch/kio_filenamesearch.cpp")
    message(FATAL_ERROR "Pinned kio-extras source not found at ${KIO_EXTRAS_SOURCE_DIR}. Run build.ps1 to fetch it.")
endif()

kcoreaddons_add_plugin(kio_filenamesearch INSTALL_NAMESPACE "kf6/kio")
set_target_properties(kio_filenamesearch PROPERTIES PREFIX "")
target_sources(kio_filenamesearch PRIVATE
    "${KIO_EXTRAS_SOURCE_DIR}/filenamesearch/kio_filenamesearch.cpp"
)
target_include_directories(kio_filenamesearch PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${KIO_EXTRAS_SOURCE_DIR}/filenamesearch"
    "${KIO_EXTRAS_SOURCE_DIR}/common"
)
target_compile_definitions(kio_filenamesearch PRIVATE TRANSLATION_DOMAIN="kio6_filenamesearch")
target_link_libraries(kio_filenamesearch PRIVATE
    KF6::KIOCore
    KF6::DBusAddons
    KF6::I18n
    Qt6::DBus
    Qt6::Network
)
ecm_qt_declare_logging_category(kio_filenamesearch
    HEADER kio_filenamesearch_debug.h
    IDENTIFIER KIO_FILENAMESEARCH
    CATEGORY_NAME kf.kio.workers.filenamesearch
    OLD_CATEGORY_NAMES kio_filenamesearch kf.kio.slaves.filenamesearch
    DESCRIPTION "KIO filenamesearch"
)

add_executable(filenamesearch_listdir_smoke filenamesearch_listdir_smoke.cpp)
target_link_libraries(filenamesearch_listdir_smoke PRIVATE KF6::KIOCore Qt6::Core)
