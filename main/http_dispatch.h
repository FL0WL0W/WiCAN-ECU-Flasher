#pragma once
#include "esp_http_server.h"
void start_http_dispatch();
esp_err_t dispatch_http(httpd_req_t *request, esp_err_t (*handler)(httpd_req_t *));
