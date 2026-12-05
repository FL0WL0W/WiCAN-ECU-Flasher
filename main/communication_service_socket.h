#pragma once
#include "ICommunicationService.h"
#include <mutex>
#include <string>

// Single TCP stream, polled by its owner. Send only queues bytes and may be
// called from other tasks. Partial writes and backpressure retain byte order.
class CommunicationService_Socket : public EmbeddedIOServices::ICommunicationService {
public:
    explicit CommunicationService_Socket(uint16_t port);
    ~CommunicationService_Socket() override;
    void Send(const void *data, size_t length) override;
    bool Ready() override;
    void poll();
    uint16_t port() const { return port_; }
    std::function<void()> disconnected;
private:
    void disconnect();
    uint16_t port_ = 0;
    int listener_ = -1, client_ = -1;
    std::mutex mutex_;
    std::string pending_;
    bool overflow_ = false;
};
