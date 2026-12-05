#pragma once
#include "esp_err.h"
#include <string>
#include <cstring>
#include <cstdint>
using httpd_handle_t=void*;
constexpr int HTTP_GET=0, HTTP_POST=1, HTTPD_SOCK_ERR_TIMEOUT=-2;
struct httpd_req_t {
    const char *uri;
    int method;
    size_t content_len;
    std::string input, output, status="200 OK";
    size_t offset=0;
    std::string contentType;
    size_t receiveCap=SIZE_MAX;
    void *user_ctx=nullptr;
    size_t chunkCalls=0, largestChunk=0, failChunkAt=SIZE_MAX;
    std::string accept, responseType;
};
using handler_t = esp_err_t(*)(httpd_req_t*);
struct httpd_config_t { void *uri_match_fn; unsigned stack_size,recv_wait_timeout,send_wait_timeout,max_uri_handlers,max_open_sockets; bool lru_purge_enable; unsigned ctrl_port; };
#define HTTPD_DEFAULT_CONFIG() {}
inline void *httpd_uri_match_wildcard=nullptr;
struct httpd_uri_t { const char *uri; int method; handler_t handler; void *user_ctx; };
inline int httpd_start(void **s,const httpd_config_t*) { *s=nullptr; return 0; }
inline int httpd_register_uri_handler(void*,const httpd_uri_t*) { return 0; }
inline int httpd_req_recv(httpd_req_t *r,char *p,size_t n) { n=std::min(std::min(n,r->receiveCap),r->input.size()-r->offset); memcpy(p,r->input.data()+r->offset,n); r->offset+=n; return n; }
inline int httpd_resp_set_status(httpd_req_t*r,const char*s) { r->status=s; return 0; }
inline int httpd_resp_set_type(httpd_req_t*r,const char*t) { r->responseType=t; return 0; }
inline int httpd_resp_set_hdr(httpd_req_t*,const char*,const char*) { return 0; }
inline int httpd_req_get_hdr_value_str(httpd_req_t*r,const char*k,char*out,size_t n) {
    const auto &value=std::string(k)=="Accept"?r->accept:r->contentType;
    if((std::string(k)!="Content-Type" && std::string(k)!="Accept") || value.empty() || value.size()>=n)return -1;
    std::strcpy(out,value.c_str());return 0;
}
inline int httpd_resp_send(httpd_req_t*r,const char*s,size_t n) { if(n)r->output.assign(s,n);else r->output.clear();return 0; }

inline int httpd_resp_sendstr(httpd_req_t*r,const char*s) { r->output=s; return 0; }
inline int httpd_resp_send_chunk(httpd_req_t*r,const char*s,size_t n) { r->largestChunk=std::max(r->largestChunk,n); if(r->chunkCalls++==r->failChunkAt)return ESP_FAIL; if(s)r->output.append(s,n); return 0; }
