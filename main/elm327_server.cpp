#include "elm327_server.h"
#include "elm327_handler.h"
#include "communication_service_socket.h"
#include "can_transport.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdio>
#include <stdexcept>
namespace {
void serve(void *) {
    try {
        auto &bus = can_bus();
        uint8_t mac[6]; ESP_ERROR_CHECK(esp_efuse_mac_get_default(mac));
        char identifier[13];
        snprintf(identifier, sizeof(identifier), "%02X%02X%02X%02X%02X%02X", mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
        CommunicationService_Socket socket(35000);
        CommunicationHandler_ELM327 handler(socket, bus.manager.CreateCANService(),
            [&bus](uint32_t baud, bool listenOnly) { bus.select(baud, listenOnly); },
            [&bus] { return bus.elmStatus(); }, identifier);
        socket.disconnected = [&handler] { handler.reset(); };
        ESP_LOGI("elm327", "ELM327 listening on TCP port 35000");
        for (;;) {
            socket.poll();
            try {
                twai_message_t frame{};
                for (unsigned i = 0; i < 128 && bus.receive(frame, 0); ++i) {}
            } catch (const std::exception &e) { ESP_LOGW("elm327", "CAN receive: %s", e.what()); }
            handler.poll();
            vTaskDelay(1);
        }
    } catch (const std::exception &e) { ESP_LOGE("elm327", "ELM327 stopped: %s", e.what()); }
    vTaskDelete(nullptr);
}
}
void start_elm327() {
    if (xTaskCreate(serve, "elm327", 8192, nullptr, 5, nullptr) != pdPASS)
        throw std::runtime_error("cannot start ELM327 task");
}
