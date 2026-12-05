#include "web_site.h"
#include "station_network.h"
#include "lwip/sockets.h"
#include <cstring>
const WebSite &request_site(const httpd_req_t *request) {
    auto *context=static_cast<const WebSite *>(request->user_ctx);
    if(context && !context->flasherApi)return *context;
    auto address=secondary_station_address();
    if(address) {
        sockaddr_storage local{};socklen_t size=sizeof(local);
        if(getsockname(httpd_req_to_sockfd(const_cast<httpd_req_t *>(request)),reinterpret_cast<sockaddr *>(&local),&size)==0) {
            if(local.ss_family==AF_INET && reinterpret_cast<sockaddr_in *>(&local)->sin_addr.s_addr==address)return efigenieSite;
#if LWIP_IPV6
            if(local.ss_family==AF_INET6) {
                const auto &ip=reinterpret_cast<sockaddr_in6 *>(&local)->sin6_addr;
                if(IN6_IS_ADDR_V4MAPPED(&ip) && !memcmp(&ip.un.u8_addr[12],&address,4))return efigenieSite;
            }
#endif
        }
    }
    return context?*context:flasherSite;
}
