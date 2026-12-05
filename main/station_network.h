#pragma once
#include "network_config.h"
#include "esp_netif.h"
struct StationInterfaceStatus {
    uint32_t address=0,mask=0,gateway=0,dns=0;
    std::string dhcpState="stopped";
};
void configure_station_network(esp_netif_t *station,const std::array<IPv4Config,2> &config);
void connect_station_network();
void disconnect_station_network();
std::array<StationInterfaceStatus,2> station_network_status();
uint32_t secondary_station_address(); // IPv4 network byte order for socket comparisons.
