#include "slcan_handler.h"
#include "esp_timer.h"
#include <cstdio>
#include <stdexcept>
using namespace EmbeddedIOServices;
namespace {
int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    throw std::invalid_argument("invalid hex digit");
}
uint32_t number(const std::string &s, size_t offset, size_t length) {
    uint32_t value = 0;
    for (size_t i = 0; i < length; ++i) value = (value << 4) | hex(s.at(offset + i));
    return value;
}
}
CommunicationHandler_SLCAN::CommunicationHandler_SLCAN(ICommunicationService &transport,
    std::shared_ptr<CANServiceManager::Client> can, Configure configure)
    : transport_(transport), can_(std::move(can)), configure_(std::move(configure)) {
    can_->enable(false);
    canCallback_ = can_->RegisterReceiveCallBack({}, {},
        [this](can_send_callback_t, CANIdentifier_t id, CANData_t data, uint8_t length) { received(id, data, length); });
    transportCallback_ = transport_.RegisterReceiveCallBack([this](ICommunicationService *, const void *data, size_t length) {
        auto bytes = static_cast<const char *>(data);
        for (size_t i = 0; i < length; ++i) {
            if (bytes[i] == '\r') {
                if (discard_) reply("\a");
                else {
                    try { command(); }
                    catch (const std::exception &) { reply("\a"); }
                }
                line_.clear(); discard_ = false;
            } else if (bytes[i] == '\n' && line_.empty() && !discard_) {
                // Allow CRLF clients, retaining CR as the protocol delimiter.
            } else if (!discard_) {
                if (line_.size() == 32) { line_.clear(); discard_ = true; }
                else line_ += bytes[i];
            }
        }
        return length;
    });
}
CommunicationHandler_SLCAN::~CommunicationHandler_SLCAN() {
    transport_.UnRegisterReceiveCallBack(transportCallback_);
    can_->UnRegisterReceiveCallBack(canCallback_);
}
void CommunicationHandler_SLCAN::reset() {
    open_ = listenOnly_ = timestamps_ = discard_ = false;
    baud_ = 500000; status_ = 0; line_.clear(); can_->enable(false);
}
void CommunicationHandler_SLCAN::poll() {
    if (can_->overflowed()) status_ |= 0x08;
    can_->poll();
}
void CommunicationHandler_SLCAN::command() {
    if (line_.empty()) { reply("\r"); return; }
    const char op = line_[0];
    if (op == 'S' && line_.size() == 2 && !open_) {
        static constexpr uint32_t rates[] = {10000,20000,50000,100000,125000,250000,500000,800000,1000000};
        const auto index = number(line_, 1, 1);
        if (index >= 9) throw std::invalid_argument("unsupported bitrate");
        baud_ = rates[index]; reply("\r"); return;
    }
    if ((op == 'O' || op == 'L') && line_.size() == 1 && !open_) {
        configure_(baud_, op == 'L');
        can_->enable(true); open_ = true; listenOnly_ = op == 'L';
        timestampStart_ = esp_timer_get_time(); reply("\r"); return;
    }
    if (op == 'C' && line_.size() == 1) {
        open_ = false; can_->enable(false); reply("\r"); return;
    }
    if (op == 'Z' && line_.size() == 2 && !open_ && (line_[1] == '0' || line_[1] == '1')) {
        timestamps_ = line_[1] == '1'; reply("\r"); return;
    }
    if (line_ == "V") { reply("V0101\r"); return; }
    if (line_ == "N") { reply("NWIC1\r"); return; }
    if (line_ == "F") {
        if (can_->overflowed()) status_ |= 0x08;
        char text[5]; snprintf(text, sizeof(text), "F%02X\r", status_);
        reply(text); status_ = 0; return;
    }
    if (op == 't' || op == 'T' || op == 'r' || op == 'R') {
        if (!open_ || listenOnly_) throw std::invalid_argument("channel closed or listen-only");
        bool extended = op == 'T' || op == 'R', rtr = op == 'r' || op == 'R';
        size_t digits = extended ? 8 : 3;
        uint32_t id = number(line_, 1, digits);
        uint32_t length = number(line_, 1 + digits, 1);
        if (id > (extended ? 0x1fffffffU : 0x7ffU) || length > 8 ||
            line_.size() != 2 + digits + (rtr ? 0 : 2 * length))
            throw std::invalid_argument("invalid CAN frame");
        CANData_t data{};
        if (!rtr) for (size_t i = 0; i < length; ++i) data.Data[i] = number(line_, 2 + digits + 2 * i, 2);
        try { can_->Send({id, uint8_t((extended ? 1 : 0) | (rtr ? 2 : 0))}, data, length); }
        catch (...) { status_ |= 0x02; throw; }
        reply(extended ? "Z\r" : "z\r"); return;
    }
    throw std::invalid_argument("unsupported SLCAN command");
}
void CommunicationHandler_SLCAN::received(CANIdentifier_t id, CANData_t data, uint8_t length) {
    if (!open_ || length > 8) return;
    bool extended = id.CANBusNumber & 1, rtr = id.CANBusNumber & 2;
    char text[40];
    size_t count = snprintf(text, sizeof(text), extended ? "%c%08lX%X" : "%c%03lX%X",
        rtr ? (extended ? 'R' : 'r') : (extended ? 'T' : 't'), (unsigned long)id.CANIdentifier, length);
    if (!rtr) for (size_t i = 0; i < length; ++i)
        count += snprintf(text + count, sizeof(text) - count, "%02X", data.Data[i]);
    if (timestamps_) count += snprintf(text + count, sizeof(text) - count, "%04X",
        unsigned((esp_timer_get_time() - timestampStart_) / 1000 % 60000));
    text[count++] = '\r'; transport_.Send(text, count);
}
