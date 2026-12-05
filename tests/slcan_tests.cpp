#include "can_service_manager.h"
#include "slcan_handler.h"
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace EmbeddedIOServices;
namespace {
int64_t now = 0;
class Hardware : public CANServiceShim {
public:
    std::vector<CANServiceManager::Frame> sent;
    bool fail = false;
    Hardware() : CANServiceShim([this](CANIdentifier_t id, CANData_t data, uint8_t length, can_send_completion_callback_t done) {
        if (fail) throw std::runtime_error("TX failed");
        sent.push_back({id,data,length});
        if (done) done();
    }) {}
};
class Bytes : public ICommunicationService {
public:
    std::string output;
    void Send(const void *data, size_t length) override { output.append(static_cast<const char *>(data), length); }
    std::string input(const std::string &text) {
        output.clear(); assert(Receive(text.data(), text.size()) == text.size()); return output;
    }
};
void hubTests() {
    Hardware hardware;
    CANServiceManager manager(hardware);
    auto a = manager.CreateCANService(), b = manager.CreateCANService(), c = manager.CreateCANService();
    CANData_t data{{0x12,0x34}};
    CANServiceManager::Frame frame;
    bool complete = false;
    a->Send({0x123,0}, data, 2, [&] { complete = true; });
    assert(complete && hardware.sent.size() == 1 && !a->receive(frame));
    assert(b->receive(frame) && frame.identifier.CANIdentifier == 0x123 && frame.data.Data[1] == 0x34);
    assert(c->receive(frame) && !c->receive(frame));
    b->Send({0x456,1}, data, 2);
    assert(!b->receive(frame) && a->receive(frame) && c->receive(frame));
    hardware.Receive({0x7e8,0}, data, 2);
    assert(a->receive(frame) && b->receive(frame) && c->receive(frame));
    unsigned replies = 0;
    auto callback = b->RegisterReceiveCallBack({0x100,0},
        [&](can_send_callback_t send, CANData_t payload, uint8_t length) { ++replies; send({0x101,0}, payload, length); });
    a->Send({0x100,0}, data, 2); b->poll();
    assert(replies == 1 && hardware.sent.back().identifier.CANIdentifier == 0x101);
    b->UnRegisterReceiveCallBack(callback);
    a->clear(); b->clear(); c->clear();
    hardware.fail = true;
    try { a->Send({0x123,0}, data, 2); assert(false); } catch (const std::runtime_error &) {}
    assert(!b->receive(frame) && !c->receive(frame));
    hardware.fail = false;
    c->enable(false); a->Send({0x123,0}, data, 2); assert(!c->receive(frame));
    b->clear();
    for (unsigned i = 0; i < 300; ++i) a->Send({i,0}, data, 2);
    assert(b->overflowed() && !b->overflowed());
    assert(b->receive(frame) && frame.identifier.CANIdentifier == 44);
    c.reset(); // Detached endpoints are removed from routing.
    a->clear(); b->clear();
    // Producers and consumers run concurrently without sharing callback maps.
    std::thread producer([&] { for (unsigned i = 0; i < 10000; ++i) a->Send({i % 2048,0}, data, 2); });
    for (unsigned i = 0; i < 10000; ++i) b->receive(frame);
    producer.join();
}
void slcanTests() {
    Hardware hardware;
    CANServiceManager manager(hardware);
    auto http = manager.CreateCANService();
    auto slcan = manager.CreateCANService();
    Bytes bytes;
    uint32_t baud = 0; bool listen = false, failConfigure = false;
    {
        CommunicationHandler_SLCAN handler(bytes, slcan, [&](uint32_t rate, bool mode) {
            if (failConfigure) throw std::runtime_error("driver error");
            baud = rate; listen = mode;
        });
        assert(bytes.input("t123100\r") == "\a");
        assert(bytes.input("S") == "");
        assert(bytes.input("6\rO\r") == "\r\r" && baud == 500000 && !listen);
        assert(bytes.input("t1232AB") == "");
        assert(bytes.input("CD\rT000001231EF\r") == "z\rZ\r");
        assert(hardware.sent.size() == 2);
        CANServiceManager::Frame frame;
        assert(http->receive(frame) && frame.identifier.CANIdentifier == 0x123 && frame.data.Data[1] == 0xcd);
        assert(http->receive(frame) && frame.identifier.CANBusNumber == 1); // extended low ID retained
        assert(bytes.input("r1238\rR1FFFFFFF0\r") == "z\rZ\r");
        assert(http->receive(frame) && frame.identifier.CANBusNumber == 2 && frame.length == 8);
        assert(http->receive(frame) && frame.identifier.CANBusNumber == 3);
        for (auto command : {"t8000\r", "T200000000\r", "t1239\r", "t1231GG\r", "t1231AA00\r", "t12\r", "r1231AA\r", "S6\r", "Z1\r", "O\r"})
            assert(bytes.input(command) == "\a");
        assert(bytes.input(std::string(500, 't') + "\rV\r") == "\aV0101\r");
        bytes.output.clear();
        CANData_t data{{0xaa,0xbb}};
        http->Send({0x321,0}, data, 2);
        handler.poll(); assert(bytes.output == "t3212AABB\r");
        bytes.output.clear();
        hardware.Receive({0x123,3}, {}, 8);
        handler.poll(); assert(bytes.output == "R000001238\r");
        hardware.fail = true;
        assert(bytes.input("t1230\rF\rF\r") == "\aF02\rF00\r");
        hardware.fail = false;
        assert(bytes.input("C\rZ1\rS8\rO\r") == "\r\r\r\r" && baud == 1000000);
        now += 60001000;
        bytes.output.clear(); http->Send({0x123,1}, data, 1); handler.poll();
        assert(bytes.output == "T000001231AA0001\r");
        assert(bytes.input("C\rL\r") == "\r\r" && listen);
        assert(bytes.input("t1230\r") == "\a");
        assert(bytes.input("C\rS9\r") == "\r\a");
        failConfigure = true;
        assert(bytes.input("O\r") == "\a");
        failConfigure = false;
        assert(bytes.input("O\r") == "\r");
        bytes.input("t1231"); handler.reset();
        assert(bytes.input("O\r") == "\r" && baud == 500000 && !listen);
        bytes.output.clear(); http->Send({0x321,0}, data, 2); handler.poll();
        assert(bytes.output == "t3212AABB\r");
        for (unsigned i = 0; i < 300; ++i) http->Send({0x123,0}, data, 2);
        assert(bytes.input("F\rF\r") == "F08\rF00\r");
    }
    assert(bytes.Receive("V\r", 2) == 0); // callback unregistered on destruction
}
}
int64_t esp_timer_get_time() { return now; }
int main() { hubTests(); slcanTests(); std::cout << "CAN manager and SLCAN tests passed\n"; }
