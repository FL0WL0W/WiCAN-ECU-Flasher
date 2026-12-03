# WiCAN ECU Flasher

ESP-IDF firmware for the **MeatPi WiCAN OBD/USB (ESP32-C3)**. It exposes every
public operation in the pinned ECUService `IECUService` and `UDS` interfaces over
HTTP, and serves browser assets from MMROFS. No webpack UI is included yet.

## Build

Requires ESP-IDF **5.5.x** (validated with 5.5.2), CMake **3.30+**, Python 3,
Ninja, and Git. The first build needs internet access. ECUService and
EmbeddedIOServices are fetched from GitHub using CMake FetchContent at pinned
commits; no sibling project is required.

```sh
. /path/to/esp-idf/export.sh
idf.py build
# Optional: change WiFi and GPIO settings under "WiCAN ECU Flasher"
idf.py menuconfig
```

Outputs are `build/WiCAN-ECU-Flasher.bin` and `build/storage.bin` (MMROFS).
The default target is ESP32-C3; GPIO defaults are CAN TX **0**, RX **3**, and
transceiver standby **6** (active low), as in MeatPi's WiCAN firmware. WiCAN PRO
uses different hardware and is not the default target.

The access point defaults to **WiCAN-ECU-Flasher**, password **wican-flasher**,
HTTP **http://192.168.4.1**. Existing ESPRecovery NVS keys `wifi_config/ssid`
and `wifi_config/password` override these defaults. On first boot, missing WiFi
keys are saved to NVS; a missing or empty SSID becomes `WiCAN-ECU-Flasher`
(the configurable default). ESPRecovery shares these settings. The API is plain HTTP
without application authentication; access is controlled by the WiFi network.

## ESPRecovery installation and updates

`partitions.csv` is copied unchanged from `../ESPRecovery`:

| Name | Offset | Size | Use |
| --- | --- | --- | --- |
| nvs | 0x9000 | 0x5000 | Shared configuration |
| otadata | 0xE000 | 0x2000 | Boot selection |
| storage | 0x10000 | 0x190000 | MMROFS browser assets |
| factory | 0x1A0000 | 0xD0000 | ESPRecovery |
| ota_0 | 0x270000 | 0x190000 | WiCAN ECU Flasher |

Build/install ESPRecovery **for ESP32-C3**, using that same partition table,
for initial provisioning. A recovery image built for ESP32-C6 cannot run on
WiCAN. Keep ESPRecovery's bootloader installed. For subsequent installations,
join its AP and use its API (or its web interface):

```sh
RECOVERY=http://192.168.4.1
curl --fail-with-body -X POST "$RECOVERY/upload?label=ota_0" \
  --data-binary @build/WiCAN-ECU-Flasher.bin
curl --fail-with-body -X POST "$RECOVERY/upload?label=storage" \
  --data-binary @build/storage.bin
curl --fail-with-body -X POST "$RECOVERY/set_boot" \
  -H 'Content-Type: application/json' -d '{"label":"ota_0"}'
curl --fail-with-body -X POST "$RECOVERY/reset"
```

Alternatively, `idf.py -p PORT app-flash` writes only the flasher application
to `ota_0`; select `ota_0` in recovery afterwards if necessary. CMake retargets
both `app-flash` and the application entry in `flash` to `ota_0`, protecting the
factory app slot. Use `app-flash` on a provisioned unit: full `idf.py flash`
also replaces the bootloader and resets OTA selection. ESP-IDF's generic size
check may warn that this app does not fit `factory`; the additional `ota_0`
size check is the applicable check and fails the build if that slot is exceeded.

To return from the flasher to recovery:

```sh
curl --fail-with-body -X POST http://192.168.4.1/api/recovery
# Compatibility with existing ESPRecovery update scripts:
curl --fail-with-body -X POST http://192.168.4.1/command/resetToOTAUpdater
```

The factory image must already be installed; the endpoint validates it before
selecting it. The restart occurs after sending the response. This layout has
one OTA app slot, so updating the flasher happens while running recovery.

