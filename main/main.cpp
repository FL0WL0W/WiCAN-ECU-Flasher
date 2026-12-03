#include "api.h"
#include "MMROFS.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include <cstring>

extern "C" void app_main() {
    // Preserve shared recovery configuration rather than erasing NVS on errors.
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    wifi_config_t wifi{};
    strlcpy(reinterpret_cast<char *>(wifi.ap.ssid), CONFIG_FLASHER_WIFI_SSID, sizeof(wifi.ap.ssid));
    strlcpy(reinterpret_cast<char *>(wifi.ap.password), CONFIG_FLASHER_WIFI_PASSWORD, sizeof(wifi.ap.password));
    nvs_handle_t nvs;
    ESP_ERROR_CHECK(nvs_open("wifi_config", NVS_READWRITE, &nvs));
    bool changed = false;
    size_t n = sizeof(wifi.ap.ssid);
    auto err = nvs_get_str(nvs, "ssid", reinterpret_cast<char *>(wifi.ap.ssid), &n);
    if (err == ESP_ERR_NVS_NOT_FOUND || (err == ESP_OK && !wifi.ap.ssid[0])) {
        strlcpy(reinterpret_cast<char *>(wifi.ap.ssid), CONFIG_FLASHER_WIFI_SSID, sizeof(wifi.ap.ssid));
        ESP_ERROR_CHECK(nvs_set_str(nvs, "ssid", reinterpret_cast<char *>(wifi.ap.ssid)));
        changed = true;
    } else ESP_ERROR_CHECK(err);
    n = sizeof(wifi.ap.password);
    err = nvs_get_str(nvs, "password", reinterpret_cast<char *>(wifi.ap.password), &n);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_ERROR_CHECK(nvs_set_str(nvs, "password", reinterpret_cast<char *>(wifi.ap.password)));
        changed = true;
    } else ESP_ERROR_CHECK(err);
    uint8_t authmode;
    err = nvs_get_u8(nvs, "authmode", &authmode);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        authmode = wifi.ap.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        ESP_ERROR_CHECK(nvs_set_u8(nvs, "authmode", authmode));
        changed = true;
    } else ESP_ERROR_CHECK(err);
    if (changed) ESP_ERROR_CHECK(nvs_commit(nvs));
    nvs_close(nvs);
    wifi.ap.ssid_len = strlen(reinterpret_cast<char *>(wifi.ap.ssid));
    wifi.ap.max_connection = 4;
    wifi.ap.authmode = wifi.ap.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi));
    ESP_ERROR_CHECK(esp_wifi_start());
    const mmrofs_mount_cfg_t fs = {.base_path = "/mm", .partition_label = "storage", .max_files = 4};
    ESP_ERROR_CHECK(mmrofs_register_vfs(&fs));
    start_api();
    ESP_LOGI("flasher", "AP %s, HTTP http://192.168.4.1", wifi.ap.ssid);
}
