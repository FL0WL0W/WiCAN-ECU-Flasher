#include "bound_http_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include <atomic>
#include <cstring>
#include <mutex>
namespace {
std::mutex startupMutex;
std::atomic<TaskHandle_t> bindingTask{nullptr};
in_addr_t bindingAddress;
}
// ESP HTTPD has no listener-address option. Its listener is bound synchronously
// by httpd_start. Scope this adapter to that task, TCP and the HTTP port; other
// servers, DHCP and control sockets retain the normal SDK bind behavior.
extern "C" int __real_lwip_bind(int, const struct sockaddr *, socklen_t);
extern "C" int __wrap_lwip_bind(int fd, const struct sockaddr *address, socklen_t length) {
    if(bindingTask.load(std::memory_order_acquire)==xTaskGetCurrentTaskHandle()) {
        int type=0; socklen_t size=sizeof(type);
        if(getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&size)==0 && type==SOCK_STREAM) {
            if(address->sa_family==AF_INET && length>=sizeof(sockaddr_in)) {
                auto local=*reinterpret_cast<const sockaddr_in *>(address);
                if(local.sin_port==htons(80)) {
                    local.sin_addr.s_addr=bindingAddress;
                    return __real_lwip_bind(fd,reinterpret_cast<sockaddr *>(&local),sizeof(local));
                }
            }
#if LWIP_IPV6
            if(address->sa_family==AF_INET6 && length>=sizeof(sockaddr_in6)) {
                auto local=*reinterpret_cast<const sockaddr_in6 *>(address);
                if(local.sin6_port==htons(80)) {
                    memset(&local.sin6_addr,0,sizeof(local.sin6_addr));
                    local.sin6_addr.un.u8_addr[10]=local.sin6_addr.un.u8_addr[11]=0xff;
                    memcpy(&local.sin6_addr.un.u8_addr[12],&bindingAddress,4);
                    return __real_lwip_bind(fd,reinterpret_cast<sockaddr *>(&local),sizeof(local));
                }
            }
#endif
        }
    }
    return __real_lwip_bind(fd,address,length);
}
esp_err_t start_bound_http_server(httpd_handle_t *server,const httpd_config_t *config,const char *address) {
    std::lock_guard<std::mutex> lock(startupMutex);
    if(!address)return httpd_start(server,config);
    bindingAddress=inet_addr(address);
    bindingTask.store(xTaskGetCurrentTaskHandle(),std::memory_order_release);
    auto result=httpd_start(server,config);
    bindingTask.store(nullptr,std::memory_order_release);
    return result;
}