**MMROFS is not SPIFFS**, despite `storage` retaining ESPRecovery's `spiffs`
partition subtype for layout compatibility. Upload the complete MMROFS image
through recovery's raw `/upload?label=storage` endpoint. Do not use recovery's
SPIFFS browser to format or edit that partition.

## Sessions and HTTP conventions

Open allocates a service object; it does **not** call `Connect`. Supported
`type` values are `E38`, `E78`, `E92`, and `GMCAN`. Every session owns its
ECUService, persistent UDS transfer state, ISO-TP transport, baud rate,
**transmit/send CAN ID (`txId`) and receive CAN ID (`rxId`)**. CAN IDs are
ISO-TP normal-addressing arbitration IDs; optional `extended: true` selects
29-bit IDs. Default IDs are TX 0x7E0 / RX 0x7E8, standard 11-bit.

At most **8 sessions** are retained. Opening a ninth destroys the oldest by
creation order (FIFO, regardless of recent use) and reports `evictedInstanceId`.
Closing or eviction frees service and transport state; neither implicitly calls
an ECU reset or the upstream `Disconnect`. All IDs expire on device restart.
An unknown, closed, or evicted ID returns 404.

WiCAN has one physical CAN bus. Requests execute serially on the HTTP task.
Before a service call, the driver switches to that session's baud rate if
needed and uses that session's TX/RX IDs. Different sessions can use the same
IDs. Retaining sessions at different rates does not make the device operate
at multiple rates simultaneously. Opening a session validates/configures its
rate; the next request restores its own session's rate as needed.

Supported baud rates (bits/second): **25000, 50000, 100000, 125000, 250000,
500000, 800000, 1000000**. `IncreaseCommunicationSpeed`,
`DecreaseCommunicationSpeed`, and UDS `LinkControl` invoke upstream protocol
operations; they do not alter the session's requested baud rate. Open a session
at the new rate when a target changes its physical link speed.

All function calls use **POST JSON**. Routes are case-sensitive:

- `POST /api/open`
- `POST /api/close` with `instanceId`
- `GET /api/instances` (oldest first, includes baud/TX/RX IDs and active bus rate)
- `POST /api/instances/{instanceId}/ecu/{FunctionName}`
- `POST /api/instances/{instanceId}/uds/{FunctionName}`

Numbers may be JSON integers or decimal/`"0x..."` strings. Use strings for
64-bit addresses/sizes above JavaScript's exact integer range (2^53−1).
Booleans must be JSON `true`/`false`. Byte buffers are **hex strings**, two
characters per byte, without spaces or a `0x` prefix. `ReadDataByIdentifier`
uses an array of uint16 identifiers; `ReadDataByPeriodicIdentifier` uses a hex
byte string. Write lengths and pointer overload lengths are inferred from the
decoded data; optional IECUService `WriteMemory.length` must match the data.

The body limit is **12288 bytes**; a byte buffer or IECUService memory chunk
is at most **4000 decoded bytes**. ISO-TP messages are limited to 4095 bytes.
Split larger memory images into calls. UDS `RequestDownload`/`RequestUpload`
negotiates the transfer; respect `MaximumBlockLength`, increment the sequence
counter modulo 256, and finish with `RequestTransferExit`. UDS compression,
transfer direction, and maximum block length persist on the session. Requests
are synchronous; clients should allow for target response times and transfer
length. There is no implicit tester-present timer or automatic reconnect.

IECUService replies include `ok` and the original numeric `errorCode`:
0 success, 1 undefined, 2 timeout, 3 bad response, 4 unimplemented, 5 bad key.
`QueryInformation` adds `vin` and lossless `vinHex`; successful `ReadMemory`
adds hex `data`. UDS replies include `ok`, `status`, `negativeResponseCode`,
and hex `payload` (upstream payload excludes the positive response service
byte). `GetFlashBlockMap` adds `blocks` with `id`, `address`, `length`, and
hex `sha256`. The two state getters add `value`.

HTTP statuses: 200 success (201 open), 400 invalid input, 404 unknown
session/function/file, 408 body timeout, 413 oversized body, 422 ECU rejection
or bad response, 501 upstream function undefined/unimplemented, 502 CAN/ISO-TP
transport error, 504 ECU response timeout, 500 device failure. Error replies
include `ok: false` and either protocol status fields or a readable `error`.
A transport failure does not automatically retry a potentially destructive
operation. Some operations return 501 because upstream does not implement them.

