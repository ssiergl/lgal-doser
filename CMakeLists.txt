# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.22)

# Circuit board with its pins and pump count. Other boards and module variants:
# idf.py -B build-d5v1-N8R8 -DBOARD=d5v1 -DVARIANT=N8R8 build
set(BOARD "d5v1" CACHE STRING "Board the firmware is built for, see boards/")

# Settings, board and module variant are handled the same way for all LGAL devices
include(components/lgal_core/cmake/device.cmake OPTIONAL RESULT_VARIABLE device_cmake)
if(NOT device_cmake)
    message(FATAL_ERROR "components/lgal_core/ is empty: the Git submodules are not checked out. Run 'git "
                        "submodule update --init' (or clone with --recursive); a ZIP download from GitHub has "
                        "no submodules.")
endif()

# Firmware version lives in version.txt and ends up in esp_app_desc_t.version
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lgal_doser)
