# ESPRecovery owns factory. ESP-IDF otherwise places the app in the first
# bootable partition (factory). Retarget the generated flash metadata to ota_0.
partition_table_get_partition_info(flasher_offset "--partition-name ota_0" "offset")
if(NOT flasher_offset)
    message(FATAL_ERROR "ESPRecovery-compatible ota_0 partition is required")
endif()
partition_table_get_partition_info(default_offset "--partition-boot-default" "offset")
foreach(flash_target flash app-flash)
    foreach(property FLASH_FILE FLASH_ENTRY IMAGES)
        get_property(entries TARGET ${flash_target} PROPERTY ${property})
        list(FILTER entries EXCLUDE REGEX "${default_offset}")
        set_property(TARGET ${flash_target} PROPERTY ${property} "${entries}")
    endforeach()
    esptool_py_flash_target_image(${flash_target} app "${flasher_offset}" "${CMAKE_BINARY_DIR}/${PROJECT_BIN}")
endforeach()
partition_table_add_check_size_target(flasher_check_size
    DEPENDS gen_project_binary BINARY_PATH "${CMAKE_BINARY_DIR}/${PROJECT_BIN}"
    PARTITION_TYPE app PARTITION_SUBTYPE ota_0)
add_dependencies(app flasher_check_size)
