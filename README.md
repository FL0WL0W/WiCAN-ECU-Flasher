# WiCAN ECU Flasher

ESP-IDF firmware for the **MeatPi WiCAN OBD/USB (ESP32-C3)**. It exposes every
public operation in the ECUService `IECUService` and `UDS` interfaces over
HTTP, provides SLCAN on TCP **3333** and ELM327 on TCP **35000**, and serves
a webpack flashing application from MMROFS. The browser UI
uses FL0WL0W/JavascriptUI and bundles the latest released E38, E67, E78, E92, and GPEC2A kernels.


## E78, E92, and GPEC2A bootpin recovery over BAM CAN

For E39/E39A, E78, and E92, select the ECU type and a matching recovery backup, then use
**Read firmware** or **Flash firmware** in **Recovery backups**. Flashing also
requires a full firmware image. **Add recovery backup**
accepts the ECU's 16 hexadecimal digit shadow password (an optional `0x` prefix
is accepted). Password-only entries are identified separately from complete
shadow backups. The list shows entries for the selected ECU type only; download
backups to preserve them outside this browser.

Power-cycle the ECU with its board-specific boot straps set for BAM serial boot
before starting recovery. Use fixed-rate BAM. On MPC5674F, EVTO high during reset selects that mode.
WiCAN does not drive boot pins. Restore the normal boot
straps and power-cycle again after verification. After an echo failure the
ROM protocol position is uncertain; another upload may work without cycling if
the ECU has returned to BAM.

BAM uses standard CAN frames. The ROM receives the shadow password on
`0x11`, the big-endian RAM address and size on `0x12`, and payload bytes on
`0x13`. Each matching echo on `0x01`, `0x02`, or `0x03` releases the
next frame. The ROM starts execution after the last frame. WiCAN waits for
ISO-TP `0x99` at 500 kbit/s before reading the shadow backup or programming
firmware.

### E39/E39A and E78 recovery

For E39/E39A, WiCAN sends a VLE secondary loader to `0x40007000`
at 400 kbit/s. The loader services the watchdog while WiCAN streams the kernel
to `0x40008000`, padded to 44 KiB. The stream begins with the shared VLE-to-Book-E
bridge just below the kernel entry. WiCAN then switches to 500 kbit/s for the
kernel's ready response. API clients open an `E39` session with
`mode: "bam"`, `bamBookE: true`, `baudRate: 400000`, and the shadow password,
then POST the binary kernel to `/api/instances/<id>/sbl/LoadKernel`.

For E78, WiCAN sends a VLE secondary loader to `0x40013000` at
200 kbit/s, then streams the bridge and the kernel linked at `0x40014000`.
The kernel stream is padded to 48 KiB. API clients use the same endpoint
with type `E78` and `baudRate: 200000`. E39/E39A and E78 recovery can
restart BAM at the same rate up to four times after an upload interruption.

### E92 and GPEC2A recovery

The GUI opens a fixed 200 kbit/s recovery session and retries at 100 kbit/s
in a new session if the BAM upload fails. WiCAN downloads the embedded VLE
SBL and streams the Book E bridge and kernel at the successful BAM rate
through a 4 KiB HTTP buffer, advancing after each matching SBL echo. The
bridge switches the SRAM mapping to Book E and starts the kernel at
`0x40010000`.

For GPEC2A, select **GPEC2A** and choose the shadow password in the recovery
panel. Recovery uses **200 kbit/s autobaud**, sending an empty CAN sync frame
before the password. The kernel uses **500 kbit/s** once running.
**Read firmware** downloads the full 4 MiB image.
To recover by flashing, select a full 4 MiB image and click **Flash firmware**.
The password stays in the page for the current selection. GPEC2A uses
`Kernel-GPEC2A.bin` and skips shadow backup storage.

API clients open an `E92` or `GPEC2A` session with `mode: "bam"`,
`bamBookE: true`, `baudRate: 200000`, and the shadow password, then POST
the raw kernel binary for that ECU to
`/api/instances/<id>/sbl/LoadKernel`. For E92 fallback, open a new session with
`baudRate: 100000`. Reuse the successful session for UDS after ready.

ECUService provides the E92 assembly sources and generated payloads. To rebuild
them, run `python3 scripts/build_e92_tiny_sbl.py` from the ECUService checkout,
then publish the resulting commit to ECUService's main branch.

## Read firmware

Select **E78** or **E92**, then click **Read firmware**; no input file is needed.
The app unlocks the ECU, loads the bundled RAM kernel, and reads the entire
firmware from address zero: **3 MiB for E78**, **4 MiB for E92**. Progress shows
bytes received. Once every byte is received and the transfer finishes, the browser
automatically downloads a timestamped `E78-firmware-….bin` or `E92-firmware-….bin`.
An incomplete or failed read does not download a partial file. Known ECC holes
are returned as `FF` by the kernel. Reading does not erase or program flash.
Power-cycle the ECU afterwards to restart its firmware.

## E39 kernel

E39 uses the stock bootloader to load the MPC5566 E39 kernel and supports
reading or flashing a full 3 MiB image. WiCAN saves the shadow block before
flashing. E39 block hashes report the ECC gap as FF. The browser compares and
writes the original image bytes, then masks the gap when verifying the block map.

Webpack downloads `Kernel-E39.bin` from the latest KernelMPC5566 release.

## E67 kernel

Select **E67** to read or flash a 2 MiB image. The build includes the released
`Kernel-E67.bin` and uses ECUService from upstream `main`.

## E38 kernel