## curl examples: open, list, close

These examples require curl and jq. Each command demonstrates a separate
operation; choose operations appropriate for the target ECU rather than running
the entire list as a script.

```sh
BASE=http://192.168.4.1
OPEN=$(curl --fail-with-body -sS -X POST "$BASE/api/open" \
  -H 'Content-Type: application/json' \
  -d '{"type":"E78","baudRate":500000,"txId":"0x7E0","rxId":"0x7E8","extended":false,"responseTimeoutMs":500,"responsePendingTimeoutMs":5000}')
printf '%s\n' "$OPEN"
ID=$(printf '%s' "$OPEN" | jq -er .instanceId)

# A second session may use a different ECU type, baud rate and CAN IDs.
curl --fail-with-body -sS -X POST "$BASE/api/open" \
  -H 'Content-Type: application/json' \
  -d '{"type":"E92","baudRate":250000,"txId":"0x7E1","rxId":"0x7E9"}'
curl --fail-with-body -sS "$BASE/api/instances"

# Helpers used by every example below (each executes a curl request).
ecu() { curl --fail-with-body -sS -X POST "$BASE/api/instances/$ID/ecu/$1" \
  -H 'Content-Type: application/json' -d "$2"; printf '\n'; }
uds() { curl --fail-with-body -sS -X POST "$BASE/api/instances/$ID/uds/$1" \
  -H 'Content-Type: application/json' -d "$2"; printf '\n'; }
```

`responseTimeoutMs` and `responsePendingTimeoutMs` configure UDS only and default
to 500 and 5000 ms (each range 1..60000). These are constructor parameters;
IECUService uses its own upstream timeouts. `extended` defaults to false.

## curl examples: every IECUService function

```sh
ecu Connect '{}'
ecu Disconnect '{}'
ecu SuppressBroadcastMessages '{"suppress":true}'
ecu QueryInformation '{}'
ecu IncreaseCommunicationSpeed '{}'
ecu DecreaseCommunicationSpeed '{}'
ecu UnlockECU '{}'
ecu EnableProgrammingMode '{}'
ecu ReadMemory '{"address":"0x10000","length":16}'
ecu WriteMemory '{"address":"0x10000","data":"01020304","length":4}'
ecu ExecuteMemory '{"address":"0x10000"}'
ecu ResetECU '{}'
```

## curl examples: every UDS function

```sh
uds Request '{"service":62,"payload":"00","expectResponse":true}'
uds DiagnosticSessionControl '{"session":3}'
uds ECUReset '{"resetType":1}'
uds ClearDiagnosticInformation '{}'
uds ReadDTCInformation '{"subFunction":2,"parameters":"ff"}'
uds ReadDataByIdentifier '{"identifiers":[61840]}'
uds ReadMemoryByAddress '{"address":"0x10000","size":16}'
uds ReadScalingDataByIdentifier '{"identifier":61840}'
uds SecurityAccessRequestSeed '{"level":1}'
uds SecurityAccessSendKey '{"level":2,"key":"01020304"}'
uds CommunicationControl '{"controlType":0,"communicationType":3}'
uds Authentication '{"subFunction":0}'
uds ReadDataByPeriodicIdentifier '{"transmissionMode":1,"identifiers":"01"}'
uds DynamicallyDefineDataIdentifier '{"subFunction":1,"definition":"f200f1900111"}'
uds TesterPresent '{}'
uds AccessTimingParameter '{"subFunction":1}'
uds SecuredDataTransmission '{"data":"0102"}'
uds ControlDTCSetting '{"settingType":1}'
uds ResponseOnEvent '{"eventType":0}'
uds LinkControl '{"controlType":1,"parameters":"03"}'
uds WriteDataByIdentifier '{"identifier":61840,"data":"31574943414e303030303030303030303030"}'
uds InputOutputControlByIdentifier '{"identifier":256,"controlParameter":0}'
uds RoutineControl '{"routineType":1,"routineIdentifier":65280}'
uds QueueEraseFlashBlock '{"blockId":0}'
uds RequestDownload '{"address":"0x10000","size":256,"dataFormatIdentifier":0}'
uds RequestUpload '{"address":"0x10000","size":256,"dataFormatIdentifier":0}'
uds TransferData '{"blockSequenceCounter":1,"data":"01020304"}'
uds RequestTransferExit '{}'
uds RequestFileTransfer '{"modeOfOperation":4,"parameters":"0008746573742e62696e"}'
uds WriteMemoryByAddress '{"address":"0x10000","data":"01020304"}'
uds GetFlashBlockMap '{}'
uds UsesLZ4Compression '{}'
uds MaximumBlockLength '{}'
```

