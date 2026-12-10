#include "bam_can_adapter.h"
#include "esp_timer.h"
#include <stdexcept>

using namespace EmbeddedIOServices;

void BamCANAdapter::Send(CANIdentifier_t id, CANData_t data, uint8_t length,
                         can_send_completion_callback_t completion) {
    if (id.CANBusNumber != 0 || id.CANIdentifier > 0x7FF)
        throw std::invalid_argument("BAM adapter requires standard CAN data frames on bus 0");
    id.CANBusNumber = 4; // WiCAN's single-shot flag.
    if (!completion) {
        client_.Send(id, data, length);
        bus_.flush();
        return;
    }

    const auto now = esp_timer_get_time();
    const auto frameNumber = stats_.acked + stats_.failed + stats_.timedOut + 1;
    if (frameNumber > 1) stats_.maxGapUs = std::max(stats_.maxGapUs, uint32_t(now - lastSent_));
    lastSent_ = now;
    const CANServiceManager::Frame frame{id, data, length};
    stats_.last = {};
    client_.sendUsing(frame, [&] { stats_.last = bus_.sendFrameConfirmed(canFrame(frame), 12000); });
    if (stats_.last.status == CANBus::TxStatus::Acked) {
        ++stats_.acked;
        completion();
        return;
    }
    if (stats_.last.status == CANBus::TxStatus::Timeout) ++stats_.timedOut;
    else ++stats_.failed;
    throw std::runtime_error(std::string("CAN TX ") + CANBus::txStatusName(stats_.last.status) +
        " at SBL frame " + std::to_string(frameNumber) + "; not ACK-confirmed");
}

void BamCANAdapter::delay(uint32_t waitMs) {
    if (client_.overflowed()) throw std::runtime_error("CAN client receive queue overflow");
    CANServiceManager::Frame frame{};
    if (!client_.receive(frame)) {
        twai_message_t physical{};
        bus_.receive(physical, waitMs);
        if (!client_.receive(frame)) return;
    }
    if (!frame.identifier.CANBusNumber && frame.identifier.CANIdentifier <= 0x7FF)
        Receive(frame.identifier, frame.data, frame.length);
}

bool BamCANAdapter::waitKernelReady(uint32_t id) {
    bool ready = false;
    const auto callback = RegisterReceiveCallBack({id, 0}, [&](auto, auto data, uint8_t length) {
        if (length >= 2 && data.Data[0] == 1 && data.Data[1] == 0x99) ready = true;
    });
    try {
        const auto deadline = esp_timer_get_time() + 5000000;
        while (!ready && esp_timer_get_time() < deadline) delay(1);
    } catch (...) {
        UnRegisterReceiveCallBack(callback);
        throw;
    }
    UnRegisterReceiveCallBack(callback);
    return ready;
}
