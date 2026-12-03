cmake_minimum_required(VERSION 3.30)
set(IDF_TARGET esp32c3 CACHE STRING "MeatPi WiCAN OBD/USB target")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(WiCAN-ECU-Flasher)
include(cmake/ota_flash.cmake)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
option(FLASHER_BUILD_WEBAPP "Build webpack UI and latest released kernels" ON)
if(FLASHER_BUILD_WEBAPP)
    find_program(NPM_EXECUTABLE npm REQUIRED)
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/webapp/node_modules/webpack")
        message(FATAL_ERROR "Install web dependencies first: cd webapp && npm ci")
    endif()
    add_custom_target(web-assets
        COMMAND ${NPM_EXECUTABLE} run build
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/webapp
        COMMENT "Building webpack UI with released E78 and E92 kernels"
        USES_TERMINAL)
    set(FLASHER_WEB_ASSETS "${CMAKE_SOURCE_DIR}/webapp/distGZ")
else()
    set(FLASHER_WEB_ASSETS "${CMAKE_SOURCE_DIR}/web")
endif()
add_custom_target(web-image ALL
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/mkmmrofs.py
            ${FLASHER_WEB_ASSETS} ${CMAKE_BINARY_DIR}/storage.bin --size 0x190000
    COMMENT "Packing browser assets into MMROFS")
if(FLASHER_BUILD_WEBAPP)
    add_dependencies(web-image web-assets)
endif()
