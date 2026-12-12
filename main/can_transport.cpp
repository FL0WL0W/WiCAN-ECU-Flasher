#include "can_transport.h"
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <stdexcept>

namespace {
void check(esp_err_t err) {
    if (err != ESP_OK) throw std::runtime_error(esp_err_to_name(err));
}
twai_timing_config_t timing(uint32_t baud) {
    switch (baud) {
    case 10000: return TWAI_TIMING_CONFIG_10KBITS();
    case 20000: return TWAI_TIMING_CONFIG_20KBITS();
    case 25000: return TWAI_TIMING_CONFIG_25KBITS();
    case 50000: return TWAI_TIMING_CONFIG_50KBITS();
    case 100000: return TWAI_TIMING_CONFIG_100KBITS();
    case 125000: return TWAI_TIMING_CONFIG_125KBITS();
    case 200000:
    case 400000: {
        twai_timing_config_t config = TWAI_TIMING_CONFIG_500KBITS();
        config.quanta_resolution_hz = baud * 20;
        config.tseg_1 = 15;
        config.tseg_2 = 4;
        return config;
    }
    case 250000: return TWAI_TIMING_CONFIG_250KBITS();
    case 500000: return TWAI_TIMING_CONFIG_500KBITS();
    case 800000: return TWAI_TIMING_CONFIG_800KBITS();
    case 1000000: return TWAI_TIMING_CONFIG_1MBITS();
    default: throw std::invalid_argument("unsupported CAN baud rate");
    }
}
}
CANBus &can_bus() { static CANBus bus; return bus; }
bool CANBus::supported(uint32_t baud) {
    try { (void)timing(baud); return true; } catch (...) { return false; }
}
void CANBus::stop() {
    std::lock_guard<std::mutex> lock(access_);
    stopImpl();
}
void CANBus::stopImpl() {
    if (!baud_) return;
    // twai_stop also permits BUS_OFF. Uninstall cancels all queued frames.
    (void)twai_stop();
    check(twai_driver_uninstall());
    baud_ = 0;
    if (CONFIG_FLASHER_CAN_STANDBY >= 0)
        check(gpio_set_level(gpio_num_t(CONFIG_FLASHER_CAN_STANDBY), 1));
}
void CANBus::select(uint32_t baud, bool listenOnly) {
    auto t = timing(baud); // validate before touching the current controller
    std::lock_guard<std::mutex> lock(access_);
    twai_status_info_t state{};
    if (baud == baud_ && listenOnly == listenOnly_ && twai_get_status_info(&state) == ESP_OK && state.state == TWAI_STATE_RUNNING) return;
    stopImpl();
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(gpio_num_t(CONFIG_FLASHER_CAN_TX),
                                        gpio_num_t(CONFIG_FLASHER_CAN_RX), TWAI_MODE_NORMAL);
    g.mode = listenOnly ? TWAI_MODE_LISTEN_ONLY : TWAI_MODE_NORMAL;
    g.rx_queue_len = 128;
    g.tx_queue_len = 32;
    g.alerts_enabled = TWAI_ALERT_TX_IDLE | TWAI_ALERT_BUS_OFF | TWAI_ALERT_TX_SUCCESS | TWAI_ALERT_TX_FAILED;
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    check(twai_driver_install(&g, &t, &f));
    auto err = twai_start();
    if (err != ESP_OK) { twai_driver_uninstall(); check(err); }
    baud_ = baud;
    listenOnly_ = listenOnly;
    if (CONFIG_FLASHER_CAN_STANDBY >= 0) {
        auto pin = gpio_num_t(CONFIG_FLASHER_CAN_STANDBY);
        check(gpio_reset_pin(pin));
        check(gpio_set_direction(pin, GPIO_MODE_OUTPUT));
        check(gpio_set_level(pin, 0)); // WiCAN transceiver: low = active
    }
}
void CANBus::clear() {
    twai_message_t frame{};
    // Deliver queued hardware frames to every client before clearing the
    // requesting HTTP endpoint. Never discard another client's traffic.
    for (unsigned i = 0; i < 128 && receive(frame, 0); ++i) {}
}
bool CANBus::Ready() {
    std::lock_guard<std::mutex> lock(access_);
    return baud_ != 0;
}
std::string CANBus::elmStatus() {
    std::lock_guard<std::mutex> lock(access_);
    twai_status_info_t status{};
    if (!baud_) return "T:00 R:00 F:0";
    check(twai_get_status_info(&status));
    char text[48];
    if (status.state == TWAI_STATE_BUS_OFF)
        snprintf(text, sizeof(text), "T:OFF R:%02lX F:%lu", (unsigned long)status.rx_error_counter, (unsigned long)(baud_ / 1000));
    else snprintf(text, sizeof(text), "T:%02lX R:%02lX F:%lu", (unsigned long)status.tx_error_counter,
        (unsigned long)status.rx_error_counter, (unsigned long)(baud_ / 1000));
    return text;
}
void CANBus::Send(EmbeddedIOServices::CANIdentifier_t id, EmbeddedIOServices::CANData_t data,
                  uint8_t length, EmbeddedIOServices::can_send_completion_callback_t completion) {
    CANServiceManager::Frame frame{id, data, length};
    if (length > 8) throw std::invalid_argument("CAN payload exceeds 8 bytes");
    sendFrame(canFrame(frame));
    if (completion) { flush(); completion(); }
}
void CANBus::sendFrame(const twai_message_t &frame) {
    std::lock_guard<std::mutex> lock(access_);
    if (!baud_ || listenOnly_) throw std::runtime_error("CAN channel is closed or listen-only");
    if (frame.data_length_code > 8 || frame.identifier > (frame.extd ? 0x1fffffffU : 0x7ffU))
        throw std::invalid_argument("invalid CAN frame");
    const auto error = twai_transmit(&frame, pdMS_TO_TICKS(250));
    if (error == ESP_ERR_TIMEOUT) {
        twai_status_info_t status{};
        const auto statusError = twai_get_status_info(&status);
        char detail[240];
        snprintf(detail, sizeof(detail),
            "CAN TX queue timed out after 250 ms: baud=%lu ID=0x%lX DLC=%u state=%d queued=%u TEC=%lu REC=%lu status=%s",
            (unsigned long)baud_.load(), (unsigned long)frame.identifier,
            frame.data_length_code, int(status.state), unsigned(status.msgs_to_tx),
            (unsigned long)status.tx_error_counter, (unsigned long)status.rx_error_counter,
            esp_err_to_name(statusError));
        throw std::runtime_error(detail);
    }
    check(error);
}
void CANBus::flush() {
    // Wait once per ISO-TP message/block, using the TX-idle interrupt.
    const int64_t deadline = esp_timer_get_time() + 250000;
    for (;;) {
        std::lock_guard<std::mutex> lock(access_);
        twai_status_info_t status{};
        check(twai_get_status_info(&status));
        if (status.state != TWAI_STATE_RUNNING) throw std::runtime_error("CAN bus off");
        if (!status.msgs_to_tx) break;
        if (esp_timer_get_time() >= deadline) throw std::runtime_error("CAN transmit timeout (no ACK)");
        uint32_t alerts = 0;
        const auto err = twai_read_alerts(&alerts, pdMS_TO_TICKS(250));
        if (err != ESP_OK && err != ESP_ERR_TIMEOUT) check(err);
    }
}
const char *CANBus::txStatusName(TxStatus status) {
    switch (status) {
    case TxStatus::Acked: return "acked";
    case TxStatus::Failed: return "failed";
    case TxStatus::Timeout: return "timeout";
    case TxStatus::BusOff: return "bus-off";
    default: return "not-sent";
    }
}
CANBus::TxResult CANBus::sendFrameConfirmed(const twai_message_t &frame, uint32_t timeoutUs) {
    // Own the hardware from stale-alert drain through completion, so another
    // client cannot have its completion attributed to this frame.
    std::lock_guard<std::mutex> lock(access_);
    if (!baud_ || listenOnly_) throw std::runtime_error("CAN channel is closed or listen-only");
    if (!frame.ss || frame.data_length_code > 8 || frame.identifier > (frame.extd ? 0x1fffffffU : 0x7ffU))
        throw std::invalid_argument("Confirmed CAN send requires a valid single-shot frame");
    twai_status_info_t before{};
    check(twai_get_status_info(&before));
    if (before.state != TWAI_STATE_RUNNING) return {TxStatus::BusOff, before.tx_error_counter, before.rx_error_counter, 0};
    if (before.msgs_to_tx) throw std::runtime_error("CAN TX queue busy before confirmed send");
    uint32_t stale = 0;
    const auto drained = twai_read_alerts(&stale, 0);
    if (drained != ESP_OK && drained != ESP_ERR_TIMEOUT) check(drained);
    check(twai_transmit(&frame, 0));
    const auto deadline = esp_timer_get_time() + timeoutUs;
    uint32_t observed = 0;
    for (;;) {
        uint32_t alerts = 0;
        const auto err = twai_read_alerts(&alerts, 0);
        if (err != ESP_OK && err != ESP_ERR_TIMEOUT) check(err);
        if (err == ESP_OK) observed |= alerts;
        twai_status_info_t status{};
        check(twai_get_status_info(&status));
        TxResult result{TxStatus::NotSent, status.tx_error_counter, status.rx_error_counter,
                        status.bus_error_count - before.bus_error_count};
        if (status.state != TWAI_STATE_RUNNING) result.status = TxStatus::BusOff;
        else if (status.tx_failed_count != before.tx_failed_count || (observed & TWAI_ALERT_TX_FAILED))
            result.status = TxStatus::Failed;
        else if (!status.msgs_to_tx && (observed & TWAI_ALERT_TX_SUCCESS)) result.status = TxStatus::Acked;
        else if (esp_timer_get_time() >= deadline) result.status = TxStatus::Timeout;
        if (result.status != TxStatus::NotSent) return result;
        vTaskDelay(1);
    }
}
bool CANBus::receive(twai_message_t &message, uint32_t waitMs) {
    const auto deadline = esp_timer_get_time() + int64_t(waitMs) * 1000;
    do {
        {
            // Preserve hardware FIFO order when HTTP and the socket task both pump.
            std::lock_guard<std::recursive_mutex> receiveLock(receiveAccess_);
            bool received = false;
            {
                std::lock_guard<std::mutex> lock(access_);
                if (!baud_) return false;
                auto err = twai_receive(&message, 0);
                if (err == ESP_OK) received = message.data_length_code <= 8;
                else if (err != ESP_ERR_TIMEOUT) check(err);
            }
            // Callbacks may transmit a reply; never invoke them under driver locks.
            if (received) {
                EmbeddedIOServices::CANData_t data{};
                memcpy(data.Data, message.data, message.data_length_code);
                Receive(canIdentifier(message), data, message.data_length_code);
                return true;
            }
        }
        if (!waitMs) return false;
        vTaskDelay(1);
    } while (esp_timer_get_time() < deadline);
    return false;
}
bool CANTransport::receive(twai_message_t &message, uint32_t waitMs) {
    if (client_->overflowed()) throw std::runtime_error("CAN client receive queue overflow");
    CANServiceManager::Frame queued{};
    if (client_->receive(queued)) { message = canFrame(queued); return true; }
    twai_message_t physical{};
    // Also pump here for low latency during HTTP transactions and host tests.
    bus_.receive(physical, waitMs);
    if (!client_->receive(queued)) return false;
    message = canFrame(queued); return true;
}
void CANTransport::clearDiagnostics() {
    initialFlowControlTimeout_ = false;
    lastRequestService = lastRequestSubfunction = lastResponseService = negativeResponseCode = 0;
    hasNegativeResponse = false;
}
void CANTransport::deliver(const uint8_t *data, size_t length) {
    if (length) lastResponseService = data[0];
    if (length >= 3 && data[0] == 0x7f && data[1] == lastRequestService) {
        hasNegativeResponse = true;
        negativeResponseCode = data[2];
    }
    Receive(data, length);
}
void CANTransport::reset() {
    incoming_.clear(); expected_ = 0; next_ = 1; receiveDeadline_ = 0;
}
void CANTransport::send(const uint8_t *data, size_t length, bool wait) {
    EmbeddedIOServices::CANData_t payload{};
    std::copy(data, data + length, payload.Data);
    client_->Send({tx_, uint8_t(extended_ ? 1 : 0)}, payload, length);
    if (wait) bus_.flush();
}
void CANTransport::frame(const twai_message_t &m) {
    if (m.rtr || m.extd != extended_ || m.identifier != rx_ || !m.data_length_code) return;
    const auto *d = m.data;
    auto n = m.data_length_code;
    if ((d[0] >> 4) == 0) {
        reset();
        auto length = d[0] & 15;
        if (length && length <= 7 && length + 1 <= n) deliver(d + 1, length);
    } else if ((d[0] >> 4) == 1 && n == 8) {
        reset();
        expected_ = ((d[0] & 15) << 8) | d[1];
        if (expected_ <= 7) { reset(); return; }
        incoming_.reserve(expected_); // Allocate once at the announced ISO-TP length.
        incoming_.assign(d + 2, d + 8);
        receiveDeadline_ = esp_timer_get_time() + 1000000;
        const uint8_t fc[] = {0x30, 0, 0};
        send(fc, sizeof(fc));
    } else if ((d[0] >> 4) == 2 && expected_) {
        if (esp_timer_get_time() > receiveDeadline_ || (d[0] & 15) != next_ || n < 2) { reset(); return; }
        next_ = (next_ + 1) & 15;
        size_t count = std::min(size_t(n - 1), expected_ - incoming_.size());
        incoming_.insert(incoming_.end(), d + 1, d + 1 + count);
        receiveDeadline_ = esp_timer_get_time() + 1000000;
        if (incoming_.size() == expected_) {
            expected_ = 0;
            deliver(incoming_.data(), incoming_.size());
            incoming_.clear();
        }
    }
}
void CANTransport::delayImpl(uint32_t ms) {
    const auto deadline = esp_timer_get_time() + int64_t(ms) * 1000;
    do {
        twai_message_t message{};
        if (receive(message, 1)) frame(message);
    } while (esp_timer_get_time() < deadline);
}
bool CANTransport::recoverInitialFlowControlTimeout() {
    if (!initialFlowControlTimeout_ || failure.empty()) return false;
    initialFlowControlTimeout_ = false;
    failure.clear();
    return true;
}
void CANTransport::sendImpl(const void *data, size_t length) {
    if (!data || !length || length > 4095) throw std::invalid_argument("ISO-TP payload must be 1..4095 bytes");
    auto *bytes = static_cast<const uint8_t *>(data);
    clearDiagnostics();
    lastRequestService = bytes[0];
    lastRequestSubfunction = length > 1 ? bytes[1] : 0;
    uint8_t d[8]{};
    if (length <= 7) {
        d[0] = length;
        memcpy(d + 1, bytes, length);
        send(d, length + 1);
        return;
    }
    d[0] = 0x10 | (length >> 8); d[1] = length;
    memcpy(d + 2, bytes, 6);
    send(d, 8);
    size_t offset = 6;
    uint8_t sequence = 1, blockSize = 0, blockCount = 0;
    uint32_t separationUs = 0;
    bool needFlow = true;
    while (offset < length) {
        if (needFlow) {
            auto deadline = esp_timer_get_time() + 1000000;
            unsigned waits = 0;
            for (;;) {
                if (esp_timer_get_time() >= deadline) {
                    initialFlowControlTimeout_ = offset == 6;
                    throw std::runtime_error("ISO-TP flow control timeout");
                }
                twai_message_t m{};
                if (!receive(m, 1)) continue;
                if (!m.rtr && m.extd == extended_ && m.identifier == rx_ &&
                    m.data_length_code >= 3 && (m.data[0] >> 4) == 3) {
                    auto status = m.data[0] & 15;
                    if (status == 1 && ++waits <= 8) continue;
                    if (status != 0) throw std::runtime_error("ISO-TP flow control rejected");
                    blockSize = m.data[1]; blockCount = 0;
                    const auto st = m.data[2];
                    if (st <= 0x7F) separationUs = st * 1000;
                    else if (st >= 0xF1 && st <= 0xF9) separationUs = (st - 0xF0) * 100;
                    else throw std::runtime_error("invalid ISO-TP STmin");
                    break;
                }
                frame(m);
            }
            needFlow = false;
        }
        const uint32_t separation = std::max(separationUs, minimumSeparationUs);
        if (separation) bus_.flush();
        if (separation >= 1000) vTaskDelay(pdMS_TO_TICKS((separation + 999) / 1000));
        else if (separation) esp_rom_delay_us(separation);
        const size_t count = std::min(size_t(7), length - offset);
        d[0] = 0x20 | sequence;
        memcpy(d + 1, bytes + offset, count);
        // At STmin=0, keep the hardware queue full instead of waiting one RTOS
        // tick after every consecutive frame. Drain at FC boundaries/end only.
        send(d, count + 1, false);
        offset += count; sequence = (sequence + 1) & 15;
        needFlow = blockSize && ++blockCount >= blockSize;
        if (needFlow || offset == length) bus_.flush();
    }
}

// Transport errors must not unwind through ECUService: its response callbacks
// capture stack variables and are unregistered when the method returns normally.
void CANTransport::Send(const void *data, size_t length) {
    if (!failure.empty()) return;
    try { sendImpl(data, length); }
    catch (const std::exception &e) { failure = e.what(); reset(); }
}
void CANTransport::delay(uint32_t ms) {
    if (!failure.empty()) { vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1)); return; }
    try { delayImpl(ms); }
    catch (const std::exception &e) { failure = e.what(); reset(); }
}
