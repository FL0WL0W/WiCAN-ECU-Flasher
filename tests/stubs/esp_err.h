#pragma once
#include <cassert>
using esp_err_t = int;
constexpr int ESP_OK=0, ESP_FAIL=-1, ESP_ERR_TIMEOUT=1;
inline const char *esp_err_to_name(int) { return "mock driver failure"; }
#define ESP_ERROR_CHECK(x) assert((x)==0)
