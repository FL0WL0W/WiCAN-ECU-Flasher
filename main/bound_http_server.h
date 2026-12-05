#pragma once
#include "esp_http_server.h"
esp_err_t start_bound_http_server(httpd_handle_t *server, const httpd_config_t *config, const char *address);
