#pragma once
#include "ICommunicationService.h"
#include "can_service_manager.h"
#include "driver/twai.h"
#include <vector>
#include <string>
#include <mutex>
#include <atomic>
#include <functional>
#include <algorithm>

// TWAI adapter. Driver access/configuration is serialized per operation.
// The pinned ICANService has no frame flags: this single-bus adapter uses
// CANBusNumber bit 0 for extended identifiers, bit 1 for RTR frames,
// and bit 2 for single-shot transmission (no hardware retransmission).
class CANBus : public EmbeddedIOServices::ICANService {
public:
    CANBus() : manager(*this) {}
    CANServiceManager manager;
    void Send(EmbeddedIOServices::CANIdentifier_t id, EmbeddedIOServices::CANData_t data,
              uint8_t length, EmbeddedIOServices::can_send_completion_callback_t completion = nullptr) override;
    bool Ready() override;
    std::string elmStatus();
    void select(uint32_t baud, bool listenOnly = false);
    void stop();
    void clear();
    void sendFrame(const twai_message_t &frame);
    void flush();
    enum class TxStatus { NotSent, Acked, Failed, Timeout, BusOff };
    struct TxResult {
        TxStatus status = TxStatus::NotSent;
        uint32_t txErrors = 0, rxErrors = 0, busErrors = 0;
    };
    static const char *txStatusName(TxStatus status);
    TxResult sendFrameConfirmed(const twai_message_t &frame, uint32_t timeoutUs);
    bool receive(twai_message_t &frame, uint32_t waitMs);
    uint32_t baud() const { return baud_; }
    static bool supported(uint32_t baud);
private:
    void stopImpl();
    std::mutex access_;
    std::recursive_mutex receiveAccess_;
    std::atomic<uint32_t> baud_{0};
    bool listenOnly_ = false;
};

CANBus &can_bus();

class CANTransport : public EmbeddedIOServices::ICommunicationService {
public:
    CANTransport(CANBus &bus, uint32_t rx, uint32_t tx, bool extended)
        : bus_(bus), client_(bus.manager.CreateCANService()), rx_(rx), tx_(tx), extended_(extended) {}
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
    bool recoverInitialFlowControlTimeout();
    void clearFrames() { client_->clear(); }
    CANServiceManager::Client &client() { return *client_; }
private:
    void sendImpl(const void *data, size_t length);
    void delayImpl(uint32_t ms);
    void frame(const twai_message_t &message);
    void deliver(const uint8_t *data, size_t length);
    void send(const uint8_t *data, size_t length, bool wait = true);
    bool receive(twai_message_t &message, uint32_t waitMs);
    CANBus &bus_;
    std::shared_ptr<CANServiceManager::Client> client_;
    uint32_t rx_, tx_;
    bool extended_;
    std::vector<uint8_t> incoming_;
    bool initialFlowControlTimeout_ = false;
    size_t expected_ = 0;
    uint8_t next_ = 1;
    int64_t receiveDeadline_ = 0;
};

inline EmbeddedIOServices::CANIdentifier_t canIdentifier(const twai_message_t &frame) {
    return {frame.identifier, uint8_t((frame.extd ? 1 : 0) | (frame.rtr ? 2 : 0))};
}
inline twai_message_t canFrame(const CANServiceManager::Frame &frame) {
    twai_message_t result{};
    result.identifier = frame.identifier.CANIdentifier;
    result.extd = frame.identifier.CANBusNumber & 1;
    result.rtr = frame.identifier.CANBusNumber & 2;
    result.ss = (frame.identifier.CANBusNumber & 4) != 0;
    result.data_length_code = frame.length;
    std::copy(frame.data.Data, frame.data.Data + frame.length, result.data);
    return result;
}
