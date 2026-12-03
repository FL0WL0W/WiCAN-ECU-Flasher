# Third-party sources

- ECUService: https://github.com/FL0WL0W/ECUService at
  `5e25bdcad46dbc21d9270b985d2b3f52711f9dd0`, GPL-3.0, fetched by CMake.
- EmbeddedIOServices: https://github.com/FL0WL0W/EmbeddedIOServices at
  `945985f4d9c9a3eb56b349b72c8862256bbdfc4c`, GPL-3.0, fetched by CMake.
- ECUService also fetches sha-2 and tiny-AES-c at its own pinned revisions.
  Their original license files remain in the fetched sources.
- `components/MMROFS` copied from the local ESP32C6-CAN-Expander repository
  (https://github.com/FL0WL0W/ESP32C6-CAN-Expander), revision
  `d53cba6cee0c55696b4c63b22fba36e797cabde3`. Only explicit ESP-IDF/FreeRTOS
  header includes were added. The upstream format specification is retained.
- `partitions.csv` copied unchanged from the local ESPRecovery repository
  (https://github.com/FL0WL0W/ESPRecovery).
- WiCAN OBD/USB GPIO assignments verified against
  https://github.com/meatpiHQ/wican-fw/blob/main/main/hw_config.h .
