#pragma once
#include "esp_err.h"
#include <cstdint>
struct twai_message_t { uint32_t identifier=0; bool extd=false, rtr=false, ss=false; uint8_t data_length_code=0; uint8_t data[8]{}; };
struct twai_timing_config_t { uint32_t baud; uint32_t quanta_resolution_hz = 0; uint8_t tseg_1 = 0, tseg_2 = 0; };
struct twai_filter_config_t {};
struct twai_general_config_t { int mode=0; unsigned rx_queue_len=0, tx_queue_len=0, alerts_enabled=0; };
struct twai_status_info_t { int state=0; unsigned msgs_to_tx=0, tx_error_counter=0, rx_error_counter=0, tx_failed_count=0, bus_error_count=0; };
constexpr int TWAI_STATE_BUS_OFF=2, TWAI_STATE_RUNNING=1, TWAI_MODE_NORMAL=0, TWAI_MODE_LISTEN_ONLY=1;
constexpr unsigned TWAI_ALERT_TX_IDLE=1, TWAI_ALERT_BUS_OFF=2, TWAI_ALERT_TX_SUCCESS=4, TWAI_ALERT_TX_FAILED=8;
#define TWAI_TIMING_CONFIG_10KBITS() {10000}
#define TWAI_TIMING_CONFIG_20KBITS() {20000}
#define TWAI_TIMING_CONFIG_25KBITS() {25000}
#define TWAI_TIMING_CONFIG_50KBITS() {50000}
#define TWAI_TIMING_CONFIG_100KBITS() {100000}
#define TWAI_TIMING_CONFIG_125KBITS() {125000}
#define TWAI_TIMING_CONFIG_250KBITS() {250000}
#define TWAI_TIMING_CONFIG_500KBITS() {500000}
#define TWAI_TIMING_CONFIG_800KBITS() {800000}
#define TWAI_TIMING_CONFIG_1MBITS() {1000000}
#define TWAI_GENERAL_CONFIG_DEFAULT(a,b,c) {}
#define TWAI_FILTER_CONFIG_ACCEPT_ALL() {}
int twai_stop();
int twai_driver_uninstall();
int twai_driver_install(const twai_general_config_t*,const twai_timing_config_t*,const twai_filter_config_t*);
int twai_start();
int twai_get_status_info(twai_status_info_t*);
int twai_clear_receive_queue();
int twai_transmit(const twai_message_t*,unsigned);
int twai_receive(twai_message_t*,unsigned);
int twai_read_alerts(uint32_t*,unsigned);
