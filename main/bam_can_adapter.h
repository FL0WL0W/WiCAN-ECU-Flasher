#pragma once
#include "can_transport.h"

// Translate ICANService frames to single-shot TWAI transmissions. Receive
// callbacks run on the HTTP task when the ECU service calls its delay callback.
class BamCANAdapter : public EmbeddedIOServices::ICANService {
public:
    struct TransferStats {
        uint32_t acked = 0, failed = 0, timedOut = 0, maxGapUs = 0;
        CANBus::TxResult last;
    };
    BamCANAdapter(CANBus &bus, CANServiceManager::Client &client) : bus_(bus), client_(client) {}
    void Send(EmbeddedIOServices::CANIdentifier_t id, EmbeddedIOServices::CANData_t data,
              uint8_t length, EmbeddedIOServices::can_send_completion_callback_t completion = nullptr) override;
    bool Ready() override { return client_.Ready(); }
    void delay(uint32_t waitMs);
    bool waitKernelReady(uint32_t id);
    const TransferStats &stats() const { return stats_; }
private:
    CANBus &bus_;
    CANServiceManager::Client &client_;
    TransferStats stats_;
    int64_t lastSent_ = 0;
};
