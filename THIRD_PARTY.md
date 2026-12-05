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
- The factory-only `partitions.csv` is local to this project. The MMROFS file
  upload route follows the ESP32C6-CAN-Expander `/upload/<path>` convention;
  this implementation adds staging/rename before replacing a destination.
- WiCAN OBD/USB GPIO assignments verified against
  https://github.com/meatpiHQ/wican-fw/blob/main/main/hw_config.h .
- JavascriptUI: https://github.com/FL0WL0W/JavascriptUI at
  `ea21a32476b09b575b16585b6c560f9dc85942c2`, GPL-3.0, retained as a Git
  submodule in `webapp/vendor/JavascriptUI`.
- `webapp/build/ReleaseAssetPlugin.cjs` is copied from EFIGenieEditor
  (https://github.com/FL0WL0W/EFIGenieEditor). The gzip configuration follows
  that project's CompressionPlugin + Zopfli setup. npm dependency versions
  and integrity values are recorded in `webapp/package-lock.json`.
- The E92 kernel is downloaded at build time from the latest release of
  https://github.com/FL0WL0W/KernelMPC5674F . Its manifest records the version,
  release URL, byte size and SHA-256; GitHub asset digests are verified when supplied.
- The E78 kernel is downloaded at build time from the latest release of
  https://github.com/FL0WL0W/KernelMPC5566 (GPL-3.0). Its generated manifest
  records the version, release URL, size and SHA-256.
- E92 shadow layout: NXP MPC5674F reference manual and NXP's
  [reference manual, section 8.5.2](https://www.nxp.com/docs/pcn_attachments/16708_MPC5674RM_Rev7.pdf#page=298)
  identify the eight-byte serial password at `0x00FFFDD8`. The kernel exposes
  Flash A shadow at `0x00FFC000`, so the password offset is `0x3DD8`.
- The E38 kernel is downloaded at build time from the latest release of
  https://github.com/FL0WL0W/KernelMPC561 (derived from KernelMPC5566, GPL-3.0).
  Its generated `MPC561.json` records the release version, URL, size, SHA-256,
  entry/load address and RAM allocation. The build verifies the downloaded binary
  before emitting browser assets, including GitHub's digest when supplied.
