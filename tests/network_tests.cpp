#include "network_config.h"
#include "queued_communication_service.h"
#include "storage_path.h"
#include <cassert>
#include <iostream>
#include <thread>
int main() {
    NetworkConfig config;config.apSsid="WiCAN";config.apPassword="password";config.validate();
    auto invalid=[](NetworkConfig config) {try{config.validate();assert(false);}catch(const std::invalid_argument &) {}};
    auto bad=config;bad.mode="bogus";invalid(bad);
    bad=config;bad.apPassword="short";invalid(bad);
    bad=config;bad.apSsid=std::string(33,'x');invalid(bad);
    bad=config;bad.mode="station";invalid(bad);
    config.mode="ap_station";config.stationSsid="network";config.stationPassword=std::string(64,'a');config.validate();
    bad=config;bad.stationPassword=std::string(64,'z');invalid(bad);
    config.stationPassword="";config.apPassword="";config.validate();
    bad=config;bad.stationInterfaces[1].defaultGateway=true;invalid(bad);
    auto &first=config.stationInterfaces[0];first.mode="manual";first.ipAddress="10.10.1.20";first.gateway="10.10.1.1";
    auto &second=config.stationInterfaces[1];second.mode="manual";second.ipAddress="172.16.5.20";config.validate();
    bad=config;bad.stationInterfaces[1].ipAddress=first.ipAddress;invalid(bad);
    bad=config;bad.stationInterfaces[1].gateway="172.16.5.1";invalid(bad);
    bad=config;bad.stationInterfaces[0].gateway="172.16.5.1";invalid(bad);
    for(auto ip:{"10.10.1.256","10.10.1","10.10.1.20x","0.0.0.0","127.0.0.1","224.1.2.3","10.10.1.0","10.10.1.255"}) {
        bad=config;bad.stationInterfaces[0].ipAddress=ip;invalid(bad);
    }
    bad=config;bad.stationInterfaces[0].subnetMask="255.0.255.0";invalid(bad);
    config.stationInterfaces[0].defaultGateway=false;config.stationInterfaces[0].gateway="";
    config.stationInterfaces[1].defaultGateway=true;config.stationInterfaces[1].gateway="172.16.5.1";config.validate();
    assert(format_ipv4(parse_ipv4("192.168.4.30"))=="192.168.4.30");
    assert(storage_path("/folder/file%20name.gz")=="/mm/folder/file name.gz");
    for(auto path:{"/../file","/a/./file","/%2e%2e/file","/a%2fb","/a%5cb","/a%00b"}) {
        try{storage_path(path);assert(false);}catch(const std::invalid_argument &) {}
    }
    assert(storage_path("/", "Flasher")=="/mm/Flasher/index.html");
    assert(storage_path("/assets/a.js", "EFIGenie")=="/mm/EFIGenie/assets/a.js");
    for(auto folder:{"Flasher","EFIGenie"}) {
        for(auto path:{"/../Flasher/index.html","/%2e%2e/EFIGenie/index.html","/%2fEFIGenie/index.html"}) {
            try{storage_path(path,folder);assert(false);}catch(const std::invalid_argument &) {}
        }
    }
    QueuedCommunicationService queue;assert(!queue.Ready());queue.reset(true);
    std::string received;
    queue.RegisterReceiveCallBack([&](auto *,const void *data,size_t n){received.append(static_cast<const char *>(data),n);return n;});
    queue.input("a",1);queue.input("bc",2);queue.dispatch();assert(received=="abc");
    queue.Send("abc",3);queue.Send("de",2);
    assert(queue.output(2)=="ab");assert(queue.output(4,true)=="cde");
    queue.Send("later",5);queue.retry("first");assert(queue.output(20,true)=="firstlater");
    queue.Send(std::string(16385,'x').data(),16385);assert(queue.failed() && !queue.Ready());
    queue.reset(true);assert(!queue.failed() && !queue.hasOutput());
    std::thread producer([&]{for(unsigned i=0;i<100;++i)queue.input("x",1);});
    for(unsigned i=0;i<100;++i)queue.dispatch();producer.join();queue.dispatch();queue.dispatch();queue.dispatch();queue.dispatch();
    assert(received.size()==103);queue.reset(false);queue.Send("stale",5);assert(!queue.hasOutput());
    std::cout<<"Network settings, upload paths and transport queues passed\n";
}
