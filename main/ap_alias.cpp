#include "ap_alias.h"
#include "esp_netif_net_stack.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/tcpip.h"
#include <atomic>
#include <cstring>
namespace {
netif alias{};
netif *apInterface=nullptr;
bool added=false;
std::atomic<bool> active{false};
err_t output(netif *interface,pbuf *packet) {
    auto *physical=apInterface;
    return physical->linkoutput(physical,packet);
}
err_t initialize(netif *interface) {
    auto *physical=apInterface;
    interface->name[0]='v';interface->name[1]='a';
    interface->hwaddr_len=physical->hwaddr_len;
    memcpy(interface->hwaddr,physical->hwaddr,physical->hwaddr_len);
    interface->mtu=physical->mtu;
    interface->flags=NETIF_FLAG_BROADCAST|NETIF_FLAG_ETHARP|NETIF_FLAG_ETHERNET;
    interface->output=etharp_output;interface->linkoutput=output;
    return ERR_OK;
}
err_t input(pbuf *packet,netif *physical) {
    // Route unicast IPv4 and ARP requests for the second IP to its netif.
    // Broadcasts (including DHCP) continue to the real AP interface.
    unsigned char header[42];
    if(active.load(std::memory_order_acquire) && pbuf_copy_partial(packet,header,sizeof(header),0)==sizeof(header)) {
        int offset=header[12]==0x08 && header[13]==0x00 ? 30 :
                   header[12]==0x08 && header[13]==0x06 ? 38 : -1;
        const unsigned char ip[]={192,168,80,2};
        if(offset>=0 && memcmp(header+offset,ip,4)==0)return tcpip_input(packet,&alias);
    }
    return tcpip_input(packet,physical);
}
esp_err_t start(void *context) {
    auto *physical=static_cast<netif *>(esp_netif_get_netif_impl(static_cast<esp_netif_t *>(context)));
    if(!physical)return ESP_FAIL;
    apInterface=physical;
    // ESP-NETIF treats netif.state as an esp_netif_t when dedicated client
    // data is disabled. Leave it null for this unmanaged lwIP interface.
    if(!added) {
        ip4_addr_t ip,mask,gateway;
        IP4_ADDR(&ip,192,168,80,2);IP4_ADDR(&mask,255,255,255,0);ip4_addr_set_zero(&gateway);
        if(!netif_add(&alias,&ip,&mask,&gateway,nullptr,initialize,tcpip_input))return ESP_FAIL;
        added=true;
    } else { initialize(&alias); }
    // netif_add prepends interfaces. Keep the physical AP ahead of its alias
    // for subnet routes: DHCP's etharp_add_static_entry() chooses a netif by
    // route, and its unicast replies are bound to the physical AP interface.
    // An entry on the alias would leave those replies waiting for ARP from a
    // client that has not received its address yet.
    auto **link=&netif_list;
    while(*link && *link!=&alias)link=&(*link)->next;
    if(*link) {
        *link=alias.next;
        alias.next=physical->next;
        physical->next=&alias;
    }
    netif_set_link_up(&alias);netif_set_up(&alias);
    active.store(true,std::memory_order_release);
    physical->input=input;
    return ESP_OK;
}
esp_err_t stop(void *) {
    active.store(false,std::memory_order_release);
    if(added) {netif_set_down(&alias);netif_set_link_down(&alias);}
    return ESP_OK;
}
}
void start_ap_alias(esp_netif_t *ap) {ESP_ERROR_CHECK(esp_netif_tcpip_exec(start,ap));}
void stop_ap_alias() {ESP_ERROR_CHECK(esp_netif_tcpip_exec(stop,nullptr));}
