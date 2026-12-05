#pragma once
#include "can_service_manager.h"
#include <functional>
#include <string>

// Attach to any byte transport and a manager CAN endpoint. Call poll() on the
// owning task to dispatch its receive callbacks.
class CommunicationHandler_SLCAN {
public:
    using Configure = std::function<void(uint32_t, bool)>;
    CommunicationHandler_SLCAN(EmbeddedIOServices::ICommunicationService &transport,
        std::shared_ptr<CANServiceManager::Client> can, Configure configure);
    ~CommunicationHandler_SLCAN();
    void poll();
    void reset();
private:
    void command();
    void received(EmbeddedIOServices::CANIdentifier_t id, EmbeddedIOServices::CANData_t data, uint8_t length);
    void reply(const std::string &text) { transport_.Send(text.data(), text.size()); }
    EmbeddedIOServices::ICommunicationService &transport_;
    std::shared_ptr<CANServiceManager::Client> can_;
    Configure configure_;
    EmbeddedIOServices::communication_receive_callback_id_t transportCallback_;
    EmbeddedIOServices::can_receive_callback_id_t canCallback_;
    std::string line_;
    bool discard_ = false, open_ = false, listenOnly_ = false, timestamps_ = false;
    uint8_t status_ = 0;
    uint32_t baud_ = 500000;
    int64_t timestampStart_ = 0;
};
