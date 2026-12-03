cmake_minimum_required(VERSION 3.30)
set(IDF_TARGET esp32c3 CACHE STRING "MeatPi WiCAN OBD/USB target")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(WiCAN-ECU-Flasher)
include(cmake/ota_flash.cmake)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_target(web-image ALL
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/mkmmrofs.py
            ${CMAKE_SOURCE_DIR}/web ${CMAKE_BINARY_DIR}/storage.bin --size 0x190000
    COMMENT "Packing browser assets into MMROFS")
