#pragma once
#include "esp_http_server.h"
struct WebSite { const char *folder; bool flasherApi; const char *address; };
inline const WebSite flasherSite{"Flasher", true, nullptr};
inline const WebSite efigenieSite{"EFIGenie", false, "192.168.80.2"};
const WebSite &request_site(const httpd_req_t *request);
