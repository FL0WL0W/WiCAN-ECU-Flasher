#pragma once
#include "esp_http_server.h"
#include "web_site.h"
httpd_handle_t start_api(void (*registerExtensions)(httpd_handle_t, const WebSite &) = nullptr, const WebSite &site = flasherSite);