Select **E38**, then **Read firmware** to unlock with the existing E38 seed/key
service, load the MPC561 kernel, wait for its `0x99` ready response, and read
**2 MiB of external flash at `0x00000000`–`0x001FFFFF`**. The browser downloads
`E38-firmware-<timestamp>.bin`. To flash, select a full 2 MiB E38 image and
choose **Flash firmware**. The GUI compares all 46 sector hashes, programs only
changed sectors in descending address order, and verifies every sector afterward.
E38 uses external flash without the E78/E92 shadow-block backup step or ECC holes.

The kernel is linked at **`0x00240000`**, with its entry at the same address,
in the board's 128 KiB external RAM. Flash read size and kernel RAM size are
independent. The supplied E38 bootloader configures flash CS0 with
`BR0 = 0x00000109`, `OR0 = 0xFFE00020`, and RAM CS2 with
`BR2 = 0x00240823`, `OR2 = 0xFFFE0000`.
The kernel also permits reads of external RAM and internal RAM; the GUI's E38
read operation requests only the flash range. Unmapped reads return `FF`.
Startup disables USIU-initiated bursts and instruction show cycles. The inherited
40 MHz clock assumption still needs bench verification. Startup disables interrupts;
the kernel polls the internal and ON-device watchdogs every 3 ms.

