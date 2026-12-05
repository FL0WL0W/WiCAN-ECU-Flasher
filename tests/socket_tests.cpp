#include "communication_service_socket.h"
#include "slcan_handler.h"
#include "can_service_shim.h"
#include "lwip/sockets.h"
#include <cassert>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <thread>
#include <iostream>

int64_t esp_timer_get_time() { return 0; }
int connectTo(uint16_t port) {
    int client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); assert(client >= 0);
    sockaddr_in address{};
    address.sin_family = AF_INET; address.sin_port = htons(port); address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(connect(client, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0);
    assert(fcntl(client, F_SETFL, O_NONBLOCK) == 0); return client;
}
std::string read(CommunicationService_Socket &service, int client, size_t count) {
    std::string result;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (result.size() < count && std::chrono::steady_clock::now() < deadline) {
        service.poll();
        char buffer[512]; auto received = recv(client, buffer, sizeof(buffer), 0);
        if (received > 0) result.append(buffer, received);
        std::this_thread::yield();
    }
    assert(result.size() == count); return result;
}
int main() {
    std::signal(SIGPIPE, SIG_IGN);
    CommunicationService_Socket service(0);
    CANServiceShim hardware([](auto, auto, auto, auto completion) { if (completion) completion(); });
    CANServiceManager manager(hardware);
    uint32_t bitrate = 0;
    CommunicationHandler_SLCAN handler(service, manager.CreateCANService(), [&](uint32_t baud, bool) { bitrate = baud; });
    unsigned disconnects = 0;
    service.disconnected = [&] { ++disconnects; handler.reset(); };
    int client = connectTo(service.port()); service.poll(); assert(service.Ready());
    assert(send(client, "S", 1, 0) == 1); service.poll();
    assert(send(client, "5\rO\rV\r", 6, 0) == 6);
    assert(read(service, client, 8) == "\r\rV0101\r" && bitrate == 250000);
    int extra = connectTo(service.port()); service.poll();
    assert(service.Ready()); close(extra);
    assert(send(client, "F\r", 2, 0) == 2);
    assert(read(service, client, 4) == "F00\r");
    // A disconnect discards partial commands and resets open/bitrate state.
    assert(send(client, "t1231", 5, 0) == 5); service.poll(); close(client);
    for (unsigned i = 0; i < 10000 && !disconnects; ++i) { service.poll(); std::this_thread::yield(); }
    assert(disconnects == 1 && !service.Ready());
    client = connectTo(service.port()); service.poll();
    assert(send(client, "O\r", 2, 0) == 2);
    assert(read(service, client, 1) == "\r" && bitrate == 500000);
    std::string tooMuch(16385, 'x'); service.Send(tooMuch.data(), tooMuch.size()); service.poll();
    assert(disconnects == 2 && !service.Ready()); close(client);
    bool rejected = false;
    try { CommunicationService_Socket duplicate(service.port()); }
    catch (const std::exception &) { rejected = true; }
    assert(rejected);
    std::cout << "TCP SLCAN lifecycle tests passed\n";
}
