#pragma once
#include "esp_err.h"
struct esp_partition_t {};
constexpr int ESP_PARTITION_TYPE_APP=0, ESP_PARTITION_SUBTYPE_APP_FACTORY=0;
inline const esp_partition_t* esp_partition_find_first(int,int,const char*) { static esp_partition_t p; return &p; }
inline int esp_ota_set_boot_partition(const esp_partition_t*) { return 0; }
inline void esp_restart() {}
