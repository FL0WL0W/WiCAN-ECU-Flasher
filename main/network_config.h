#pragma once
#include <array>
#include <cstdint>
#include <string>
uint32_t parse_ipv4(const std::string &text);
std::string format_ipv4(uint32_t address);
struct IPv4Config {
    std::string mode="dhcp", ipAddress, subnetMask="255.255.255.0", gateway, dns;
    bool defaultGateway=false;
    void validate() const;
};
struct NetworkConfig {
    std::string mode = "ap";
    std::string apSsid, apPassword, stationSsid, stationPassword;
    std::array<IPv4Config,2> stationInterfaces=[] {std::array<IPv4Config,2> result{};result[0].defaultGateway=true;return result;}();
    void validate() const;
};
