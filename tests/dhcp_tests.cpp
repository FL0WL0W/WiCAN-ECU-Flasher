#include "dhcp_client.h"
#include <cassert>
#include <cstring>
#include <iostream>
using Packet=DHCPClient::Packet;
void put(Packet &p,size_t pos,uint32_t n) {p[pos]=n>>24;p[pos+1]=n>>16;p[pos+2]=n>>8;p[pos+3]=n;}
Packet reply(const Packet &request,uint8_t type,uint32_t ip=0xc0a80414,uint32_t server=0xc0a80401) {
    Packet p(240,0);p[0]=2;p[1]=1;p[2]=6;memcpy(p.data()+4,request.data()+4,4);memcpy(p.data()+28,request.data()+28,6);
    put(p,16,ip);put(p,236,0x63825363);p.insert(p.end(),{53,1,type});
    auto option=[&](uint8_t key,uint32_t value) {p.push_back(key);p.push_back(4);auto pos=p.size();p.resize(pos+4);put(p,pos,value);};
    option(1,0xffffff00);option(3,server);option(6,0x08080808);option(54,server);option(51,80);option(58,40);option(59,70);p.push_back(255);return p;
}
int main() {
    DHCPClient first,second;first.identity={0x54,0x32,4,5,6,7};second.identity={0x56,0x32,4,5,6,0x87};
    Packet sent,peer;std::vector<DHCPLease> leases;
    first.send=[&](const Packet &p){sent=p;};second.send=[&](const Packet &p){peer=p;};
    first.configure=[&](const DHCPLease &value){leases.push_back(value);return true;};
    first.start(100,123);second.start(100,456);
    assert(sent[0]==1 && sent[10]==0x80 && !memcmp(sent.data()+28,first.identity.data(),6));
    auto offer=reply(sent,2);
    assert(!second.receive(offer.data(),offer.size(),100));
    auto wrong=offer;wrong[4]^=1;assert(!first.receive(wrong.data(),wrong.size(),100));
    assert(first.receive(offer.data(),offer.size(),100));assert(std::string(first.state())=="requesting");
    auto ack=reply(sent,5);auto malformed=ack;malformed[241]=255;
    assert(!first.receive(malformed.data(),malformed.size(),100));
    auto foreign=reply(sent,5,0xc0a80414,0xc0a80402);assert(!first.receive(foreign.data(),foreign.size(),100));
    auto truncated=ack;truncated.pop_back();assert(!first.receive(truncated.data(),truncated.size(),100));
    assert(first.receive(ack.data(),ack.size(),100));assert(leases.size()==1 && leases[0].address==0xc0a80414);
    first.poll(139);assert(std::string(first.state())=="bound");first.poll(140);assert(std::string(first.state())=="renewing");
    assert(sent[10]==0x80 && sent[12]==0);first.poll(170);assert(std::string(first.state())=="rebinding");
    auto rebound=reply(sent,5,0xc0a80414,0xc0a80402);assert(first.receive(rebound.data(),rebound.size(),171));
    first.poll(251);assert(std::string(first.state())=="discovering" && leases.back().address==0);
    auto next=reply(sent,2);assert(first.receive(next.data(),next.size(),252));
    auto nak=reply(sent,6,0);assert(first.receive(nak.data(),nak.size(),252));assert(std::string(first.state())=="waiting");
    first.poll(255);assert(std::string(first.state())=="discovering");
    // The second client can lease independently while the first retries.
    auto secondOffer=reply(peer,2,0xc0a80415);assert(second.receive(secondOffer.data(),secondOffer.size(),256));
    auto secondAck=reply(peer,5,0xc0a80415);assert(second.receive(secondAck.data(),secondAck.size(),256));
    assert(second.lease().address==0xc0a80415 && !first.lease().address);
    second.stop();assert(std::string(second.state())=="stopped" && second.lease().address==0);
    // A lease that conflicts with the peer/manual address is declined and
    // retried instead of publishing duplicate addresses to the HTTP router.
    first.configure=[](const DHCPLease &value){return !value.address;};
    first.start(300,900);auto duplicateOffer=reply(sent,2);
    assert(first.receive(duplicateOffer.data(),duplicateOffer.size(),300));
    auto duplicateAck=reply(sent,5);assert(first.receive(duplicateAck.data(),duplicateAck.size(),300));
    assert(std::string(first.state())=="waiting" && !first.lease().address && sent[242]==4);
    first.poll(309);assert(std::string(first.state())=="waiting");
    first.poll(310);assert(std::string(first.state())=="discovering");
    std::cout<<"DHCP identities, validation, renewal, rebinding, expiration and NAK passed\n";
}
