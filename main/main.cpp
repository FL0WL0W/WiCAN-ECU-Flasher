#include "api.h"
#include "slcan_server.h"
#include "elm327_server.h"
#include "ble_server.h"
#include "network.h"
#include "device_api.h"
#include "websocket_server.h"
#include "MMROFS.h"
#include "esp_err.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include <dirent.h>
#include <cstring>
#include <string>
#include <unistd.h>

extern "C" void app_main() {
    ESP_ERROR_CHECK(nvs_flash_init());
    start_network();
    const mmrofs_mount_cfg_t fs = {.base_path = "/mm", .partition_label = "storage", .max_files = 8};
    ESP_ERROR_CHECK(mmrofs_register_vfs(&fs));
    // Reclaim staging files left by an interrupted upload or power loss.
    if(auto *directory=opendir("/mm")) {
        while(auto *entry=readdir(directory)) {
            std::string name(entry->d_name);
            if(name.rfind(".upload-",0)==0 || name.rfind("Flasher/.upload-",0)==0 || name.rfind("EFIGenie/.upload-",0)==0)
                unlink((std::string("/mm/")+name).c_str());
        }
        closedir(directory);
    }
    auto extensions=[](httpd_handle_t server, const WebSite &site) {register_device_api(server,site);register_websockets(server);};
    start_api(extensions,flasherSite);
    start_api(extensions,efigenieSite);
    start_slcan();
    start_elm327();
    start_ble();
    ESP_LOGI("flasher", "HTTP 80, SLCAN 3333, ELM327 35000, BLE and WebSocket bridges ready");
}
