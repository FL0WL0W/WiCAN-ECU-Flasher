#include "station_network.h"
#include "dhcp_client.h"
#include "esp_netif_net_stack.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/tcpip.h"
#include "lwip/raw.h"
#include "lwip/dns.h"
#include "lwip/inet_chksum.h"
#include "lwip/timeouts.h"
#include <atomic>
#include <cstring>
namespace {
esp_netif_t *stationInterface=nullptr;
netif alias{},*physical=nullptr;
bool added=false,connected=false;
raw_pcb *receiver=nullptr;
std::array<IPv4Config,2> configs;
std::array<DHCPClient,2> clients;
std::array<StationInterfaceStatus,2> statuses;
std::atomic<uint32_t> secondaryAddress{0};
uint64_t now() {return uint64_t(esp_timer_get_time())/1000000;}
netif *interfaceFor(size_t index) {return index?&alias:physical;}
ip4_addr_t ipv4(uint32_t host) {ip4_addr_t ip{};ip.addr=lwip_htonl(host);return ip;}
void routes() {
    netif *owner=nullptr;uint32_t dns=0;
    for(size_t i=0;i<2;++i)if(configs[i].defaultGateway && statuses[i].address) {owner=interfaceFor(i);dns=statuses[i].dns;}
    // No owner means no routed default gateway; local subnet routes still work.
    netif_set_default(owner?owner:physical);
    ip_addr_t resolver{};IP_SET_TYPE_VAL(resolver,IPADDR_TYPE_V4);ip_2_ip4(&resolver)->addr=lwip_htonl(dns);
    dns_setserver(0,&resolver);
}
bool apply(size_t index,const DHCPLease &lease) {
    auto &status=statuses[index];const auto &config=configs[index];
    if(lease.address && lease.address==statuses[1-index].address) {
        ESP_LOGE("station","Ignoring duplicate lease for interface %u",unsigned(index));return false;
    }
    status.address=lease.address;status.mask=lease.mask;
    status.gateway=config.defaultGateway?lease.gateway:0;status.dns=lease.dns;
    auto ip=ipv4(status.address),mask=ipv4(status.mask),gateway=ipv4(status.gateway);
    if(index)secondaryAddress.store(ip.addr,std::memory_order_release);
    netif_set_addr(interfaceFor(index),&ip,&mask,&gateway);routes();
    if(status.address)ESP_LOGI("station","%s: %s/%s, gateway %s",index?"EFIGenie":"Flasher",format_ipv4(status.address).c_str(),format_ipv4(status.mask).c_str(),format_ipv4(status.gateway).c_str());
    return true;
}
err_t output(netif *,pbuf *packet) {return physical->linkoutput(physical,packet);}
err_t initialize(netif *interface) {
    interface->name[0]='s';interface->name[1]='v';interface->hwaddr_len=physical->hwaddr_len;
    memcpy(interface->hwaddr,physical->hwaddr,physical->hwaddr_len);interface->mtu=physical->mtu;
    interface->flags=NETIF_FLAG_BROADCAST|NETIF_FLAG_ETHARP|NETIF_FLAG_ETHERNET;
    interface->output=etharp_output;interface->linkoutput=output;return ERR_OK;
}
err_t input(pbuf *packet,netif *interface) {
    unsigned char header[42];auto ip=secondaryAddress.load(std::memory_order_acquire);
    if(ip && pbuf_copy_partial(packet,header,sizeof(header),0)==sizeof(header)) {
        int offset=header[12]==8 && header[13]==0?30:header[12]==8 && header[13]==6?38:-1;
        if(offset>=0 && memcmp(header+offset,&ip,4)==0)return tcpip_input(packet,&alias);
    }
    return tcpip_input(packet,interface);
}
void send(const DHCPClient::Packet &payload) {
    if(!connected || !receiver)return;
    // A raw PCB leaves UDP/68 exclusively under our control; both clients are
    // demultiplexed by transaction ID and stable DHCP identity, not IP address.
    std::vector<uint8_t> packet(28+payload.size(),0);auto *p=packet.data();size_t size=packet.size();
    p[0]=0x45;p[2]=size>>8;p[3]=size;p[8]=64;p[9]=17;memset(p+16,255,4);
    auto checksum=inet_chksum(p,20);memcpy(p+10,&checksum,2);
    p[20]=0;p[21]=68;p[22]=0;p[23]=67;p[24]=(size-20)>>8;p[25]=size-20;
    // IPv4 permits a zero UDP checksum. IP checksum is computed above.
    memcpy(p+28,payload.data(),payload.size());
    auto *buffer=pbuf_alloc(PBUF_LINK,packet.size(),PBUF_RAM);if(!buffer)return;
    pbuf_take(buffer,p,packet.size());
    ip_addr_t destination{},source{};IP_SET_TYPE_VAL(destination,IPADDR_TYPE_V4);IP_SET_TYPE_VAL(source,IPADDR_TYPE_V4);
    ip_2_ip4(&destination)->addr=0xffffffff;
    auto result=raw_sendto_if_src(receiver,buffer,&destination,physical,&source);pbuf_free(buffer);
    if(result!=ERR_OK)ESP_LOGW("station","DHCP send failed: %d",int(result));
}
u8_t receive(void *,raw_pcb *,pbuf *packet,const ip_addr_t *) {
    if(!connected || packet->tot_len<28 || packet->tot_len>1500)return 0;
    std::vector<uint8_t> bytes(packet->tot_len);pbuf_copy_partial(packet,bytes.data(),bytes.size(),0);
    auto *p=bytes.data();size_t header=(p[0]&15)*4;
    if((p[0]>>4)!=4 || header<20 || header+8>bytes.size() || p[9]!=17 ||
       p[header]!=0 || p[header+1]!=67 || p[header+2]!=0 || p[header+3]!=68)return 0;
    size_t length=(size_t(p[header+4])<<8)|p[header+5];
    if(length<8 || header+length>bytes.size())return 0;
    if(p[header+6] || p[header+7]) {
        auto *udp=pbuf_alloc(PBUF_RAW,length,PBUF_RAM);if(!udp)return 0;
        pbuf_take(udp,p+header,length);ip4_addr_t source{},destination{};
        memcpy(&source.addr,p+12,4);memcpy(&destination.addr,p+16,4);
        auto checksum=inet_chksum_pseudo(udp,17,length,&source,&destination);pbuf_free(udp);
        if(checksum)return 0;
    }
    for(size_t i=0;i<2;++i)if(configs[i].mode=="dhcp" && clients[i].receive(p+header+8,length-8,now())) {
        pbuf_free(packet);return 1;
    }
    return 0;
}
void tick(void *) {
    if(!connected)return;
    for(size_t i=0;i<2;++i)if(configs[i].mode=="dhcp")clients[i].poll(now());
    sys_timeout(500,tick,nullptr);
}
esp_err_t connect(void *) {
    if(connected)return ESP_OK;
    physical=static_cast<netif *>(esp_netif_get_netif_impl(stationInterface));if(!physical)return ESP_FAIL;
    if(!added) {
        ip4_addr_t zero{};
        if(!netif_add(&alias,&zero,&zero,&zero,nullptr,initialize,tcpip_input))return ESP_FAIL;
        added=true;
    } else initialize(&alias);
    // Keep the physical interface first for same-subnet ARP route lookups.
    auto **link=&netif_list;while(*link && *link!=&alias)link=&(*link)->next;
    if(*link) {*link=alias.next;alias.next=physical->next;physical->next=&alias;}
    netif_set_link_up(&alias);netif_set_up(&alias);physical->input=input;
    receiver=raw_new_ip_type(IPADDR_TYPE_V4,17);if(!receiver)return ESP_ERR_NO_MEM;
    raw_bind_netif(receiver,physical);raw_recv(receiver,receive,nullptr);raw_setflags(receiver,RAW_FLAGS_HDRINCL);
    connected=true;
    for(size_t i=0;i<2;++i) {
        auto &client=clients[i];memcpy(client.identity.data(),physical->hwaddr,6);
        if(i) {client.identity[0]=(client.identity[0]|2)&0xfe;client.identity[5]^=0x80;}
        client.send=send;client.configure=[i](const DHCPLease &lease){return apply(i,lease);};
        if(configs[i].mode=="dhcp")client.start(now(),esp_random());
        else {
            const auto &c=configs[i];DHCPLease lease{};
            lease.address=parse_ipv4(c.ipAddress);lease.mask=parse_ipv4(c.subnetMask);
            lease.gateway=c.gateway.empty()?0:parse_ipv4(c.gateway);lease.dns=c.dns.empty()?0:parse_ipv4(c.dns);
            apply(i,lease);
        }
    }
    sys_timeout(500,tick,nullptr);return ESP_OK;
}
esp_err_t disconnect(void *) {
    connected=false;sys_untimeout(tick,nullptr);
    if(receiver){raw_remove(receiver);receiver=nullptr;}
    for(size_t i=0;i<2;++i) {
        clients[i].stop();
        if(statuses[i].address)apply(i,{}); // Manual addresses also leave on disconnect.
        statuses[i]={};
    }
    secondaryAddress.store(0,std::memory_order_release);
    if(added){netif_set_down(&alias);netif_set_link_down(&alias);}
    return ESP_OK;
}
esp_err_t snapshot(void *context) {
    auto &result=*static_cast<std::array<StationInterfaceStatus,2> *>(context);result=statuses;
    for(size_t i=0;i<2;++i)result[i].dhcpState=configs[i].mode=="dhcp"?clients[i].state():"manual";
    return ESP_OK;
}
}
void configure_station_network(esp_netif_t *station,const std::array<IPv4Config,2> &config) {
    stationInterface=station;configs=config;
    // Both logical clients are managed together so only the selected client
    // installs a default gateway or global DNS resolver, including on renewals.
    // The physical STA is created without ESP_NETIF_DHCP_CLIENT.
}
void connect_station_network() {ESP_ERROR_CHECK(esp_netif_tcpip_exec(connect,nullptr));}
void disconnect_station_network() {ESP_ERROR_CHECK(esp_netif_tcpip_exec(disconnect,nullptr));}
std::array<StationInterfaceStatus,2> station_network_status() {
    std::array<StationInterfaceStatus,2> result{};ESP_ERROR_CHECK(esp_netif_tcpip_exec(snapshot,&result));return result;
}
uint32_t secondary_station_address() {return secondaryAddress.load(std::memory_order_acquire);}
extern "C" netif *__real_ip4_route_src_hook(const ip4_addr_t *,const ip4_addr_t *);
extern "C" netif *__wrap_ip4_route_src_hook(const ip4_addr_t *src,const ip4_addr_t *destination) {
    if(connected && src && !ip4_addr_isany(src) &&
       (ip4_addr_cmp(src,netif_ip4_addr(physical)) || ip4_addr_cmp(src,netif_ip4_addr(&alias)))) {
        // Prefer directly connected destinations, then the single gateway
        // owner, even when the TCP connection's local IP belongs to its peer.
        for(auto *candidate=netif_list;candidate;candidate=candidate->next)
            if(netif_is_up(candidate) && netif_is_link_up(candidate) && !ip4_addr_isany(netif_ip4_addr(candidate)) &&
               ip4_addr_netcmp(destination,netif_ip4_addr(candidate),netif_ip4_netmask(candidate)))return candidate;
        for(size_t i=0;i<2;++i)if(configs[i].defaultGateway && statuses[i].address && statuses[i].gateway)return interfaceFor(i);
        return ip4_addr_cmp(src,netif_ip4_addr(&alias))?&alias:physical;
    }
    return __real_ip4_route_src_hook(src,destination);
}
