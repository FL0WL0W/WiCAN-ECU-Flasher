#pragma once
#include "can_service_manager.h"
#include <map>
#include <string>
#include <vector>

// One ELM terminal session. Receive(), poll(), and reset() belong to one task.
// The manager endpoint queues frames from the other tasks independently.
class CommunicationHandler_ELM327 {
public:
    using Configure = std::function<void(uint32_t, bool)>;
    using Status = std::function<std::string()>;
    CommunicationHandler_ELM327(EmbeddedIOServices::ICommunicationService &transport,
        std::shared_ptr<CANServiceManager::Client> can, Configure configure,
        Status status = {}, std::string identifier = "WICANECU0001");
    ~CommunicationHandler_ELM327();
    void reset();
    void poll();
private:
    struct Assembly { size_t expected = 0, received = 0; uint8_t next = 1, block = 0; };
    void input(const void *data, size_t length);
    void execute(const std::string &command);
    void at(const std::string &command);
    void request(std::string command);
    void startRequest();
    void configure(bool monitor);
    void finish(const std::string &message = "");
    void line(const std::string &text);
    void write(const std::string &text);
    std::string newline() const { return linefeeds_ ? "\r\n" : "\r"; }
    void received(const CANServiceManager::Frame &frame);
    bool accepts(const CANServiceManager::Frame &frame) const;
    void raw(const CANServiceManager::Frame &frame);
    void payload(const uint8_t *data, size_t length, int sequence = -1);
    void send(uint32_t identifier, const std::vector<uint8_t> &data, bool rtr = false);
    void flowControl(uint32_t receivedIdentifier);
    uint32_t flowHeader(uint32_t receivedIdentifier) const;
    uint32_t header() const;
    bool extended() const;
    uint32_t bitrate() const;
    uint32_t timeout() const;
    void completeResponse(bool complete = true);
    void transmitNext();
    EmbeddedIOServices::ICommunicationService &transport_;
    std::shared_ptr<CANServiceManager::Client> can_;
    Configure configure_;
    Status status_;
    std::string identifier_;
    EmbeddedIOServices::communication_receive_callback_id_t callback_;
    std::string input_, previous_;
    bool discard_ = false, interruptLine_ = false;
    bool echo_ = true, linefeeds_ = true, spaces_ = true, headers_ = false, dlc_ = false;
    bool formatting_ = true, flow_ = true, confirm_ = true, responses_ = true;
    bool long_ = false, variable_ = false, silent_ = true;
    bool automatic_ = true, active_ = false, pending_ = false, monitoring_ = false;
    bool customHeader_ = false, customFilter_ = false, filterExtended_ = false;
    uint8_t protocol_ = 6, adaptive_ = 1, timerMultiplier_ = 1, tester_ = 0xf1, priority_ = 0x18;
    uint8_t userOptions_ = 0xe0, userDivisor_ = 4;
    uint32_t txHeader_ = 0x7df, filter_ = 0, mask_ = 0;
    uint32_t timeoutMs_ = 200, learnedTimeoutMs_ = 200;
    int transmitter_ = -1, extendedAddress_ = -1, receiveAddress_ = -1;
    uint8_t fcMode_ = 0;
    bool fcHeaderSet_ = false;
    uint32_t fcHeader_ = 0;
    std::vector<uint8_t> fcData_;
    std::vector<uint8_t> request_;
    std::vector<uint8_t> lastBuffer_;
    std::map<uint32_t, Assembly> assemblies_;
    unsigned expectedResponses_ = 0, receivedFrames_ = 0, searchAttempt_ = 0;
    bool gotResponse_ = false, waitingFlow_ = false;
    size_t txOffset_ = 0;
    uint8_t txSequence_ = 1, txBlockSize_ = 0, txBlockCount_ = 0, txWaits_ = 0;
    uint32_t txPeer_ = 0, separationUs_ = 0;
    int64_t started_ = 0, deadline_ = 0, absoluteDeadline_ = 0, nextTransmit_ = 0;
};
