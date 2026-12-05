#include "elm327_handler.h"
#include "esp_timer.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <stdexcept>
using namespace EmbeddedIOServices;
namespace {
unsigned hex(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    throw std::invalid_argument("hex digit");
}
uint32_t number(const std::string &text) {
    if (text.empty() || text.size() > 8) throw std::invalid_argument("hex length");
    uint32_t result = 0;
    for (char ch : text) result = (result << 4) | hex(ch);
    return result;
}
std::vector<uint8_t> bytes(const std::string &text) {
    if (text.size() % 2) throw std::invalid_argument("odd hex length");
    std::vector<uint8_t> result;
    for (size_t i = 0; i < text.size(); i += 2) result.push_back(number(text.substr(i, 2)));
    return result;
}
std::string hexText(uint32_t value, unsigned digits) {
    char text[16]; snprintf(text, sizeof(text), "%0*lX", int(digits), (unsigned long)value); return text;
}
}
CommunicationHandler_ELM327::CommunicationHandler_ELM327(ICommunicationService &transport,
    std::shared_ptr<CANServiceManager::Client> can, Configure configure, Status status, std::string identifier)
    : transport_(transport), can_(std::move(can)), configure_(std::move(configure)),
      status_(std::move(status)), identifier_(std::move(identifier)) {
    reset();
    callback_ = transport_.RegisterReceiveCallBack([this](ICommunicationService *, const void *data, size_t length) {
        input(data, length); return length;
    });
}
CommunicationHandler_ELM327::~CommunicationHandler_ELM327() { transport_.UnRegisterReceiveCallBack(callback_); }
void CommunicationHandler_ELM327::reset() {
    can_->enable(false);
    input_.clear(); previous_.clear(); request_.clear(); assemblies_.clear(); lastBuffer_.clear(); fcData_.clear();
    echo_ = linefeeds_ = spaces_ = formatting_ = flow_ = confirm_ = responses_ = silent_ = automatic_ = true;
    headers_ = dlc_ = long_ = variable_ = active_ = pending_ = monitoring_ = false;
    customHeader_ = customFilter_ = filterExtended_ = discard_ = interruptLine_ = false;
    protocol_ = 6; adaptive_ = 1; timerMultiplier_ = 1; tester_ = 0xf1; priority_ = 0x18;
    userOptions_ = 0xe0; userDivisor_ = 4;
    txHeader_ = 0x7df; filter_ = mask_ = 0; timeoutMs_ = learnedTimeoutMs_ = 200;
    transmitter_ = extendedAddress_ = receiveAddress_ = -1;
    fcMode_ = 0; fcHeaderSet_ = false; fcHeader_ = 0;
    waitingFlow_ = false; txOffset_ = 0; txPeer_ = 0;
    expectedResponses_ = receivedFrames_ = searchAttempt_ = 0;
    gotResponse_ = false;
}
void CommunicationHandler_ELM327::write(const std::string &text) { transport_.Send(text.data(), text.size()); }
void CommunicationHandler_ELM327::line(const std::string &text) { write(text + newline()); }
void CommunicationHandler_ELM327::finish(const std::string &message) {
    pending_ = monitoring_ = waitingFlow_ = false; txOffset_ = 0; assemblies_.clear();
    if (!message.empty()) line(message);
    write(newline() + ">");
}
void CommunicationHandler_ELM327::input(const void *data, size_t length) {
    const auto *text = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < length; ++i) {
        uint8_t ch = text[i];
        if (ch == '\n' || ch == 0xff || ch == 0xfe) continue;
        if (pending_ || monitoring_) {
            finish("STOPPED"); interruptLine_ = ch != '\r'; input_.clear(); continue;
        }
        if (interruptLine_) { if (ch == '\r') interruptLine_ = false; continue; }
        if (echo_) write(ch == '\r' ? newline() : std::string(1, char(ch)));
        if (ch == '\r') {
            auto command = input_; input_.clear();
            if (discard_) { discard_ = false; finish("?"); continue; }
            if (command.empty()) command = previous_;
            if (command.empty()) { finish(); continue; }
            previous_ = command;
            try { execute(command); }
            catch (const std::invalid_argument &) { finish("?"); }
            catch (const std::exception &) { finish("CAN ERROR"); }
        } else if (ch == '\b' || ch == 0x7f) {
            if (!input_.empty()) input_.pop_back();
        } else if (ch == ' ' || ch == '\t') {
        } else if (!discard_) {
            if (ch < 32 || ch > 126 || input_.size() >= 128) { input_.clear(); discard_ = true; }
            else input_ += char(std::toupper(ch));
        }
    }
}
bool CommunicationHandler_ELM327::extended() const { return protocol_ == 7 || protocol_ == 9 || (protocol_ == 11 && !(userOptions_ & 0x80)); }
uint32_t CommunicationHandler_ELM327::bitrate() const {
    if (protocol_ == 11) return 500000 / userDivisor_;
    return protocol_ == 8 || protocol_ == 9 ? 250000 : 500000;
}
uint32_t CommunicationHandler_ELM327::header() const {
    return customHeader_ ? txHeader_ & (extended() ? 0x1fffffffU : 0x7ffU)
                         : (extended() ? (uint32_t(priority_) << 24) | 0x00db3300 | tester_ : 0x7df);
}
uint32_t CommunicationHandler_ELM327::timeout() const {
    return (adaptive_ ? std::min(timeoutMs_, learnedTimeoutMs_) : timeoutMs_) * timerMultiplier_;
}
void CommunicationHandler_ELM327::configure(bool monitor) {
    configure_(bitrate(), monitor && silent_);
    can_->enable(true);
}
void CommunicationHandler_ELM327::execute(const std::string &command) {
    if (command.rfind("AT", 0) == 0) at(command.substr(2));
    else request(command);
}
void CommunicationHandler_ELM327::at(const std::string &cmd) {
    if (cmd == "Z" || cmd == "WS" || cmd == "D") {
        reset(); finish(cmd == "D" ? "OK" : "ELM327 v2.3"); return;
    }
    if (cmd == "I") { finish("ELM327 v2.3"); return; }
    if (cmd == "@1") { finish("WiCAN ECU Flasher"); return; }
    if (cmd == "@2") { finish(identifier_); return; }
    if (cmd == "IA") { finish(active_ ? "Y" : "N"); return; }
    if (cmd == "DP" || cmd == "DPN") {
        if (cmd == "DPN") finish(std::string(automatic_ ? "A" : "") + hexText(protocol_, 1));
        else if (protocol_ == 11) finish("USER1 (CAN)");
        else finish(std::string(automatic_ ? "AUTO, " : "") + "ISO 15765-4 (CAN " +
                    (extended() ? "29/" : "11/") + std::to_string(bitrate() / 1000) + ")");
        return;
    }
    if (cmd == "PC") { active_ = false; can_->enable(false); finish("OK"); return; }
    if (cmd == "BI") { configure(false); active_ = true; finish("OK"); return; }
    if (cmd == "CS") { if (!status_) throw std::invalid_argument("status unavailable"); finish(status_()); return; }
    if (cmd == "BD") { payload(lastBuffer_.data(), lastBuffer_.size()); finish(); return; }
    if (cmd == "AL" || cmd == "NL") { long_ = cmd == "AL"; finish("OK"); return; }
    if (cmd == "M0") { finish("OK"); return; } // EEPROM persistence is unavailable.
    auto toggle = [&](const char *prefix, bool &setting) {
        std::string base(prefix);
        if (cmd.size() != base.size() + 1 || cmd.compare(0, base.size(), base) != 0 || (cmd.back() != '0' && cmd.back() != '1')) return false;
        setting = cmd.back() == '1'; finish("OK"); return true;
    };
    if (toggle("E", echo_) || toggle("L", linefeeds_) || toggle("S", spaces_) || toggle("H", headers_) ||
        toggle("D", dlc_) || toggle("R", responses_) || toggle("CAF", formatting_) || toggle("CFC", flow_) ||
        toggle("C", confirm_) || toggle("V", variable_) || toggle("CSM", silent_)) return;
    if (cmd.size() == 3 && cmd.rfind("AT", 0) == 0 && cmd[2] >= '0' && cmd[2] <= '2') {
        adaptive_ = cmd[2] - '0'; finish("OK"); return;
    }
    if (cmd == "CTM1" || cmd == "CTM5") { timerMultiplier_ = cmd.back() - '0'; finish("OK"); return; }
    if (cmd.size() == 4 && cmd.rfind("ST", 0) == 0) {
        auto value = number(cmd.substr(2)); timeoutMs_ = value ? value * 4 : 200; learnedTimeoutMs_ = timeoutMs_;
        finish("OK"); return;
    }
    if (cmd.rfind("SP", 0) == 0 || cmd.rfind("TP", 0) == 0) {
        auto arg = cmd.substr(2); bool automatic = false;
        if (arg == "00") arg = "0";
        if (arg.size() == 2 && arg[0] == 'A') { automatic = true; arg.erase(0, 1); }
        if (arg.size() != 1) throw std::invalid_argument("protocol");
        auto value = number(arg);
        if (value != 0 && value != 6 && value != 7 && value != 8 && value != 9 && value != 11) throw std::invalid_argument("unsupported hardware protocol");
        automatic_ = automatic || value == 0; protocol_ = value == 0 ? 6 : value;
        active_ = false; can_->enable(false); finish("OK"); return;
    }
    if (cmd.size() == 6 && cmd.rfind("PB", 0) == 0) {
        auto options = number(cmd.substr(2, 2)), divisor = number(cmd.substr(4, 2));
        // Standard and ISO-TP formats at rates supported by this controller.
        if ((options & 0x18) || (options & 7) > 1 || divisor == 0 ||
            (500000 % divisor) || (500000 / divisor != 10000 && 500000 / divisor != 20000 &&
             500000 / divisor != 25000 && 500000 / divisor != 50000 && 500000 / divisor != 100000 &&
             500000 / divisor != 125000 && 500000 / divisor != 250000 && 500000 / divisor != 500000))
            throw std::invalid_argument("user CAN configuration");
        userOptions_ = options; userDivisor_ = divisor; finish("OK"); return;
    }
    if (cmd.rfind("SH", 0) == 0 || cmd.rfind("FCSH", 0) == 0) {
        bool fc = cmd.rfind("FCSH", 0) == 0;
        auto arg = cmd.substr(fc ? 4 : 2);
        if (arg.size() != 3 && arg.size() != 6 && arg.size() != 8) throw std::invalid_argument("header size");
        auto value = number(arg);
        if (arg.size() == 6) value |= uint32_t(priority_) << 24;
        value &= arg.size() == 3 ? 0x7ff : 0x1fffffff;
        if (fc) { fcHeader_ = value; fcHeaderSet_ = true; }
        else { txHeader_ = value; customHeader_ = true; }
        finish("OK"); return;
    }
    if (cmd.size() == 4 && (cmd.rfind("CP", 0) == 0 || cmd.rfind("TA", 0) == 0)) {
        auto value = number(cmd.substr(2));
        if (cmd[0] == 'C') { priority_ = value & 0x1f; if (customHeader_) txHeader_ = (txHeader_ & 0xffffff) | uint32_t(priority_) << 24; }
        else tester_ = value;
        finish("OK"); return;
    }
    if (cmd == "CEA") { extendedAddress_ = receiveAddress_ = -1; finish("OK"); return; }
    if (cmd.size() == 5 && (cmd.rfind("CEA", 0) == 0 || cmd.rfind("CER", 0) == 0)) {
        auto value = number(cmd.substr(3));
        if (cmd[2] == 'A') extendedAddress_ = value; else receiveAddress_ = value;
        finish("OK"); return;
    }
    if (cmd == "FT") { transmitter_ = -1; finish("OK"); return; }
    if (cmd.size() == 4 && cmd.rfind("FT", 0) == 0) { transmitter_ = number(cmd.substr(2)); finish("OK"); return; }
    if (cmd == "AR" || cmd == "CRA") { customFilter_ = false; filter_ = mask_ = 0; finish("OK"); return; }
    if (cmd.rfind("CRA", 0) == 0) {
        auto arg = cmd.substr(3);
        if (arg.size() != 3 && arg.size() != 8) throw std::invalid_argument("receive ID");
        uint32_t filter = 0, mask = 0;
        for (char ch : arg) { filter <<= 4; mask <<= 4; if (ch != 'X') { filter |= hex(ch); mask |= 15; } }
        filterExtended_ = arg.size() == 8; customFilter_ = true;
        filter_ = filter & (filterExtended_ ? 0x1fffffff : 0x7ff); mask_ = mask & (filterExtended_ ? 0x1fffffff : 0x7ff);
        finish("OK"); return;
    }
    if (cmd.rfind("CF", 0) == 0 || cmd.rfind("CM", 0) == 0) {
        auto arg = cmd.substr(2);
        if (arg.size() != 3 && arg.size() != 8) throw std::invalid_argument("filter size");
        auto value = number(arg); filterExtended_ = arg.size() == 8;
        value &= filterExtended_ ? 0x1fffffff : 0x7ff;
        if (cmd[1] == 'F') filter_ = value; else mask_ = value;
        customFilter_ = true; finish("OK"); return;
    }
    if (cmd.rfind("FCSD", 0) == 0) {
        auto data = bytes(cmd.substr(4));
        if (data.empty() || data.size() > 5) throw std::invalid_argument("flow data");
        fcData_ = std::move(data); finish("OK"); return;
    }
    if (cmd.size() == 5 && cmd.rfind("FCSM", 0) == 0) {
        auto mode = number(cmd.substr(4));
        if (mode != 0 && mode != 1 && mode != 2 && mode != 8 && mode != 9 && mode != 10) throw std::invalid_argument("flow mode");
        if ((mode & 3) == 1 && !fcHeaderSet_) throw std::invalid_argument("flow header missing");
        if ((mode & 3) && fcData_.empty()) throw std::invalid_argument("flow data missing");
        fcMode_ = mode; finish("OK"); return;
    }
    if (cmd == "MA" || (cmd.size() == 4 && (cmd.rfind("MR", 0) == 0 || cmd.rfind("MT", 0) == 0))) {
        if (cmd != "MA") {
            auto value = number(cmd.substr(2));
            auto shift = cmd[1] == 'R' ? 8 : 0;
            filter_ = (filter_ & ~(0xffU << shift)) | value << shift;
            mask_ |= (extended() || shift == 0 ? 0xffU : 7U) << shift;
            customFilter_ = true; filterExtended_ = extended();
        }
        configure(true); monitoring_ = true; return;
    }
    if (cmd == "RTR") {
        configure(false); pending_ = true; started_ = esp_timer_get_time();
        deadline_ = started_ + int64_t(timeout()) * 1000; absoluteDeadline_ = deadline_;
        gotResponse_ = false; receivedFrames_ = expectedResponses_ = 0;
        send(header(), std::vector<uint8_t>(8), true);
        if (!responses_) finish();
        return;
    }
    throw std::invalid_argument("unsupported command");
}
void CommunicationHandler_ELM327::request(std::string command) {
    expectedResponses_ = 0;
    if (command.size() & 1) {
        expectedResponses_ = hex(command.back()); command.pop_back();
        if (!expectedResponses_) throw std::invalid_argument("response count");
    }
    auto data = bytes(command);
    bool format = formatting_ && (protocol_ != 11 || (userOptions_ & 7) == 1);
    if (data.empty() || data.size() > (format && !long_ ? 7U : 8U) || (!format && data.size() + (extendedAddress_ >= 0) > 8))
        throw std::invalid_argument("request length");
    request_ = std::move(data); searchAttempt_ = 0;
    if (automatic_ && !active_) line("SEARCHING...");
    startRequest();
}
void CommunicationHandler_ELM327::startRequest() {
    configure(false);
    assemblies_.clear(); receivedFrames_ = 0; gotResponse_ = false;
    waitingFlow_ = false; txOffset_ = 0; txSequence_ = 1; txWaits_ = 0; txPeer_ = 0;
    started_ = esp_timer_get_time();
    deadline_ = started_ + int64_t(timeout()) * 1000;
    absoluteDeadline_ = started_ + 30000000;
    pending_ = true;
    std::vector<uint8_t> data;
    if (extendedAddress_ >= 0) data.push_back(extendedAddress_);
    bool format = formatting_ && (protocol_ != 11 || (userOptions_ & 7) == 1);
    if (!format) data.insert(data.end(), request_.begin(), request_.end());
    else if (request_.size() <= 7 - data.size()) {
        data.push_back(request_.size()); data.insert(data.end(), request_.begin(), request_.end());
    } else {
        const auto count = 6 - data.size();
        data.push_back(0x10); data.push_back(request_.size());
        data.insert(data.end(), request_.begin(), request_.begin() + count);
        txOffset_ = count; waitingFlow_ = true;
    }
    send(header(), data);
    if (!responses_ && !waitingFlow_) finish();
}
void CommunicationHandler_ELM327::send(uint32_t identifier, const std::vector<uint8_t> &data, bool rtr) {
    if (data.size() > 8) throw std::invalid_argument("CAN frame too long");
    CANData_t payload{}; std::copy(data.begin(), data.end(), payload.Data);
    auto length = data.size();
    if (!variable_ && !(protocol_ == 11 && (userOptions_ & 0x40))) length = 8;
    can_->Send({identifier, uint8_t((extended() ? 1 : 0) | (rtr ? 2 : 0))}, payload, length,
               confirm_ ? can_send_completion_callback_t([] {}) : nullptr);
}
bool CommunicationHandler_ELM327::accepts(const CANServiceManager::Frame &frame) const {
    const auto id = frame.identifier.CANIdentifier;
    bool ext = frame.identifier.CANBusNumber & 1;
    if (transmitter_ >= 0 && (id & 0xff) != uint32_t(transmitter_)) return false;
    if (extendedAddress_ >= 0 && (frame.length == 0 || frame.data.Data[0] != (receiveAddress_ < 0 ? tester_ : receiveAddress_))) return false;
    if (customFilter_) return ext == filterExtended_ && (id & mask_) == (filter_ & mask_);
    if (monitoring_) return true;
    if (!(protocol_ == 11 && (userOptions_ & 0x20)) && ext != extended()) return false;
    if (protocol_ == 11 && (userOptions_ & 7) == 0) return true;
    return ext ? (id & 0x1fffff00) == ((uint32_t(priority_) << 24) | 0x00da0000U | (uint32_t(tester_) << 8))
               : (id & 0x7f8) == 0x7e8;
}
void CommunicationHandler_ELM327::payload(const uint8_t *data, size_t length, int sequence) {
    std::string text;
    if (sequence >= 0) text = hexText(sequence & 15, 1) + ":" + (spaces_ ? " " : "");
    for (size_t i = 0; i < length; ++i) {
        if (i && spaces_) text += ' ';
        text += hexText(data[i], 2);
    }
    line(text);
}
void CommunicationHandler_ELM327::raw(const CANServiceManager::Frame &frame) {
    std::string text;
    if (headers_) {
        bool ext = frame.identifier.CANBusNumber & 1;
        auto id = hexText(frame.identifier.CANIdentifier, ext ? 8 : 3);
        if (ext && spaces_) {
            for (size_t i = 0; i < 8; i += 2) { if (i) text += ' '; text += id.substr(i, 2); }
        } else text = id;
        if (dlc_) { if (spaces_) text += ' '; text += hexText(frame.length, 1); }
        if (spaces_) text += ' ';
    }
    if (frame.identifier.CANBusNumber & 2) text += "RTR";
    else for (size_t i = 0; i < frame.length; ++i) {
        if (i && spaces_) text += ' ';
        text += hexText(frame.data.Data[i], 2);
    }
    line(text);
}
uint32_t CommunicationHandler_ELM327::flowHeader(uint32_t id) const {
    const auto mode = fcMode_ & 3;
    if (mode == 1) return fcHeader_;
    if (mode == 2) return id;
    if (extended()) return (id & 0x1fff0000) | ((id & 0xff) << 8) | tester_;
    return id >= 0x7e8 && id <= 0x7ef ? id - 8 : header();
}
void CommunicationHandler_ELM327::flowControl(uint32_t id) {
    if (!flow_) return;
    std::vector<uint8_t> data;
    if ((fcMode_ & 3) == 0) {
        if (extendedAddress_ >= 0) data.push_back(extendedAddress_);
        data.insert(data.end(), {0x30, 0, 0});
    } else data = fcData_;
    send(flowHeader(id), data);
}
void CommunicationHandler_ELM327::completeResponse(bool complete) {
    ++receivedFrames_; active_ = true; gotResponse_ = true;
    if (adaptive_ && complete) {
        auto elapsedMs = uint32_t(std::max<int64_t>(1, (esp_timer_get_time() - started_) / 1000));
        learnedTimeoutMs_ = std::min(timeoutMs_, std::max<uint32_t>(adaptive_ == 1 ? 20U : 16U,
            elapsedMs * (adaptive_ == 1 ? 2U : 1U) + 10));
    }
    deadline_ = esp_timer_get_time() + int64_t(timeout()) * 1000;
    if (expectedResponses_ && receivedFrames_ >= expectedResponses_) finish();
}
void CommunicationHandler_ELM327::received(const CANServiceManager::Frame &frame) {
    if ((!pending_ && !monitoring_) || !accepts(frame)) return;
    if (monitoring_) { raw(frame); return; }
    if (frame.identifier.CANBusNumber & 2) {
        if (!formatting_) { raw(frame); completeResponse(); }
        return;
    }
    const auto id = frame.identifier.CANIdentifier;
    const auto *data = frame.data.Data;
    const size_t offset = extendedAddress_ >= 0 ? 1 : 0;
    if (frame.length <= offset) return;
    data += offset;
    const auto length = frame.length - offset;
    if (protocol_ == 11 && (userOptions_ & 7) == 0) {
        lastBuffer_.assign(frame.data.Data, frame.data.Data + frame.length);
        raw(frame); completeResponse(); return;
    }
    auto type = data[0] >> 4;
    if (!formatting_ && !(type == 3 && waitingFlow_)) {
        if (type == 1 || (type <= 3 && (fcMode_ & 8))) flowControl(id);
        lastBuffer_.assign(frame.data.Data, frame.data.Data + frame.length);
        raw(frame); completeResponse(); return;
    }
    if (type == 3) {
        if (!waitingFlow_ || length < 3 || (txPeer_ && txPeer_ != id)) return;
        auto status = data[0] & 15;
        if (status == 1 && ++txWaits_ <= 8) { deadline_ = esp_timer_get_time() + int64_t(timeout()) * 1000; return; }
        if (status != 0) { finish("CAN ERROR"); return; }
        if (data[2] <= 0x7f) separationUs_ = uint32_t(data[2]) * 1000;
        else if (data[2] >= 0xf1 && data[2] <= 0xf9) separationUs_ = (data[2] - 0xf0) * 100;
        else { finish("CAN ERROR"); return; }
        txPeer_ = id; txBlockSize_ = data[1]; txBlockCount_ = 0;
        waitingFlow_ = false; nextTransmit_ = esp_timer_get_time() + separationUs_;
        return;
    }
    // Only valid ISO-TP responses extend a diagnostic wait. Broadcasts do not.
    if (type == 0) {
        size_t size = data[0] & 15;
        if (!size || size > length - 1) return;
        if (size >= 3 && data[1] == 0x7f && !request_.empty() && data[2] == request_[0] && data[3] == 0x78) {
            deadline_ = std::min(absoluteDeadline_, esp_timer_get_time() + int64_t(5000000)); return;
        }
        lastBuffer_.assign(frame.data.Data, frame.data.Data + frame.length);
        if (fcMode_ & 8) flowControl(id);
        if (headers_ || !formatting_) raw(frame); else payload(data + 1, size);
        completeResponse();
    } else if (type == 1 && length >= 3) {
        size_t expected = ((data[0] & 15) << 8) | data[1];
        if (expected <= 7 - offset) return;
        if (assemblies_.size() >= 8 && !assemblies_.count(id)) { finish("BUFFER FULL"); return; }
        assemblies_[id] = {expected, length - 2, 1, 0};
        flowControl(id);
        if (headers_ || !formatting_) raw(frame);
        else { line(hexText(expected, 3)); payload(data + 2, length - 2, 0); }
        completeResponse(false);
    } else if (type == 2 && length >= 2) {
        auto found = assemblies_.find(id);
        if (found == assemblies_.end()) return;
        auto &assembly = found->second;
        if ((data[0] & 15) != assembly.next) { finish("CAN ERROR"); return; }
        auto count = std::min(size_t(length - 1), assembly.expected - assembly.received);
        if (headers_ || !formatting_) raw(frame); else payload(data + 1, count, assembly.next);
        assembly.received += count; assembly.next = (assembly.next + 1) & 15;
        if (fcMode_ & 8) flowControl(id);
        else if ((fcMode_ & 3) && fcData_.size() >= offset + 2 && fcData_[offset] == 0x30 && fcData_[offset + 1] &&
                 ++assembly.block >= fcData_[offset + 1] && assembly.received < assembly.expected) {
            flowControl(id); assembly.block = 0;
        }
        deadline_ = esp_timer_get_time() + int64_t(timeout()) * 1000;
        bool complete = assembly.received == assembly.expected;
        if (complete) assemblies_.erase(found);
        completeResponse(complete);
    }
}
void CommunicationHandler_ELM327::transmitNext() {
    if (!txOffset_ || waitingFlow_ || esp_timer_get_time() < nextTransmit_) return;
    std::vector<uint8_t> data;
    if (extendedAddress_ >= 0) data.push_back(extendedAddress_);
    auto count = std::min(7 - data.size(), request_.size() - txOffset_);
    data.push_back(0x20 | txSequence_);
    data.insert(data.end(), request_.begin() + txOffset_, request_.begin() + txOffset_ + count);
    send(header(), data);
    txOffset_ += count; txSequence_ = (txSequence_ + 1) & 15;
    nextTransmit_ = esp_timer_get_time() + separationUs_;
    deadline_ = esp_timer_get_time() + int64_t(timeout()) * 1000;
    if (txOffset_ == request_.size()) {
        txOffset_ = 0;
        if (!responses_) finish();
    } else if (txBlockSize_ && ++txBlockCount_ >= txBlockSize_) waitingFlow_ = true;
}
void CommunicationHandler_ELM327::poll() {
    try {
        if (can_->overflowed() && (pending_ || monitoring_)) { finish("BUFFER FULL"); return; }
        CANServiceManager::Frame frame;
        for (unsigned i = 0; i < 256 && can_->receive(frame); ++i) received(frame);
        if (!pending_) return;
        transmitNext();
        if (!pending_) return;
        const auto now = esp_timer_get_time();
        if (now < deadline_ && now < absoluteDeadline_) return;
        if (waitingFlow_ || txOffset_ || !assemblies_.empty()) { finish("CAN ERROR"); return; }
        if (!gotResponse_ && automatic_ && !active_ && protocol_ != 11 && searchAttempt_ < 3) {
            // Try all four supported OBD CAN variants, beginning with the selected one.
            static constexpr uint8_t next[] = {8, 9, 7, 6};
            protocol_ = next[protocol_ - 6]; ++searchAttempt_; startRequest(); return;
        }
        finish(gotResponse_ ? "" : "NO DATA");
    } catch (const std::exception &) { finish("CAN ERROR"); }
}
