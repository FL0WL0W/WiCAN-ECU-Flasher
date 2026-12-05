#pragma once
#include "ICANService.h"
#include <utility>

class CANServiceShim : public EmbeddedIOServices::ICANService {
public:
    using SendFunction = std::function<void(EmbeddedIOServices::CANIdentifier_t,
        EmbeddedIOServices::CANData_t, uint8_t, EmbeddedIOServices::can_send_completion_callback_t)>;
    explicit CANServiceShim(SendFunction send) : send_(std::move(send)) {}
    void Send(EmbeddedIOServices::CANIdentifier_t identifier, EmbeddedIOServices::CANData_t data,
              uint8_t length, EmbeddedIOServices::can_send_completion_callback_t completion = nullptr) override {
        send_(identifier, data, length, std::move(completion));
    }
private:
    SendFunction send_;
};
