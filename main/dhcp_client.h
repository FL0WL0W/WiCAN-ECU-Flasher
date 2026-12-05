#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <vector>
struct DHCPLease {
    uint32_t address=0,mask=0,gateway=0,dns=0,server=0,seconds=0,t1=0,t2=0;
};
// Two independent identities share the Wi-Fi link. Broadcast DHCP replies are
// requested because the radio is associated using only the physical STA MAC.
class DHCPClient {
public:
    using Packet=std::vector<uint8_t>;
    std::array<uint8_t,6> identity{};
    std::function<void(const Packet &)> send;
    std::function<bool(const DHCPLease &)> configure;
    void start(uint64_t now,uint32_t transaction);
    void stop();
    void poll(uint64_t now);
    bool receive(const uint8_t *packet,size_t size,uint64_t now);
    const char *state() const;
    const DHCPLease &lease() const {return current;}
private:
    enum Phase {Stopped,Discover,Request,Bound,Renew,Rebind,Backoff} phase=Stopped;
    DHCPLease current{},offer{};
    uint32_t xid=0;
    uint64_t deadline=0,acquired=0;
    unsigned attempts=0;
    void transmit(uint64_t now,uint8_t type=0);
    void clear();
};
