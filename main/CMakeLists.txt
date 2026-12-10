idf_component_register(SRCS "station_network.cpp" "dhcp_client.cpp" "main.cpp" "api.cpp" "can_transport.cpp" "bam_can_adapter.cpp" "flash_stream.cpp"
    "can_service_manager.cpp" "slcan_handler.cpp" "communication_service_socket.cpp" "slcan_server.cpp"
    "elm327_handler.cpp" "elm327_server.cpp" "network_config.cpp" "network.cpp" "device_api.cpp"
    "websocket_server.cpp" "ble_server.cpp" "http_dispatch.cpp" "bound_http_server.cpp" "ap_alias.cpp" "station_network.cpp" "dhcp_client.cpp" "web_site.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_http_server esp_wifi esp_netif esp_event nvs_flash
                  esp_driver_gpio driver esp_timer json MMROFS bt)
if(CMAKE_BUILD_EARLY_EXPANSION)
    return()
endif()
include(FetchContent)
# Pin both libraries: ECUService's own transitive declaration otherwise tracks main.
FetchContent_Declare(EmbeddedIOServices
    GIT_REPOSITORY https://github.com/FL0WL0W/EmbeddedIOServices.git
    GIT_TAG 945985f4d9c9a3eb56b349b72c8862256bbdfc4c)
FetchContent_MakeAvailable(EmbeddedIOServices)
FetchContent_Declare(ECUService
    GIT_REPOSITORY https://github.com/FL0WL0W/ECUService.git
    GIT_TAG 5359270a8446e7f8376d6ddd8f448a6861e64ebb)
FetchContent_MakeAvailable(ECUService)
target_link_libraries(${COMPONENT_LIB} PRIVATE ECUService)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)

target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=lwip_bind" "-Wl,--wrap=ip4_route_src_hook")
