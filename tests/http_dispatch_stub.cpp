#include "http_dispatch.h"
void start_http_dispatch() {}
esp_err_t dispatch_http(httpd_req_t *request,esp_err_t (*handler)(httpd_req_t *)) {return handler(request);}

esp_err_t start_bound_http_server(httpd_handle_t *server,const httpd_config_t *config,const char *) { return httpd_start(server,config); }

#include "web_site.h"
const WebSite &request_site(const httpd_req_t *request) {return request->user_ctx?*static_cast<const WebSite *>(request->user_ctx):flasherSite;}
