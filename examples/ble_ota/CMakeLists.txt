cmake_minimum_required(VERSION 3.16)
set(IDF_TARGET esp32c3 CACHE STRING "Example target")
set(PROJECT_VER "1.0.0" CACHE STRING "Firmware version (major.minor.patch)")
# A standalone copy can contain both components locally. In this repository
# the example builds directly against the same sources as the GameBox.
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/components/ble_ota/CMakeLists.txt")
    list(APPEND EXTRA_COMPONENT_DIRS "../../components/ble_ota" "../../components/ota")
endif()
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(c3_ble_ota_demo)
