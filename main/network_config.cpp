#include "network_config.h"
#include <stdexcept>
uint32_t parse_ipv4(const std::string &text) {
    uint32_t result=0;size_t pos=0;
    for(unsigned part=0;part<4;++part) {
        unsigned value=0,count=0;
        while(pos<text.size() && text[pos]>='0' && text[pos]<='9') {
            value=value*10+unsigned(text[pos++]-'0');
            if(++count>3 || value>255)throw std::invalid_argument("invalid IPv4 address");
        }
        if(!count || (part<3 && (pos==text.size() || text[pos++]!='.')))throw std::invalid_argument("invalid IPv4 address");
        result=(result<<8)|value;
    }
    if(pos!=text.size())throw std::invalid_argument("invalid IPv4 address");
    return result;
}
std::string format_ipv4(uint32_t address) {
    return std::to_string(address>>24)+"."+std::to_string((address>>16)&255)+"."+std::to_string((address>>8)&255)+"."+std::to_string(address&255);
}
namespace {
bool unicast(uint32_t ip) {return ip && (ip>>24)!=0 && (ip>>24)!=127 && (ip>>24)<224;}
}
void IPv4Config::validate() const {
    if(mode!="dhcp" && mode!="manual")throw std::invalid_argument("IPv4 mode must be dhcp or manual");
    if(mode=="dhcp")return;
    auto ip=parse_ipv4(ipAddress),mask=parse_ipv4(subnetMask),inverse=~mask;
    if(!mask || (inverse & (inverse+1)))throw std::invalid_argument("subnet mask must be contiguous");
    if(!unicast(ip) || (inverse>1 && (!(ip&inverse) || (ip&inverse)==inverse)))throw std::invalid_argument("IP must be a usable host address");
    if(!gateway.empty()) {
        auto gw=parse_ipv4(gateway);
        if(!defaultGateway)throw std::invalid_argument("only the default gateway interface may configure a gateway");
        if(!unicast(gw) || gw==ip || (gw&mask)!=(ip&mask) || (inverse>1 && (!(gw&inverse) || (gw&inverse)==inverse)))
            throw std::invalid_argument("gateway must be a different host in the interface subnet");
    }
    if(!dns.empty() && !unicast(parse_ipv4(dns)))throw std::invalid_argument("invalid DNS server");
}
void NetworkConfig::validate() const {
    for(const auto &interface:stationInterfaces)interface.validate();
    if(stationInterfaces[0].defaultGateway && stationInterfaces[1].defaultGateway)
        throw std::invalid_argument("only one station interface may use a default gateway");
    if(stationInterfaces[0].mode=="manual" && stationInterfaces[1].mode=="manual" &&
       parse_ipv4(stationInterfaces[0].ipAddress)==parse_ipv4(stationInterfaces[1].ipAddress))
        throw std::invalid_argument("station interfaces must have different IP addresses");
    if (mode != "ap" && mode != "station" && mode != "ap_station")
        throw std::invalid_argument("Wi-Fi mode must be ap, station, or ap_station");
    if (apSsid.empty() || apSsid.size() > 32) throw std::invalid_argument("AP SSID must be 1..32 bytes");
    if (!apPassword.empty() && (apPassword.size() < 8 || apPassword.size() > 63))
        throw std::invalid_argument("AP password must be empty or 8..63 bytes");
    if (stationSsid.size() > 32 || (mode != "ap" && stationSsid.empty()))
        throw std::invalid_argument("Station SSID must be 1..32 bytes when station mode is enabled");
    bool psk = stationPassword.size() == 64 && stationPassword.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
    if (!stationPassword.empty() && !psk && (stationPassword.size() < 8 || stationPassword.size() > 63))
        throw std::invalid_argument("Station password must be empty, 8..63 bytes, or a 64-digit hex PSK");
}
