#include "can_service_manager.h"
#include <algorithm>
#include <stdexcept>
using namespace EmbeddedIOServices;

CANServiceManager::CANServiceManager(ICANService &upstream) : upstream_(upstream) {
    callback_ = upstream_.RegisterReceiveCallBack({}, {},
        [this](can_send_callback_t, CANIdentifier_t id, CANData_t data, uint8_t length) {
            distribute(nullptr, {id, data, length});
            Receive(id, data, length);
        });
}
CANServiceManager::~CANServiceManager() { upstream_.UnRegisterReceiveCallBack(callback_); }
std::shared_ptr<CANServiceManager::Client> CANServiceManager::CreateCANService() {
    auto client = std::shared_ptr<Client>(new Client(*this));
    std::lock_guard<std::mutex> lock(mutex_);
    clients_.push_back(client.get());
    return client;
}
CANServiceManager::Client::~Client() {
    std::lock_guard<std::mutex> lock(hub_.mutex_);
    auto &clients = hub_.clients_;
    clients.erase(std::remove(clients.begin(), clients.end(), this), clients.end());
}
void CANServiceManager::distribute(Client *source, const Frame &frame) {
    if (frame.length > 8) return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto *client : clients_) {
        if (client == source || !client->enabled_) continue;
        if (client->queue_.size() == 256) {
            client->overflow_ = true;
            client->queue_.pop_front();
        }
        client->queue_.push_back(frame);
    }
}
void CANServiceManager::send(Client *source, const Frame &frame, can_send_completion_callback_t completion) {
    if (frame.length > 8) throw std::invalid_argument("CAN payload exceeds 8 bytes");
    // Do not hold the queue mutex while calling a driver or completion callback.
    upstream_.Send(frame.identifier, frame.data, frame.length, std::move(completion));
    distribute(source, frame);
}
void CANServiceManager::Send(CANIdentifier_t id, CANData_t data, uint8_t length, can_send_completion_callback_t completion) {
    send(nullptr, {id, data, length}, completion);
}
CANServiceManager::Client::Client(CANServiceManager &hub)
    : CANServiceShim([this](CANIdentifier_t id, CANData_t data, uint8_t length, can_send_completion_callback_t completion) {
        { std::lock_guard<std::mutex> lock(hub_.mutex_);
          if (!enabled_) throw std::runtime_error("CAN client is closed"); }
        hub_.send(this, {id, data, length}, std::move(completion));
      }), hub_(hub) {}
void CANServiceManager::Client::sendUsing(const Frame &frame, const std::function<void()> &transmit) {
    if (frame.length > 8) throw std::invalid_argument("CAN payload exceeds 8 bytes");
    { std::lock_guard<std::mutex> lock(hub_.mutex_);
      if (!enabled_) throw std::runtime_error("CAN client is closed"); }
    transmit();
    hub_.distribute(this, frame);
}
bool CANServiceManager::Client::Ready() {
    { std::lock_guard<std::mutex> lock(hub_.mutex_); if (!enabled_) return false; }
    return hub_.Ready();
}
bool CANServiceManager::Client::receive(Frame &frame) {
    std::lock_guard<std::mutex> lock(hub_.mutex_);
    if (queue_.empty()) return false;
    frame = queue_.front(); queue_.pop_front(); return true;
}
void CANServiceManager::Client::poll() {
    Frame frame;
    // Bound work so a busy bus cannot starve the caller's other work.
    for (unsigned i = 0; i < 256 && receive(frame); ++i)
        Receive(frame.identifier, frame.data, frame.length);
}
void CANServiceManager::Client::clear() {
    std::lock_guard<std::mutex> lock(hub_.mutex_);
    queue_.clear(); overflow_ = false;
}
void CANServiceManager::Client::enable(bool enabled) {
    std::lock_guard<std::mutex> lock(hub_.mutex_);
    enabled_ = enabled; queue_.clear(); overflow_ = false;
}
bool CANServiceManager::Client::overflowed() {
    std::lock_guard<std::mutex> lock(hub_.mutex_);
    bool result = overflow_; overflow_ = false; return result;
}
bool CANServiceManager::hasClients() {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::any_of(clients_.begin(), clients_.end(), [](Client *c) { return c->enabled_; });
}
