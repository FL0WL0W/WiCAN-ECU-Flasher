#include "slcan_server.h"
#include "slcan_handler.h"
#include "communication_service_socket.h"
#include "can_transport.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdexcept>

namespace {
void serve(void *) {
    try {
        auto &bus = can_bus();
        CommunicationService_Socket socket(3333);
        CommunicationHandler_SLCAN handler(socket, bus.manager.CreateCANService(),
            [&bus](uint32_t baud, bool listenOnly) { bus.select(baud, listenOnly); });
        socket.disconnected = [&handler] { handler.reset(); };
        ESP_LOGI("slcan", "SLCAN listening on TCP port 3333");
        for (;;) {
            socket.poll();
            try {
                twai_message_t message{};
                for (unsigned i = 0; i < 128 && bus.receive(message, 0); ++i) {}
            } catch (const std::exception &e) { ESP_LOGW("slcan", "CAN receive: %s", e.what()); }
            handler.poll();
            vTaskDelay(1);
        }
    } catch (const std::exception &e) { ESP_LOGE("slcan", "SLCAN stopped: %s", e.what()); }
    vTaskDelete(nullptr);
}
}
void start_slcan() {
    if (xTaskCreate(serve, "slcan", 6144, nullptr, 5, nullptr) != pdPASS)
        throw std::runtime_error("cannot start SLCAN task");
}