Webpack downloads `Kernel-E38.bin` from the latest release of
[KernelMPC561](https://github.com/FL0WL0W/KernelMPC561), verifies its size and
SHA-256, and includes it in the shared kernel bundle.
If the linked RAM layout changes, update the download metadata in
`webapp/ECU-Flasher-GUI/webpack.config.cjs` and the E38 RAM fields in `webapp/ECU-Flasher-GUI/src/profiles.js`
together. The client rejects a manifest whose memory layout disagrees with the
selected E38 profile before opening a CAN session.

## SLCAN over TCP

Connect a raw TCP client to **192.168.80.1:3333**. Commands end in carriage
return (`\r`). For example, send `C\rS6\rO\r` to open at 500 kbit/s,
then `t7E020100\r` to transmit a standard CAN frame with ID `0x7E0` and
bytes `01 00`. Received frames stream automatically. The TCP listener accepts
one SLCAN connection at a time; disconnecting resets its partial command,
channel state, timestamps and selected bitrate.

Supported commands follow the [LAWICEL CANUSB protocol](https://www.canusb.com/docs/canusb_manual.pdf):
`S0`–`S8` select 10/20/50/100/125/250/500/800/1000 kbit/s; `O` opens normally,
`L` opens listen-only, and `C` closes this client's channel. `t`/`T` send
standard/extended data frames; `r`/`R` send remote frames. Setup commands reply
with CR, transmissions with `z`/`Z` plus CR, and invalid/unsupported commands
with BEL. `Z0`/`Z1` disable/enable received-frame timestamps (milliseconds,
wrapping at 60000). `V`/`N` return the protocol implementation version and
adapter identifier. `F` returns and clears software TX failure/receive queue
overflow flags. Custom register timings, acceptance filters and EEPROM commands
are unsupported and return BEL. Configuration is not persisted.

HTTP, SLCAN and ELM327 share a `CANServiceManager` over the physical TWAI `ICANService`.
Every HTTP instance and each protocol handler have independent receive queues.
Hardware receives go to all clients. A client's transmit goes to the hardware
and appears as a receive to every **other** client, so SLCAN can observe flasher
transmissions and inject frames that the flasher receives. Routing does not
send a second copy of a hardware receive back onto the physical bus.
HTTP and SLCAN run concurrently, including during flash streams. The latest
bitrate/mode setting takes effect without conflict checks; HTTP restores its
instance's bitrate/normal mode before each operation. Closing SLCAN only closes
its endpoint and leaves the shared controller available for other clients.

For another protocol handler, call `can_bus().manager.CreateCANService()` to
create a new `ICANService` endpoint. It uses `CANServiceShim` to route `Send`
through the manager. Register normal `ICANService` receive callbacks and call
its `poll()` on the handler's task, or drain raw frames with `receive()`.
Keep the endpoint alive for the handler's lifetime; the manager and physical
service must outlive it. There is no fixed client count. Each client has a
256-frame receive queue; overflow drops the oldest frame and is reported by
`overflowed()`. ISO-TP treats an active receive overflow as a transport error;
SLCAN reports it through `F`. A TCP reader exceeding the 16 KiB output queue is
disconnected. The pinned CAN interface lacks frame flags, so the local TWAI
adapter encodes extended/RTR in `CANBusNumber` bits 0/1; the manager passes
identifiers through unchanged. ELM327 uses another endpoint without adding routing cases to the manager.

## ELM327 over TCP

Connect an ELM-compatible WiFi scanner to **192.168.80.1:35000**. The handler
identifies as `ELM327 v2.3`; `AT@1` identifies the WiCAN implementation and
`AT@2` returns its MAC-based adapter identifier. It implements the CAN subset
of the [ELM327 v2.3 command interface](https://www.elmelectronics.com/wp-content/uploads/2020/05/ELM327DSL.pdf).
Commands end in CR and responses end in `>`. For a basic scan, send each of
these commands after receiving the previous prompt:

```text
ATZ
ATE0
ATL0
ATSP6
0100
```

For an E38 OS-ID query, follow with `ATSH7E0` and `1AC9`. `ATMA` monitors
traffic until any terminal character stops it. `ATCSM0` enables CAN ACKs while
monitoring; the default `ATCSM1` uses listen-only mode. HTTP and SLCAN traffic
appears in the monitor through the CAN manager.

The implemented command groups are:

| Purpose | Commands |
| --- | --- |
| Terminal | `Z`, `WS`, `D`, `I`, `@1`, `@2`, `E0/1`, `L0/1`, `S0/1`, `H0/1`, `D0/1`; empty CR repeats the previous command |
| CAN protocols | `SP`/`TP` with `0`, `6`–`9`, `B` or `A6`–`A9`; `DP`, `DPN`, `BI`, `PC`, `IA`, `PB` |
| Requests | Hex bytes, optional response-count digit; `AL`, `NL`, `R0/1`, `C0/1`, `CAF0/1`, `V0/1`, `RTR` |
| Addressing and filters | `SH`, `CP`, `TA`, `CRA` (including `X` wildcards), `AR`, `CF`, `CM`, `FT`, `CEA`, `CER` |
| Flow control | `CFC0/1`, `FCSH`, `FCSD`, `FCSM` modes `0`, `1`, `2`, `8`, `9`, `A` |
| Timing and monitoring | `ST`, `AT0/1/2`, `CTM1/5`, `MA`, `MR`, `MT`, `CS`, `BD` |

The table omits the `AT` prefix. Automatic discovery tries the four supported
OBD CAN variants; it does not probe non-CAN protocols. Protocol B supports raw
CAN or ISO-TP at controller-supported divisor rates. Diagnostic requests accept
up to seven payload bytes, or eight with `ATAL`; `CAF0` accepts eight raw CAN
bytes. ISO-TP receives handle up to eight interleaved ECU responses, sequence
checking, automatic/custom flow control and response-pending timeouts, including
extended addressing. Headers-on output retains raw PCI/padding; headers-off
formatted output strips single-frame padding and numbers multi-frame lines.
The optional response count counts received CAN frames, so it must cover the
whole response. `BD` displays the last received CAN buffer.

Settings are per connection and reset on disconnect. `M0` is accepted because
persistent protocol storage is disabled. EEPROM/programmable-parameter writes,
voltage measurement/calibration, UART configuration, non-CAN protocols and
J1939 are unavailable and return `?`. No voltage or ECU responses are simulated.
The listener accepts one ELM connection independently of the SLCAN connection.
Bitrate/mode changes use the same last-setting-wins behavior as the other clients.

## Build

CMake FetchContent tracks ECUService’s upstream `main` branch and downloads it into
`build/_deps/ecuservice-src` with the default build directory.

Requires ESP-IDF **5.5.x** (validated with 5.5.2), CMake **3.30+**, Python 3,
Ninja, Git, and **Node.js 22+ / npm**. The web build downloads the latest kernel releases for kernels without local
path overrides. ECUService is fetched from GitHub’s `main` branch and
EmbeddedIOServices is fetched at a pinned commit; no sibling project is required.

```sh
git submodule update --init --recursive
npm --prefix webapp ci
. /path/to/esp-idf/export.sh
idf.py build
# Optional: change WiFi and GPIO settings under "WiCAN ECU Flasher"
idf.py menuconfig
```

Set a kernel's environment variable to an absolute path to use a local binary.
With all six set, webpack makes no GitHub release requests.

| Environment variable | Binary |
| --- | --- |
| `E38_KERNEL_PATH` | `Kernel-E38.bin` |
| `E39_KERNEL_PATH` | `Kernel-E39.bin` |
| `E67_KERNEL_PATH` | `Kernel-E67.bin` |
| `E78_KERNEL_PATH` | `Kernel-E78.bin` |
| `E92_KERNEL_PATH` | `Kernel-E92.bin` |
| `GPEC2A_KERNEL_PATH` | `Kernel-GPEC2A.bin` |

Outputs are `build/WiCAN-ECU-Flasher.bin` and `build/storage.bin` (MMROFS).
The default build runs webpack, checks the latest release asset sizes/digests,
gzips every emitted file, and packs `webapp/distGZ` into `Flasher/` in MMROFS.
The secondary site assets are packed into `EFIGenie/`; override their source
directory with `-DFLASHER_EFIGENIE_ASSETS=/path/to/site` when building. For an
API-only build with the placeholder page, use `idf.py -DFLASHER_BUILD_WEBAPP=OFF build`.
The default target is ESP32-C3; GPIO defaults are CAN TX **0**, RX **3**, and
transceiver standby **6** (active low), as in MeatPi's WiCAN firmware. WiCAN PRO
uses different hardware and is not the default target.

The access point defaults to **WiCAN-ECU-Flasher**, password **wican-flasher**,
HTTP **http://192.168.80.1**. The default AP password is **wican-flasher**.
Existing NVS access-point credentials are retained during migration.

### Checking for a running programming kernel

Before a stock or BAM kernel upload, the browser calls
`POST /api/instances/<id>/ecu/ProbeKernel` with an empty JSON object.
WiCAN sends the read-only UDS request `22 F1 A0` at 500 kbit/s. It reports
`running: true` and keeps the session at that rate only after receiving
the exact response `62 F1 A0 4D 50 4B 01`. A missing or different
response leaves the upload path available at the session's original
rate. Older kernels without this DID will need to be loaded as before.

A resident bootloader may start its kernel directly after programming
session request `10 02`. WiCAN recognizes the kernel's one-byte `99`
announcement during `EnableProgrammingMode` and skips the RAM upload.
The browser also probes again after the transition to catch a kernel
whose announcement arrived outside that request.

WiCAN uses `UDS::ProbeKernel()` from ECUService. To test local ECUService
changes, configure with
`-DFETCHCONTENT_SOURCE_DIR_ECUSERVICE=/path/to/ECUService`.

## Wi-Fi settings and files

Open **Device settings** in the browser to configure access-point, station-only,
or simultaneous AP/station mode. Passwords are write-only through the API;
leaving a password blank preserves it, and the open-network checkbox explicitly
clears it. Save settings, then select **Restart device** to apply them. In station mode, Flasher and EFIGenie each have their own DHCP lease or manual
IPv4 address. Open the address belonging to the site you want.
The AP has two addresses on the same interface:

| Address | HTTP site | MMROFS folder |
| --- | --- | --- |
| `192.168.80.1` | ECU Flasher, including ECU API | `Flasher/` |
| `192.168.80.2` | EFIGenie, without ECU API | `EFIGenie/` |

Both HTTP servers use port 80 and support `/ws/slcan` and `/ws/isotp`.
TCP SLCAN (3333) and ELM327 (35000) accept connections through either address;
each TCP service still supports one connected client at a time.
In station or AP/station mode, the Flasher station address serves Flasher and
the EFIGenie station address serves EFIGenie. AP/station mode keeps both AP
addresses available as well. Site selection uses the socket destination address,
including DHCP address changes; it does not depend on the HTTP Host header.
Listener addresses select the site; the HTTP Host header does not change it.

DHCP leases use `192.168.80.100`–`192.168.80.199` with a `/24` mask, reserving
both server addresses. The AP does not advertise DHCP router or DNS options,
so it does not install a default route or replace the phone's DNS settings.
There is no DNS/captive-portal server or Internet forwarding.

`GET /api/wifi` returns saved settings and current station status, without
passwords. `POST /api/wifi` updates any of `mode` (`ap`, `station`, `ap_station`),
`apSsid`, `apPassword`, `stationSsid`, `stationPassword`, and `stationInterfaces`. Omitted fields are
preserved. `POST /api/restart` restarts the device after replying.

Station address settings live in `stationInterfaces.flasher` and
`stationInterfaces.efigenie`. Each contains `mode` (`dhcp` or `manual`),
`ipAddress`, `subnetMask`, `gateway`, `dns`, and `defaultGateway` (boolean).
Both interfaces default to DHCP; Flasher initially owns the default gateway.
Choose Flasher, EFIGenie, or neither in the GUI's **Default gateway interface**
selector. The API rejects configurations enabling both gateways. The other
interface ignores the router supplied by DHCP and has no installed gateway.
DNS uses the selected interface's resolver. Manual gateways must belong to their
interface's subnet; the two interfaces may use different subnets on the same
Wi-Fi network. Both subnets use the same wireless link.

For example, this configures two manual subnets and one default gateway:

```json
{
  "stationInterfaces": {
    "flasher": {
      "mode": "manual", "ipAddress": "192.168.1.20",
      "subnetMask": "255.255.255.0", "gateway": "192.168.1.1",
      "dns": "192.168.1.1", "defaultGateway": true
    },
    "efigenie": {
      "mode": "manual", "ipAddress": "172.20.7.20",
      "subnetMask": "255.255.255.0", "gateway": "",
      "dns": "", "defaultGateway": false
    }
  }
}
```

Send this object to `POST /api/wifi`, then restart. Omitted interface settings
are preserved. `GET /api/wifi` includes each interface's `current` address,
mask, installed gateway, DNS and DHCP state, plus `stationIp` (Flasher) and
`secondaryStationIp` (EFIGenie). The GUI displays these values and provides a
refresh button. The two DHCP identities are stable across restarts and request
broadcast replies over the single Wi-Fi station association. Lease renewal,
rebinding, NAK recovery, expiration and duplicate lease rejection are handled
independently for each client. No second Wi-Fi association or IP offset from
the first lease is used.

The **Device files** form uploads files to the current site's MMROFS folder,
including `.gz` assets. Each server's `/api/files` lists only that site's files,
with paths relative to its folder. Identical paths on the two sites are independent.
The default EFIGenie page includes a file uploader; upload its replacement
`index.html` and assets through `http://192.168.80.2/upload/<path>`.
The shared device Wi-Fi/restart endpoints are available on both servers; ECU
instance and operation endpoints return 404 on EFIGenie. The HTTP endpoint matches the Expander's `/upload/<path>` convention:

```sh
curl --fail-with-body -X POST http://192.168.80.1/upload/kernels/bundle.bin.gz \
  -H 'Content-Type: application/octet-stream' --data-binary @bundle.bin.gz
```

Files must be nonempty and no larger than 1 MiB. Uploads stream through a 4 KiB
buffer into a staging file, then replace the destination with MMROFS rename.
A failed or incomplete upload leaves the prior destination intact; committing
needs free space for staging and rename. `GET /api/files` lists paths and sizes.
Plain uploaded files are served directly; precompressed assets retain `.gz`
filenames and are served with content encoding when requested with gzip support.

Hardware validation covers both AP addresses serving different pages, scoped
uploads/listings (including identical filenames), traversal rejection and 404s
for ECU APIs on the secondary server. Both TCP protocols and both WebSocket
bridges were exercised through each address with the connected E38. Repeated
DHCP reconnects, 100 concurrent HTTP requests, station-only mode and AP/station
mode also passed. Dual-station bench tests also covered both DHCP leases, moving
gateway ownership to EFIGenie, manual addresses on different subnets, mixed
DHCP/manual mode, ECU API isolation and real E38 ISO-TP through both station
addresses. DHCP router and DNS options remain absent on the device AP.

## Factory-only flash layout

| Name | Offset | Size | Use |
| --- | --- | --- | --- |
| nvs | 0x9000 | 0x5000 | Wi-Fi configuration |
| factory | 0x10000 | 0x180000 | Single 1.5 MiB application |
| storage | 0x190000 | 0x270000 | 2.4375 MiB MMROFS |

The application has no OTA or recovery firmware. MMROFS gains **896 KiB**
compared with the prior layout. Normal `idf.py -p PORT flash` writes the
bootloader, partition table, application and filesystem image. Migrating from
the previous partition table requires this full USB flash; `app-flash` alone
cannot migrate the layout. Subsequent application-only updates may use
`idf.py -p PORT app-flash`. There is no HTTP application-firmware updater.
NVS is preserved because none of the image ranges overlap it. The native USB
serial/JTAG port is the debug console.

## BLE and WebSocket transports

BLE advertises **WiCAN-ECU-Flasher** with two independent CAN clients:

| Interface | Service | Characteristics |
| --- | --- | --- |
| ELM327 | `0000ffe0-0000-1000-8000-00805f9b34fb` | Write and subscribe to `0000ffe1-0000-1000-8000-00805f9b34fb` |
| SLCAN / Nordic UART | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` | Write RX `6e400002-…`; subscribe to TX `6e400003-…` |

Subscribe to notifications before sending commands. The same CR-terminated
ELM327/SLCAN command sets are used as over TCP. Writes with or without response
are accepted, output is split at the negotiated ATT MTU, and disconnect resets
both terminal sessions. One BLE central may connect at a time. Wi-Fi and BLE
operate concurrently; the GATT services use no pairing or application password.

* **`ws://192.168.80.1/ws/slcan`** accepts SLCAN text messages and sends text
  containing CR-terminated responses/frames. Commands may span WebSocket
  messages. This is independent of TCP port 3333 and BLE.
* **`ws://192.168.80.1/ws/isotp?baudRate=500000&txId=0x7E0&rxId=0x7E8&extended=false`**
  creates an ISO-TP client from the upgrade request. Parameters default to the
  values shown. Binary WebSocket messages carry complete ISO-TP payloads,
  without PCI or padding, in both directions. Payloads are 1..4095 bytes.
  The firmware handles segmentation and CAN flow control.

Each connection has its own CAN endpoint, protocol task and bounded input/output
queues. HTTP operations use one dedicated asynchronous request worker, keeping
HTTP session operations serial while the HTTP server continues handling WebSocket
traffic during ECU waits and file uploads. Up to four WebSocket bridges may be open across both servers. Invalid ISO-TP setup is
rejected before upgrade; oversized messages, wrong message types, CAN failures
and slow-reader queue overflows close the connection. WebSocket fragmentation
and control ping/pong are supported. Closing a bridge releases its client.
All transports share the same physical CAN controller and see other clients'
transmissions; the most recent bitrate/mode setting still takes effect.

## Sessions and HTTP conventions

Open allocates a service object; it does **not** call `Connect`. Supported
`type` values are `E38`, `E78`, `E92`, `GPEC2A` (Book E BAM recovery), and `GMCAN`. Every session owns its
ECUService, persistent UDS transfer state, ISO-TP transport, baud rate,
**transmit/send CAN ID (`txId`) and receive CAN ID (`rxId`)**. CAN IDs are
ISO-TP normal-addressing arbitration IDs; optional `extended: true` selects
29-bit IDs. Default IDs are TX 0x7E0 / RX 0x7E8, standard 11-bit.

At most **8 sessions** are retained. Opening a ninth destroys the oldest by
creation order (FIFO, regardless of recent use) and reports `evictedInstanceId`.
Closing or eviction frees service and transport state; neither implicitly calls
an ECU reset or the upstream `Disconnect`. All IDs expire on device restart.
An unknown, closed, or evicted ID returns 404.

WiCAN has one physical CAN bus. Requests execute serially on the HTTP operation task.
Before a service call, the driver switches to that session's baud rate if
needed and uses that session's TX/RX IDs. Different sessions can use the same
IDs. Retaining sessions at different rates does not make the device operate
at multiple rates simultaneously. Opening a session validates/configures its
rate; the next request restores its own session's rate as needed.

Supported baud rates (bits/second): **10000, 20000, 25000, 50000, 100000, 125000, 250000,
500000, 800000, 1000000**. `IncreaseCommunicationSpeed`,
`DecreaseCommunicationSpeed`, and UDS `LinkControl` invoke upstream protocol
operations; they do not alter the session's requested baud rate. Open a session
at the new rate when a target changes its physical link speed.

Control calls use **POST JSON**. Binary uploads use **POST application/octet-stream**
with numeric metadata in the query string. Routes are case-sensitive:

- `POST /api/open`
- `POST /api/close` with `instanceId`
- `GET /api/instances` (oldest first, includes baud/TX/RX IDs and active bus rate)
- `POST /api/instances/{instanceId}/ecu/{FunctionName}`
- `POST /api/instances/{instanceId}/uds/{FunctionName}`
- `POST /api/instances/{instanceId}/kernel/Load?address=...&length=...` (binary stock kernel stream)
- `POST /api/instances/{instanceId}/flash/block?blockId=...&address=...&length=...` (binary complete-block stream)

Numbers may be JSON integers or decimal/`"0x..."` strings. Use strings for
64-bit addresses/sizes above JavaScript's exact integer range (2^53−1).
Booleans must be JSON `true`/`false`. Byte buffers are **hex strings**, two
characters per byte, without spaces or a `0x` prefix. `ReadDataByIdentifier`
uses an array of uint16 identifiers; `ReadDataByPeriodicIdentifier` uses a hex
byte string. Write lengths and pointer overload lengths are inferred from the
decoded data; optional IECUService `WriteMemory.length` must match the data.

The JSON body limit is **12288 bytes**; a byte buffer or IECUService memory chunk
is at most **4000 decoded bytes**. Binary `ecu/WriteMemory?address=...` and
`uds/TransferData?blockSequenceCounter=...` accept up to **4000 raw bytes**.
The stock kernel stream accepts a complete kernel up to its ECU profile's RAM
capacity. The request body contains the kernel's 2042-byte chunks in descending
address order (any short tail first), and WiCAN uploads and starts it with a
2042-byte working buffer. The complete-block streaming endpoint accepts a raw
block up to **1 MiB** and uses a bounded 4000-byte working buffer. ISO-TP messages
are limited to 4095 bytes. Split other larger memory images into calls. UDS `RequestDownload`/`RequestUpload`
negotiates the transfer; respect `MaximumBlockLength`, increment the sequence
counter modulo 256, and finish with `RequestTransferExit`. UDS compression,
transfer direction, and maximum block length persist on the session. Requests
are synchronous; clients should allow for target response times and transfer
length. There is no implicit tester-present timer or automatic reconnect.

IECUService replies include `ok` and the original numeric `errorCode`:
0 success, 1 undefined, 2 timeout, 3 bad response, 4 unimplemented, 5 bad key.
ECU replies also include `function`. Failed ECU calls include the last
`requestService`, `requestSubfunction`, `responseService`, and the ECU's
`negativeResponseCode` when available. The browser preserves the function,
service and NRC in the error text; kernel-write errors also identify the RAM
address and byte count. No seed, key or positive-response data is captured in
these diagnostic fields. `QueryInformation` adds `vin` and lossless `vinHex`; successful `ReadMemory`
adds hex `data`. UDS replies include `ok`, `status`, `negativeResponseCode`,
and `payload`. The browser requests `Accept: application/octet-stream` for
UDS byte responses and ECU `ReadMemory`. Successful responses then contain
raw payload bytes with `Content-Type: application/octet-stream`; they are sent
directly from the receive buffer without hex encoding or a JSON copy. UDS
bytes exclude the positive response service byte and retain any transfer
sequence counter. ECU `ReadMemory` returns just the memory bytes.

Errors retain their HTTP status and structured JSON details (including NRCs).
`GetFlashBlockMap`, `UsesLZ4Compression` and `MaximumBlockLength` return JSON
because they include structured metadata. Requests without the binary Accept
header keep the legacy JSON/hex format; its payload is streamed in small
chunks to bound RAM use. `GetFlashBlockMap` adds `blocks` with `id`, `address`,
`length`, and hex `sha256`. The two state getters add `value`.

HTTP statuses: 200 success (201 open), 400 invalid input, 404 unknown
session/function/file, 408 body timeout, 409 missing/mismatched cached block map,
413 oversized body, 415 unsupported content type, 422 ECU rejection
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
BASE=http://192.168.80.1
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

## Browser application

Developer-console override: set `window.forceWriteEntire = true` before starting
a flash to rewrite every firmware sector using the WiCAN profile geometry. This
skips the initial and final flash hash requests. Writes still run in descending
sector order, with shadow backups where applicable. When the bootloader's
resident kernel protects its own blocks, use BAM recovery for a full rewrite. There is no GUI control. The
flag defaults to `false` on every page load and is never saved to browser storage;
set it to `false` or refresh the page to restore changed-sector-only flashing.

Open **http://192.168.80.1** after uploading `build/storage.bin`. Select E78 or
E92, choose a full `.bin` image, and press **Flash firmware**. E78 requires
exactly **3 MiB / 3,145,728 bytes**; E92 requires **4 MiB / 4,194,304 bytes**.
The file is read locally and streamed to WiCAN as bounded API requests.

The workflow is:

1. Verify the bundled kernel's size and SHA-256, then open a 500 kbit/s session
   with TX `0x7E0` / RX `0x7E8`.
2. Call **ECU** `UnlockECU`, `SuppressBroadcastMessages(true)`, then
   `EnableProgrammingMode`. Stock E78 rejects preparation with NRC `0x22` if
   broadcast suppression is skipped. A missing suppression acknowledgment is
   tolerated for custom firmware, while explicit failures stop the workflow.
   If the programming
   response times out during a bootloader reset, wait one second and proceed
   provisionally: every following RAM write must acknowledge success.
   For every ECU profile, programming-session service `0x10` returning NRC
   `0x22` also permits continuing to RAM loading. Other rejections still stop.
3. Upload the kernel in **one binary HTTP request** using `kernel/Load`.
   WiCAN sends the stock RAM writes in tail-first, descending 2042-byte chunks,
   honoring the ECU's ISO-TP flow control and using the hardware TX queue at
   zero STmin. It then executes the kernel and waits for the `0x99` ready
   response before starting kernel UDS operations.
4. Read the full shadow block using an uncompressed UDS upload. Extract the
   eight-byte serial boot password, display it, and persist both password and
   full shadow data in browser storage. Backup persistence failure stops the
   workflow before requesting the block map or erasing any flash.
5. Request the flash block map, hash the uploaded image’s original bytes, and
   skip matching blocks. Apply the kernel-specific ECC masks when verifying the
   programmed image.
6. Send each complete changed block in **one raw binary HTTP request**. WiCAN
   queues its erase and starts RequestDownload as soon as erase admission is
   acknowledged, while erase is still running. It then sends aligned LZ4 chunks
   back-to-back: a TransferData acknowledgment confirms queue admission, so the
   next chunk starts while earlier data is being programmed. Busy responses
   apply backpressure with 1 ms CAN-pumping retries; a lost acknowledgment may
   retry the same counter. TransferExit waits for pending writes to complete.
   Blocks are written in descending address order, leaving entry blocks last.
7. Read a fresh map and verify **every image block**. Close the session. The
   completion message tells you to power-cycle the ECU; no reset is automatic.

| ECU | Kernel load / entry | Shadow block | Password offset | Password address |
| --- | --- | --- | --- | --- |
| E78 | `0x40014000` | `0x00FFFC00`, 0x400 bytes | `0x1D8` | `0x00FFFDD8` |
| E92 | `0x40010000` | Flash A `0x00FFC000`, 0x4000 bytes | `0x3DD8` | `0x00FFFDD8` |

E92's location is documented in the [NXP MPC5674F reference manual, section
8.5.2](https://www.nxp.com/docs/pcn_attachments/16708_MPC5674RM_Rev7.pdf#page=298).
Shadow blocks are read for backup; they are outside the firmware image and
are never erased or programmed by this workflow. Backups are stored under
`WiCAN.ShadowBackups`; the password is also added to EFIGenieEditor's
`ShadowPasswords` library. **Download backup** exports the full shadow block
as hex, its password, target type, addresses, and timestamp in JSON. Backups
remain available after reloading the page on the same browser origin.

Each build resolves
`/releases/latest` for KernelMPC561 (E38 and E67), KernelMPC5566 (E78), and KernelMPC5674F
(E92 and GPEC2A), then downloads and validates the matching `Kernel-E38.bin`, `Kernel-E67.bin`,
`Kernel-E78.bin`, `Kernel-E92.bin`, and `Kernel-GPEC2A.bin` assets. The shared
`kernels/bundle.bin.gz` contains a newline-terminated JSON index followed by
the five binaries in one gzip stream. The index records payload offsets,
release versions, URLs, sizes, memory layouts, and SHA-256 hashes. Flashing requires no internet connection. SHA-256 runs in
JavaScript so it works on WiCAN's plain HTTP origin without requiring `crypto.subtle`.

### JavaScript API client

`webapp/src/platform.js` provides the shared HTTP ECU API as `WiCANAPI` (also available as `window.WiCANAPI` in
the application). Construction opens one session; await `ready` to use it:

```js
import WiCANAPI from './api.js'

const api = new WiCANAPI({ type: 'E78', baudRate: 500000,
    txId: 0x7E0, rxId: 0x7E8, baseURL: '' })
try {
    await api.ready
    await api.ecu.UnlockECU()
    // Once the kernel has been loaded and executed:
    const { blocks } = await api.uds.GetFlashBlockMap()
    console.log(blocks)
} finally {
    await api.Close()
}
```

Every IECUService method is on `api.ecu`; every UDS method is on `api.uds`.
Each accepts one object with the HTTP API's named parameters. `WriteMemory`
and `TransferData` send their data as raw binary, with address/counter metadata
in the URL. Other byte parameters retain the JSON hex representation. Response
`payload` / `data` values are decoded into `Uint8Array`. `BigInt` addresses/sizes are sent as strings.
`ReadDataByIdentifier.identifiers` stays an integer array. `APIError` preserves
HTTP status, ECU error code, UDS status and NRC. `ListInstances()`, `Open()`,
`Close()` cover the remaining session endpoints.

Calls serialize per client. Closing waits for queued requests, and evicted IDs
are reported without silently opening a replacement session mid-transfer.
`UnlockECU()`, `EnableProgrammingMode()`, `WriteMemory(address, bytes)`, and
`ExecuteMemory(address)` are positional conveniences for the ECU methods.
`LoadStockKernel({address, data})` uploads and starts the complete stock kernel
in one HTTP operation. `FlashBlock({blockId, address, data})` uploads a complete binary block and lets
WiCAN perform the erase/download/transfer/finish loop in one HTTP operation.

Successful read payloads can also be requested as raw HTTP response bodies:

```sh
curl --fail-with-body -X POST "$BASE/api/instances/$ID/uds/TransferData" \
  -H 'Content-Type: application/json' -H 'Accept: application/octet-stream' \
  --data '{"blockSequenceCounter":1}' --output transfer-response.bin
```

The example returns the sequence counter followed by the memory bytes. Start
an upload with `RequestUpload` first and finish it with `RequestTransferExit`.
The JavaScript client consumes these bodies with `arrayBuffer()` and preserves
its existing `Uint8Array` result fields. Request-body and response formats are
independent: raw `TransferData` writes can also request a raw acknowledgement.

### Binary uploads and CAN throughput

The JSON endpoints remain available for existing clients. Raw uploads avoid
hex expansion and parsing:

```sh
curl --fail-with-body -X POST "$BASE/api/instances/$ID/ecu/WriteMemory?address=0x40014000" \
  -H 'Content-Type: application/octet-stream' --data-binary @kernel-chunk.bin
curl --fail-with-body -X POST "$BASE/api/instances/$ID/uds/TransferData?blockSequenceCounter=1" \
  -H 'Content-Type: application/octet-stream' --data-binary @transfer-chunk.bin
```

For firmware programming, the browser uses the complete-block endpoint:

```sh
# The session must first obtain a successful GetFlashBlockMap. The block ID,
# address and length must match an entry from that map (example: 128 KiB).
curl --fail-with-body -X POST "$BASE/api/instances/$ID/flash/block?blockId=6&address=0x40000&length=131072" \
  -H 'Content-Type: application/octet-stream' --data-binary @block-6.bin
```

The response includes `bytes`, `transfers`, `retries`, `compressed`, `stage`,
`eraseCompleted` (whether the success update was observed), and `durationMs`.
The browser shows progress per completed block. A failed whole-block upload is
**never retried automatically**; retrying an erase/program transaction needs an
explicit new attempt. TransferData retries inside the device preserve the same
counter and bytes, making use of the kernel's duplicate acknowledgment support.

There is no wait for physical erase completion between queueing erase and
RequestDownload. There is no wait for physical programming after each chunk;
only its queue acknowledgment is required. TransferExit is the completion
barrier, followed by the full-image hash verification. The kernel owns one
active and one waiting write buffer; NRC `0x21` pauses the producer when those
are occupied. Asynchronous erase failure updates remain observed throughout the
stream instead of being discarded between HTTP requests.

ESP-IDF receives TCP data independently, buffering upcoming binary bytes while
the HTTP task drives CAN. Only a 4000-byte working buffer is allocated, rather
than buffering an entire flash block in ESP32 RAM. HTTP requests remain serial,
so another HTTP session cannot evict the active instance halfway through a
stream. SLCAN continues sending and receiving through its independent CAN
endpoint during the stream.

At STmin=0 the driver fills a 32-frame TX queue and waits for TX-idle only at
ISO-TP flow-control boundaries or the message end. This removes the previous
one-RTOS-tick drain after **every CAN frame** in kernel UDS transfers and the
dedicated stock kernel upload. Generic ECU API calls retain the conservative
pacing floor. Nonzero STmin still waits for
physical completion before the required separation time. The device honors
flow-control block size and waits, preserving the target's transport limits.
Actual bus utilization depends on the ECU's queue capacity, compression ratio,
flow-control settings and WiFi delivery; no unmeasured saturation rate is claimed.

### Web development and packaging

```sh
git submodule update --init --recursive
npm --prefix webapp ci
npm --prefix webapp run build
npm --prefix webapp test
npm --prefix webapp run pack
# Development server proxies /api to the connected WiCAN:
npm --prefix webapp run dev
# Optional alternate adapter address:
WICAN_URL=http://192.168.80.1 npm --prefix webapp run dev
```

`webpack.config.cjs` follows EFIGenieEditor's `ReleaseAssetPlugin.cjs`,
MiniCssExtractPlugin, Terser, and Zopfli compression setup. The shared GUI lives in the [ECU-Flasher-GUI repository](https://github.com/FL0WL0W/ECU-Flasher-GUI), included at `webapp/ECU-Flasher-GUI`. WiCAN supplies its HTTP API origin, device settings, and branding through `webapp/src/platform.js` and `webapp/webpack.config.cjs`. Its build excludes the standalone Web Serial transport and WebAssembly assets. `webapp/dist` holds
plain build artifacts for development; `webapp/distGZ` contains a `.gz`
counterpart for **every** artifact, including the shared kernel bundle.
The production Flasher folder contains the gzip files; EFIGenie assets may be plain or compressed. Browsers decompress them
through HTTP `Content-Encoding`; command-line clients should use:

```sh
curl --compressed --fail-with-body http://192.168.80.1/
```

The server mounts `storage` at `/mm`, serves `/` as `index.html`, preserves
asset paths, checks URL traversal and sets content types. Upload the generated
`build/storage.bin` with normal USB flashing, or update individual files through
`POST /upload/<path>`. Updating assets does not require rebuilding the application.

## Verification

```sh
idf.py build
npm --prefix webapp test
python3 -m unittest discover -s tests -p 'test_*.py' -v
cmake -S tests -B build-host -G Ninja
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

Bench validation on an E38 at 500 kbit/s captured **2,400 broadcast frames
across 13 arbitration IDs in eight seconds**. Read-only OS-ID queries succeeded
through both HTTP and SLCAN, with HTTP transmissions visible in SLCAN. A separate
address pair verified SLCAN-injected responses reaching a waiting HTTP request
with three CAN endpoints alive. Twenty concurrent HTTP queries completed while
broadcasts streamed; timestamp, channel-close isolation and reconnect/reset
checks passed, with `F00` status and no BEL replies. This validates the CAN hub
and SLCAN transport on hardware; it does not test ECU erase/program operations.

ELM327 bench validation also passed with the E38: OS-ID and supported-PID
queries, a real multi-frame VIN read, SLCAN-injected ISO-TP with flow control,
and twenty HTTP queries while ELM monitored broadcasts and SLCAN remained
connected. Transmitter filtering and disconnect/reset checks passed. Native
ELM tests additionally cover malformed/fragmented input, timeouts, 11/29-bit
identifiers, extended addressing, flow-control modes and sequence errors.

Factory-layout network bench checks passed: AP DHCP leases contain no router
or DNS server, both station-only and AP/station modes connect to a configured
bench AP, and ISO-TP over the station connection reaches the E38. File uploads
round-trip 64 KiB and an incomplete replacement preserves the committed file.
Browser checks exercised settings save and file upload at desktop and phone
widths. WebSocket checks cover real OS-ID/VIN requests, fragmented messages,
segmented transmit with externally supplied flow control, independent sessions,
ping/pong, four-client limits and malformed/oversized input. WebSocket requests also finish while an HTTP
ECU query is waiting for a timeout or an HTTP upload is waiting for its body.
BLE controller startup and advertising were verified through the native USB
console. BLE central discovery/notification exchange has not been bench-tested
because the validation machine has no Bluetooth radio.

CAN manager tests cover three-client fanout, sender exclusion, callback replies,
concurrent queue access, endpoint removal and overflow. SLCAN tests cover stream
fragmentation, invalid commands, standard/extended/RTR frames, timestamps,
receive/echo routing with the real ISO-TP transport, and TCP reconnect/reset and
backpressure behavior.

The host tests reuse the pinned sources downloaded into `build/_deps`, plus
ESP-IDF's cJSON. They exercise real HTTP dispatch and ISO-TP with a simulated
TWAI driver: FIFO eviction, failed opens, stale IDs, session baud restoration,
TX/RX IDs, parameter validation, protocol status mapping, persistent transfer
state, segmentation, flow control, block size, STmin, and sequence rollover.
Python checks cover the MMROFS image format, API/curl coverage, partition layout,
and generated flash metadata. Browser tests cover JavascriptUI controls, image
size validation and mobile layout. Native stream tests cover erase/write
overlap, binary HTTP bodies, LZ4, lost acknowledgments, queue backpressure,
sequence rollover, truncated uploads and final write completion. The JavaScript
tests simulate complete E78
and E92 workflows, sequencing, backup failures, skipped blocks and verification
failures. Full firmware erase/program operations have not been run on hardware
as part of the UI build; E92 hardware validation remains outstanding.

See [THIRD_PARTY.md](THIRD_PARTY.md) for upstream revisions and provenance.
This project is distributed under GPL-3.0; see [LICENSE](LICENSE).
