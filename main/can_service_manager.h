#pragma once
#include "can_service_shim.h"
#include <deque>
#include <mutex>
#include <memory>
#include <vector>

// The hub treats identifiers (including CANBusNumber) as opaque values.
// Each client drains its own queue on its own task; callbacks never cross tasks.
class CANServiceManager : public EmbeddedIOServices::ICANService {
public:
    struct Frame {
        EmbeddedIOServices::CANIdentifier_t identifier{};
        EmbeddedIOServices::CANData_t data{};
        uint8_t length = 0;
    };
    class Client : public CANServiceShim {
    public:
        ~Client() override;
        bool Ready() override;
        bool receive(Frame &frame);
        void poll();
        void clear();
        // Alternate driver transaction while preserving routing to other clients.
        void sendUsing(const Frame &frame, const std::function<void()> &transmit);
        void enable(bool enabled);
        bool overflowed();
    private:
        friend class CANServiceManager;
        explicit Client(CANServiceManager &hub);
        CANServiceManager &hub_;
        std::deque<Frame> queue_;
        bool enabled_ = true, overflow_ = false;
    };
    explicit CANServiceManager(EmbeddedIOServices::ICANService &upstream);
    ~CANServiceManager() override;
    // Hub must outlive its clients; upstream must outlive the hub.
    std::shared_ptr<Client> CreateCANService();
    void Send(EmbeddedIOServices::CANIdentifier_t identifier,
              EmbeddedIOServices::CANData_t data, uint8_t length,
              EmbeddedIOServices::can_send_completion_callback_t completion = nullptr) override;
    bool Ready() override { return upstream_.Ready(); }
    bool hasClients();
private:
    void send(Client *source, const Frame &frame, EmbeddedIOServices::can_send_completion_callback_t completion);
    void distribute(Client *source, const Frame &frame);
    EmbeddedIOServices::ICANService &upstream_;
    EmbeddedIOServices::can_receive_callback_id_t callback_;
    std::mutex mutex_;
    std::vector<Client *> clients_;
};
