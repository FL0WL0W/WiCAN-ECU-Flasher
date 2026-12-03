idf_component_register(SRCS "main.cpp" "api.cpp" "can_transport.cpp" "flash_stream.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_http_server esp_wifi esp_netif esp_event nvs_flash
                  esp_driver_gpio driver esp_timer app_update json MMROFS)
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
    GIT_TAG 5e25bdcad46dbc21d9270b985d2b3f52711f9dd0)
FetchContent_MakeAvailable(ECUService)
target_link_libraries(${COMPONENT_LIB} PRIVATE ECUService)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
