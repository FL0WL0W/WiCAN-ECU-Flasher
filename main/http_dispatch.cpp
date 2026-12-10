#include "http_dispatch.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include <stdexcept>
#include <cctype>
#include <cstring>
namespace {
struct Work { httpd_req_t *request; esp_err_t (*handler)(httpd_req_t *); bool closeAfter; };
QueueHandle_t queue;
void worker(void *) {
    Work work{};
    for(;;) {
        if(xQueueReceive(queue,&work,portMAX_DELAY)!=pdTRUE)continue;
        auto fd=httpd_req_to_sockfd(work.request);
        esp_err_t result=ESP_FAIL;
        try {result=work.handler(work.request);} catch(...) {}
        // Async completion does not drain request bodies. Drain on errors and
        // Connection: close too: shutting down with unread TCP data can reset
        // the connection and truncate the JSON error response already sent.
        char discard[512];int count;
        while((count=httpd_req_recv(work.request,discard,sizeof(discard)))>0) {}
        if(count<0)result=ESP_FAIL;
        // Shutdown while the HTTP server still reserves this descriptor for
        // the async request. A queued close after completion can race FD reuse.
        if(result!=ESP_OK || work.closeAfter)shutdown(fd,SHUT_RDWR);
        httpd_req_async_handler_complete(work.request);
    }
}
}
void start_http_dispatch() {
    if(queue)return; // Shared operation worker for both HTTP listeners.
    queue=xQueueCreate(4,sizeof(Work));
    if(!queue || xTaskCreate(worker,"http-operations",12288,nullptr,5,nullptr)!=pdPASS)
        throw std::runtime_error("cannot start HTTP operation task");
}
esp_err_t dispatch_http(httpd_req_t *request,esp_err_t (*handler)(httpd_req_t *)) {
    char connection[64]{};
    httpd_req_get_hdr_value_str(request,"Connection",connection,sizeof(connection));
    for(char &ch:connection)ch=char(std::tolower(static_cast<unsigned char>(ch)));
    httpd_req_t *copy=nullptr;
    if(httpd_req_async_handler_begin(request,&copy)!=ESP_OK)return ESP_FAIL;
    Work work{copy,handler,strstr(connection,"close")!=nullptr};
    if(xQueueSend(queue,&work,0)!=pdTRUE) {
        httpd_resp_set_status(copy,"503 Service Unavailable");httpd_resp_set_type(copy,"application/json");
        httpd_resp_set_hdr(copy,"Connection","close");
        httpd_resp_sendstr(copy,"{\"ok\":false,\"error\":\"HTTP operation queue is full\"}");
        httpd_req_async_handler_complete(copy);
        return ESP_FAIL;
    }
    return ESP_OK;
}
