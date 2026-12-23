# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.24)
project(DolphinMacVolumeTrashProbe LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 CONFIG REQUIRED COMPONENTS Core)
find_package(KF6KIO CONFIG REQUIRED)

add_executable(macos_volume_trash_probe volume_trash.cpp)
target_link_libraries(macos_volume_trash_probe PRIVATE KF6::KIOCore Qt6::Core)

add_executable(macos_trash_batch_test trash_batch_test.cpp)
target_link_libraries(macos_trash_batch_test PRIVATE Qt6::Core)