The `Request` and `TransferData` pointer/vector overloads share their endpoint;
`payloadLength`/`dataLength` is the decoded byte count. Raw `Request` exposes any
service byte supported by the ECU. `GetFlashBlockMap` and `QueueEraseFlashBlock`
use upstream's custom routines 0xFF00/0xFF01; target support is required.

Optional arguments (all other arguments shown in the examples are required):

| Functions | Optional parameters and defaults |
| --- | --- |
| Request | `payload: ""`, `expectResponse: true` |
| DiagnosticSessionControl, ECUReset, CommunicationControl, Authentication, TesterPresent, ControlDTCSetting, ResponseOnEvent, LinkControl | `suppressPositiveResponse: false` |
| ClearDiagnosticInformation | `dtcGroup: 16777215` |
| ReadDTCInformation, SecurityAccessRequestSeed, Authentication, AccessTimingParameter, LinkControl, RequestTransferExit | `parameters: ""` |
| CommunicationControl | `nodeIdentification: ""` |
| ControlDTCSetting, RoutineControl | `optionRecord: ""` |
| ResponseOnEvent | `eventWindow: ""` |
| InputOutputControlByIdentifier | `controlState: ""` |
| TransferData | `data: ""` (for upload) |
| ReadMemoryByAddress, WriteMemoryByAddress, RequestDownload, RequestUpload | `addressLength: 4`, `sizeLength: 4` (valid range 1..8) |
| RequestDownload, RequestUpload | `dataFormatIdentifier: 16` (0x10 LZ4, with upstream fallback to uncompressed); pass 0 for uncompressed |

Close the selected instance after finishing:

```sh
curl --fail-with-body -sS -X POST "$BASE/api/close" \
  -H 'Content-Type: application/json' -d "{\"instanceId\":\"$ID\"}"
```

## Browser assets

Put the future webpack output into `web/`, preserving paths such as
`web/assets/app.js`. `idf.py build` generates `build/storage.bin`. It can also
be generated independently:

```sh
python3 tools/mkmmrofs.py web build/storage.bin --size 0x190000
curl --fail-with-body http://192.168.4.1/
```

`GET /` serves `index.html`; other paths serve matching MMROFS files. The
handler checks URL decoding and traversal, sets content types, streams files
in bounded chunks, and falls back to a `.gz` asset when accepted by the client.
Updating `storage.bin` replaces the whole browser asset filesystem. The
application mounts `storage` at `/mm`; it never formats it as SPIFFS.

## Verification

```sh
idf.py build
python3 -m unittest discover -s tests -p 'test_*.py' -v
cmake -S tests -B build-host -G Ninja
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

The host tests reuse the pinned sources downloaded into `build/_deps`, plus
ESP-IDF's cJSON. They exercise real HTTP dispatch and ISO-TP with a simulated
TWAI driver: FIFO eviction, failed opens, stale IDs, session baud restoration,
TX/RX IDs, parameter validation, protocol status mapping, persistent transfer
state, segmentation, flow control, block size, STmin, and sequence rollover.
Python checks cover the MMROFS image format, API/curl coverage, partition layout,
and generated flash metadata. Hardware flashing and ECU communication still
require validation on a physical WiCAN and target ECU.

See [THIRD_PARTY.md](THIRD_PARTY.md) for upstream revisions and provenance.
This project is distributed under GPL-3.0; see [LICENSE](LICENSE).
