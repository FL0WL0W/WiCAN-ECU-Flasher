#pragma once
#include "ICommunicationService.h"
#include "driver/twai.h"
#include <vector>
#include <string>

// All methods run on the HTTP server task. No upstream callback map is shared
// with an ISR or another task; polling in ECUService's delay delivers responses.
class CANBus {
public:
    void select(uint32_t baud);
    void stop();
    void clear();
    void send(uint32_t id, bool extended, const uint8_t *data, size_t length, bool wait = true);
    void flush();
    bool receive(twai_message_t &frame, uint32_t waitMs);
    uint32_t baud() const { return baud_; }
    static bool supported(uint32_t baud);
private:
    uint32_t baud_ = 0;
};

class CANTransport : public EmbeddedIOServices::ICommunicationService {
public:
    CANTransport(CANBus &bus, uint32_t rx, uint32_t tx, bool extended)
        : bus_(bus), rx_(rx), tx_(tx), extended_(extended) {}
    void Send(const void *data, size_t length) override;
    void delay(uint32_t ms);
    void reset();
    std::string failure;
    uint32_t minimumSeparationUs = 0;
    uint8_t lastRequestService = 0;
    uint8_t lastRequestSubfunction = 0;
    uint8_t lastResponseService = 0;
    uint8_t negativeResponseCode = 0;
    bool hasNegativeResponse = false;
    void clearDiagnostics();
private:
    void sendImpl(const void *data, size_t length);
    void delayImpl(uint32_t ms);
    void frame(const twai_message_t &message);
    void deliver(const uint8_t *data, size_t length);
    void send(const uint8_t *data, size_t length, bool wait = true);
    CANBus &bus_;
    uint32_t rx_, tx_;
    bool extended_;
    std::vector<uint8_t> incoming_;
    size_t expected_ = 0;
    uint8_t next_ = 1;
    int64_t receiveDeadline_ = 0;
};
