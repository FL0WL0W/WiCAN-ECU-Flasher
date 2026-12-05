#include "dhcp_client.h"
#include <algorithm>
#include <cstring>
namespace {
uint32_t u32(const uint8_t *p) {return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];}
void put(uint8_t *p,uint32_t n) {p[0]=n>>24;p[1]=n>>16;p[2]=n>>8;p[3]=n;}
bool host(uint32_t ip) {return (ip>>24)>0 && (ip>>24)!=127 && (ip>>24)<224;}
}
const char *DHCPClient::state() const {
    switch(phase) {
    case Discover:return "discovering";case Request:return "requesting";
    case Bound:return "bound";case Renew:return "renewing";case Rebind:return "rebinding";
    case Backoff:return "waiting";default:return "stopped";
    }
}
void DHCPClient::clear() {if(current.address && configure)configure({});current={};}
void DHCPClient::start(uint64_t now,uint32_t transaction) {
    clear();xid=transaction;offer={};attempts=0;phase=Discover;transmit(now);
}
void DHCPClient::stop() {phase=Stopped;clear();}
void DHCPClient::transmit(uint64_t now,uint8_t type) {
    if(!type)type=phase==Discover?1:3;
    Packet packet(240,0);packet[0]=1;packet[1]=1;packet[2]=6;put(packet.data()+4,xid);
    packet[10]=0x80; // BOOTP broadcast flag: no second Wi-Fi association required.
    std::copy(identity.begin(),identity.end(),packet.begin()+28);put(packet.data()+236,0x63825363);
    auto option=[&](uint8_t key,uint32_t value) {packet.push_back(key);packet.push_back(4);auto pos=packet.size();packet.resize(pos+4);put(packet.data()+pos,value);};
    packet.insert(packet.end(),{53,1,type,61,7,1});
    packet.insert(packet.end(),identity.begin(),identity.end());
    if(type!=1) {
        const auto &selected=phase==Request?offer:current;
        // Selecting-style broadcast renewals retain a unique client identity
        // and requested IP while avoiding unicast delivery to its virtual MAC.
        option(50,selected.address);
        if(phase!=Rebind)option(54,selected.server);
    }
    packet.insert(packet.end(),{55,6,1,3,6,51,58,59,255});packet.resize(std::max<size_t>(packet.size(),300),0);
    if(send)send(packet);
    deadline=now+std::min<unsigned>(1u<<std::min(attempts,5u),30u);++attempts;
}
void DHCPClient::poll(uint64_t now) {
    if(phase==Stopped)return;
    if(current.address && current.seconds!=UINT32_MAX) {
        auto age=now-acquired;
        if(age>=current.seconds) {start(now,xid+1);return;}
        if(age>=current.t2 && phase!=Rebind) {phase=Rebind;attempts=0;deadline=now;}
        else if(age>=current.t1 && phase==Bound) {phase=Renew;attempts=0;deadline=now;}
    }
    if(phase==Bound || now<deadline)return;
    if(phase==Backoff || (phase==Request && attempts>=5)) {start(now,xid+1);return;}
    transmit(now);
}
bool DHCPClient::receive(const uint8_t *packet,size_t size,uint64_t now) {
    if(phase==Stopped || size<240 || packet[0]!=2 || packet[1]!=1 || packet[2]!=6 ||
       u32(packet+4)!=xid || memcmp(packet+28,identity.data(),6) || u32(packet+236)!=0x63825363)return false;
    DHCPLease proposed{};proposed.address=u32(packet+16);
    uint8_t type=0;bool ended=false;
    for(size_t pos=240;pos<size;) {
        auto key=packet[pos++];if(key==255){ended=true;break;}if(key==0)continue;
        if(pos==size)return false;
        size_t len=packet[pos++];if(len>size-pos)return false;
        if(key==53) {if(len!=1)return false;type=packet[pos];}
        if(key==1 || key==51 || key==54 || key==58 || key==59) {
            if(len!=4)return false;
            auto value=u32(packet+pos);
            if(key==1)proposed.mask=value;
            if(key==51)proposed.seconds=value;
            if(key==54)proposed.server=value;
            if(key==58)proposed.t1=value;
            if(key==59)proposed.t2=value;
        }
        if(key==3 || key==6) {if(!len || len%4)return false;if(key==3)proposed.gateway=u32(packet+pos);else proposed.dns=u32(packet+pos);}
        pos+=len;
    }
    if(!ended || !host(proposed.server))return false;
    auto selected=phase==Request?offer.server:current.server;
    if((phase==Request || phase==Renew) && selected && proposed.server!=selected)return false;
    if(type==6 && (phase==Request || phase==Renew || phase==Rebind)) {
        clear();phase=Backoff;deadline=now+3;return true;
    }
    if(!host(proposed.address) || !proposed.seconds || !proposed.mask || ((~proposed.mask)&((~proposed.mask)+1)))return false;
    auto inverse=~proposed.mask;
    if(inverse>1 && (!(proposed.address&inverse) || (proposed.address&inverse)==inverse))return false;
    if(proposed.gateway && (!host(proposed.gateway) || (proposed.gateway&proposed.mask)!=(proposed.address&proposed.mask)))proposed.gateway=0;
    if(proposed.dns && !host(proposed.dns))proposed.dns=0;
    if(type==2 && phase==Discover) {offer=proposed;phase=Request;attempts=0;transmit(now);return true;}
    if(type!=5 || (phase!=Request && phase!=Renew && phase!=Rebind))return false;
    if(phase==Request && proposed.address!=offer.address)return false;
    if(!proposed.t1 || proposed.t1>=proposed.seconds)proposed.t1=std::max<uint32_t>(1,proposed.seconds/2);
    if(proposed.t2<=proposed.t1 || proposed.t2>=proposed.seconds)proposed.t2=std::max(proposed.t1,proposed.seconds-proposed.seconds/8);
    current=proposed;acquired=now;phase=Bound;attempts=0;
    if(configure && !configure(current)) {
        transmit(now,4); // DECLINE duplicate addresses before requesting another lease.
        clear();phase=Backoff;deadline=now+10;
    }
    return true;
}
