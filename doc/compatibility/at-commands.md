# AT command compatibility

Status: implemented

Normative list of AT commands this tree actually registers, and how they
differ from RUI3.

See the [SDK migration guide](sdk-migration.md) for changes to C and LLEXT,
the [AT framework](../api/at-framework.md) for integration, and the
[storage guide](../api/storage.md) for the saved record formats.

## Scope

This document is the normative reference for the AT commands implemented by
RZI. The command grammar, status names, and LoRaWAN events intentionally follow
the [RAK RUI3 AT Command Manual][rui3-manual], but RZI is not a complete RUI3
firmware replacement.

RUI3 serial ports can also enter transparent and protocol modes. RZI
intentionally implements CLI/AT mode only: every received byte passes through
the AT parser, and no adapter forwards arbitrary data to a modem or peripheral.

Compatibility is classified as follows:

- **Compatible**: the RUI3 command forms and observable behavior are supported
  for the implemented LoRaWAN feature set.
- **Compatible with limits**: the grammar is compatible, but RZI or the selected
  backend supports fewer values.
- **Not implemented**: RUI3 defines the command, but RZI does not register
  it. The parser returns `AT_ERROR` (`-RZI_ERR_NOT_FOUND` from the registry). There is
  no `AT_COMMAND_NOT_FOUND` status in this tree.

[rui3-manual]: https://docs.rakwireless.com/product-categories/software-apis-and-libraries/rui3/at-command-manual/

## Command grammar

RZI uses the same operation forms as RUI3:

```text
AT+<COMMAND>?          command description
AT+<COMMAND>=?         read the current value
AT+<COMMAND>=<value>   write a value
AT+<COMMAND>           execute a command
```

Commands are case-insensitive. Values retain their original case. Responses use
CRLF framing and one of the RUI3 status names:

- `OK`
- `AT_ERROR`
- `AT_PARAM_ERROR`
- `AT_BUSY_ERROR`
- `AT_NO_NETWORK_JOINED`
- `AT_TEST_PARAM_OVERFLOW` (input line longer than `CONFIG_RZI_AT_LINE_MAX`,
  or a handler returned `-RZI_ERR_TOO_LARGE` / `-RZI_ERR_OVERFLOW`)

An `OK` response from an asynchronous operation means that the request was
accepted, not that the radio operation has completed.

## Implemented system commands

### Compatible

- `AT` checks communication and returns `OK`.
- `AT?` lists registered commands that provide help text.
- `ATE` toggles input echo; `ATE?` returns help.
- `ATZ?` returns help; `ATZ` performs a cold reboot.
- `ATR?` returns help. `ATR` requests a [factory reset](#factory-reset).
- `AT+VER?` returns help; `AT+VER=?` returns
  `AT+VER=RZI_<version>_<board>`. The value is RZI-specific, as firmware version
  strings are product-specific in RUI3 as well.
- `AT+FIRMWAREVER=?` returns the same value as `AT+VER=?`, including the board name.
  `AT+CLIVER=?` and `AT+APIVER=?` return the SDK version alone.
- `AT+HWMODEL` reports `CONFIG_BOARD`; `AT+HWID` reports `CONFIG_SOC`.
- `AT+UID=?` reads the full MCU ID with `CONFIG_HWINFO=y`. The response uses
  lowercase hexadecimal, most significant word first, with leading zeros.
  RAK3172, RAK3372 and RAK3372-F follow RUI3's STM32 word order UID2, UID1,
  UID0 (24 digits). RZI extends the query to RAK4631 and RAK3362 using
  Nordic DEVICEID[1], DEVICEID[0] (16 digits). For example,
  `AT+UID=0001abcd12345678` is followed by `OK`. This read-only command is
  hidden from `AT?`. A failed or incomplete read returns `AT_ERROR` without
  falling back to the serial number or board name.
- `AT+SN=?` and `AT+FSN=?` read the same [stored serial number](../api/storage.md#at-serial-number)
  of up to 18 characters. Each response uses the requested command name.
  Both commands are read-only. Only `AT+SN` appears in `AT?`.
  The factory query `AT+FSN=?` remains available without help text.
  Without a stored serial, the response is `AT+SN=` or `AT+FSN=` followed
  by `OK`. Use `AT+UID=?` to read the MCU identifier on supported boards.
- `AT+ALIAS` stores an operator name (max 16 characters).
- `AT+BUILDTIME` and `AT+REPOINFO` report build information.
- `AT+BOOTVER=?` reads the [installed MCUboot version](../architecture/boot.md#installed-mcuboot-version).
  For example, `AT+BOOTVER=2.5.0` is followed by `OK`. An unavailable or
  invalid version descriptor returns `AT_ERROR`.
- `AT+DEBUG` reports the version, lock and echo state. With
  `CONFIG_RZI_AT_DEBUG_LOG=y`, use `AT+DEBUG=?` to read the saved diagnostic
  log switch and `AT+DEBUG=0` or `AT+DEBUG=1` to change it. Other builds
  return `AT_ERROR` for these read and write forms.
- `AT+FACTORY` requests a [factory reset](#factory-reset).
- `AT+LOCK` / `AT+PWORD` lock the AT port. While locked, only `AT`, `PWORD`
  and `LOCK` are accepted; `ATE`, `ATZ`, `ATR` and `AT?` return `AT_ERROR`.
  The password is `00000000` until one is set.
- `AT+BAUD` reads or sets the UART baud rate when the UART adapter is enabled.
- `AT+ATM` is accepted and stays in AT mode.
- `AT+SLEEP=<ms>` calls `rzi_power_sleep()` when `CONFIG_RZI_POWER=y`.
- `AT+LPM=0` takes the runtime switch's native all-state PM lock;
  `AT+LPM=1` releases that reference. `AT+LPM=?` reads the same runtime
  switch used by the API. PM locks and other native locks do not change
  that readback. Without `CONFIG_PM`, query reports 0 and writes return
  `AT_ERROR`; ordinary CPU idle remains available. Without
  `CONFIG_RZI_POWER`, both reads and writes return `AT_ERROR`.
- `AT+LPMLVL` reads or sets the STM32WL STOP level when `CONFIG_PM=y`.
  `1` keeps STOP1 and locks STOP2. `2` keeps STOP2 and locks STOP1.
  The default is `1`. On other SoCs the value is stored and does not
  select a hardware sleep state.

### Compatible with limits

- On RAK3372-F with MCUboot serial recovery enabled, `AT+BOOT` replies
  `OK` and reboots into SMP serial recovery. `AT+BOOT?` displays help.
  Read and write forms return `AT_ERROR`. On builds without this feature,
  `AT+BOOT` returns `AT_ERROR` and the application keeps running.
  Hosts that used `AT+BOOT` for a normal reboot should send `ATZ` instead.
  `ATZ` resets immediately without sending `OK`.
- `AT+BAT` and `AT+SYSV` are registered and return `AT_ERROR` until a product
  ADC path exists.
- `AT+BLEMAC` returns the Bluetooth identity address when `CONFIG_BT=y`,
  otherwise `AT_ERROR`. Other RUI3 BLE advertising and DTM commands are not
  registered.

## Implemented LoRaWAN commands

### OTAA credentials

Use two hex digits per byte, most significant byte first. Set the OTAA
fields after startup and while idle. If a join is pending or a session is
active, wait for `OK` from `AT+JOIN=0` first. Writes to DevEUI, AppEUI,
AppKey and GenAppKey otherwise return `AT_BUSY_ERROR`. A successful write
updates the affected modem fields and, when storage is enabled, saves the
setting before returning `OK`.

- `AT+DEVEUI`: read or write the 8-byte DevEUI.
- `AT+APPEUI`: read or write the 8-byte JoinEUI. The `APPEUI` name is retained
  for RUI3 compatibility.
- `AT+APPKEY` reads or writes the LoRaWAN 1.0.4 root key (16 bytes).
- `AT+NWKKEY` reads and writes return `AT_ERROR` on LoRaWAN 1.0.4.
  Replace former alias usage with `AT+APPKEY`. AppKey remains unchanged
  when a NwkKey request fails.
- `AT+GENAPPKEY` provisions the separate 16-byte application root key for
  multicast derivation. Until it is set, AppKey supplies both LBM key slots.
- `AT+MCROOTKEY=?` returns the configured AppKey in this implementation.
  It is read-only and does not derive or return a separate multicast key.

The key and EUI commands turn a missing value (`-RZI_ERR_NO_DATA`) into
zero-filled hex of the requested length. An all-zero readback cannot prove
that a field was provisioned. Check each write response. Acceptance of
`AT+JOIN` alone does not verify that the credentials are complete.

Example:

```text
AT+DEVEUI=1122334455667788
AT+APPEUI=0102030405060708
AT+APPKEY=00112233445566778899AABBCCDDEEFF
```

### Session keys and network ID

| Command | Format and behavior |
| --- | --- |
| `AT+DEVADDR` | Eight hex digits. Writes configure the ABP address. |
| `AT+NWKSKEY`, `AT+APPSKEY` | 32 hex digits each. Writes configure the ABP session keys. `AT+NWKSKEY` remains available on LoRaWAN 1.0.4. |
| `AT+NETID` | Six hex digits. Writes save a fallback. An active OTAA session reports the network's NetID, including zero. Outside OTAA, a missing fallback returns `AT_ERROR`. |

In ABP mode the address and session-key reads use saved ABP settings.
In OTAA mode they return zeros until activation, then read the active
session from the modem. A backend that cannot read session keys returns
`AT_ERROR`. Treat the returned values as sensitive.

### Network mode and region

- `AT+NWM=?` reads the AT radio preference. `AT+PNM=?` reads the LoRaWAN
  sync-word setting. Changing one leaves the other unchanged.
- On dual-service firmware, `AT+NWM=0` selects LoRa for ordinary P2P,
  `2` selects FSK, and the default `1` permits LoRa P2P on demand.
  LoRaWAN remains available with each preference. Changing modulation or returning
  to 1 ends the previous receive window. Existing scripts should wait for the command
  response and continue on the same connection. The board stays running.
  With `CONFIG_RZI_AT_NVM=y`, the preference survives reboot using the
  existing record. A failed save attempts to restore the previous modulation.
  A LoRaWAN-only image rejects a P2P selection with `AT_ERROR`.
- `AT+BAND` is compatible with limits. RZI accepts RUI3 band numbers 1 through
  11: CN470, RU864, IN865, EU868, US915, AU915, KR920, and AS923 groups 1
  through 4. EU433 (`0`) and LA915 (`12`) are not exposed by the current RZI
  LoRaWAN region API.
- `AT+BAND=?` reads the current region. Write `AT+BAND=<number>` **after**
  `rzi_init()` while idle. A pending join, including a retry interval, an
  active session or an exclusive radio test returns `AT_BUSY_ERROR`.
  Stop the join or session with `AT+JOIN=0`, or stop the test with
  `AT+TOFF`, and check for `OK` before retrying. A successful region
  change restores the configured sync word and leaves joining to the host.
  Recheck the channel plan and region-specific settings before the next join.

### Activation and class

- `AT+NJM` is compatible with limits. OTAA (`1`) and ABP (`0`) are accepted
  by the USP backend. `AT+NJM` saves
  activation mode; it does not initiate activation or probe an ABP flag.
- `AT+NJS=?` returns `AT+NJS=0` while idle, joining, waiting to retry or
  applying the AT class selection. It returns `AT+NJS=1` once the session
  is active and AT has finished join processing. The bare `AT+NJS` form
  returns `AT_ERROR`.
- `AT+CLASS` is compatible with limits. `A` is accepted. `B` and `C` are
  accepted when the selected backend advertises `RZI_LORAWAN_CAP_CLASS_B` or
  `RZI_LORAWAN_CAP_CLASS_C`; otherwise the write returns `AT_ERROR`
  (`-RZI_ERR_NOT_SUPPORTED`). Before or during activation, the write saves
  the selection in RAM and returns `OK`. `AT+CLASS=?` reports that selection
  until activation succeeds. On join, RZI applies the last selection before
  emitting `+EVT:JOINED`. While joined, writes apply immediately and reads
  report the modem's current class. Selecting Class B does not mean that
  beacon acquisition is complete.

### Join

Call `rzi_init()` before starting AT. The service is then ready for
`AT+JOIN`. The RUI3 form
`AT+JOIN=<start>:<auto_join>:<interval>:<attempts>` also accepts optional
trailing fields. Only `start` affects the operation. On USP, a value of
`0` calls `rzi_lorawan_leave()` to stop pending activation or leave an active
session. Cancellation is allowed before the first attempt and during a retry
interval. During TX or the wait for RX1/RX2 it returns `AT_BUSY_ERROR`.
A busy cancellation is never deferred. An idle service returns `OK`.
While joining or joined, `AT+BAND` changes return `AT_BUSY_ERROR`. Wait for
a successful `AT+JOIN=0` before changing the region.

`auto_join` (0 or 1), `interval` (7 through 255), and `attempts` (0 through
255) are validated for RUI3 syntax compatibility. These values are ignored
and are not stored. `AT+JOIN=?` returns the fixed compatibility response
`AT+JOIN=1:0:8:0`. Use `AT+NJS=?` to check whether activation has
completed. It returns 0 while the AT join callback is still applying the
selected class.

A successful command returns `OK`. `+EVT:JOINED` signals successful
activation or an already joined session. `+EVT:JOIN_FAILED_RX_TIMEOUT`
reports an individual failed attempt using the RUI3 event name. It can
repeat before `+EVT:JOINED`. On USP, LBM schedules further attempts using
its regional backoff. If applying the selected class
fails after a successful join, RZI emits `+EVT:JOINED` followed by the
RZI-specific `+EVT:CLASS_SET_FAILED`. The session remains joined.
A second start while a join is in progress returns `AT_BUSY_ERROR`.
The backoff-bypass switch is a [C-only query](../api/lorawan.md#join-backoff-status).
It does not disable retries. Use `AT+JOIN=0` to cancel them.

### Uplink, confirmation, and downlink

Confirmation and receive behavior are compatible with RUI3 for Class A:

- `AT+CFM=0|1` selects unconfirmed or confirmed uplinks.
- `AT+RETY=<0..7>` saves the shared retry setting. `AT+RETY=?` reads it
  back. The current USP send path does not apply this setting to LBM
  retransmissions, NbTrans or join retries.
- `AT+CFS=?` reports the last completed confirmed uplink. An ACK sets it to
  1 and emits `+EVT:SEND_CONFIRMED_OK`. A missing ACK or NOT_SENT sets it to
  0 and emits `+EVT:SEND_CONFIRMED_FAILED`. Rejected requests and unconfirmed
  sends leave the previous result unchanged.
- `AT+RECV=?` consumes and returns the last received application payload as
  `AT+RECV=<port>:<hex_payload>`. A second read returns an empty value unless a
  newer downlink has arrived.

`AT+SEND=<port>:<hex_payload>` is compatible with limits. RZI accepts LoRaWAN
application FPorts 1 through 223 and payloads up to
`RZI_LORAWAN_MAX_PAYLOAD` (currently 242 bytes); the selected region, data rate, and
backend may impose a smaller limit. This is intentionally stricter than the
larger ranges stated in some revisions of the RUI3 manual.

`AT+LPSEND=<port>:<ack>:<hex>` sends one frame on port 1–223. Use
`0` for unconfirmed or `1` for confirmed. The explicit flag applies only
to that frame. The limit is 242 bytes before any tighter radio limits.
RUI3 LPTP segmentation is unavailable.

Asynchronous events are:

```text
+EVT:TX_DONE
+EVT:SEND_CONFIRMED_OK
+EVT:SEND_CONFIRMED_FAILED
+EVT:RX_1:<rssi>:<snr>:UNICAST:<port>:<payload>
```

### Network, channel, and last-downlink info

Use `=?` to read a setting. An operation unavailable in the current
build or backend returns `AT_ERROR`. A malformed argument can first return
`AT_PARAM_ERROR`. Command help describes the registered syntax. The tables
below describe what USP actually accepts.

| Command | Values and behavior |
| --- | --- |
| `AT+ADR` | 0 disables ADR and 1 enables it. |
| `AT+DR` | Uplink data-rate index, 0–15 subject to the current region and enabled data rates. |
| `AT+PNM` | 0 selects the private sync word and 1 the public sync word. Changing region reapplies the saved choice. |
| `AT+LBT` | 0 disables listen before talk and 1 enables it. Enabling keeps the configured threshold and scan time. |
| `AT+LBTRSSI` | Signed threshold in dBm. The AT parser accepts a signed 16-bit value. The modem can reject it. |
| `AT+LBTSCANTIME` | Positive duration in **milliseconds**, also used by the C API. |
| `AT+RSSI=?`, `AT+SNR=?` | Latest application downlink in dBm and whole dB. Before the first measurement, the query returns `AT_ERROR`. |

Before joining, ADR and DR writes select the policy for the next successful
activation. The last accepted policy wins. A pending join returns
`AT_BUSY_ERROR`. Once joined, writes apply immediately. See
[pre-join settings](../api/lorawan.md#pre-join-session-settings).

`AT+DCS` enables or disables the regional duty-cycle limit. On USP, disabling
calls `smtc_modem_debug_set_duty_cycle_state(false)`. Enabling returns
`AT_ERROR` until the regional bands exist. A query reports the limit as off
while the modem has fully disabled it or suspended it internally.

### Read-only radio parameters

On USP, well-formed writes to the seven commands below return `AT_ERROR`.
A read uses the current modem or regional value.

| Read command | AT result | C API result |
| --- | --- | --- |
| `AT+TXP=?` | Next TX power in signed dBm, for example `AT+TXP=-2` | Cast the raw `uint8_t` to `int8_t` for dBm. Do not write it back as a power index. |
| `AT+RX1DL=?`, `AT+RX2DL=?` | Whole seconds. RX2 follows RX1 by one second. | Milliseconds |
| `AT+JN1DL=?`, `AT+JN2DL=?` | Whole seconds. The second join window follows the first by one second. | Milliseconds |
| `AT+RX2DR=?` | RX2 data-rate index | Data-rate enum |
| `AT+RX2FQ=?` | RX2 frequency in Hz | Hz |

DevNonce is available through the C getter only. The AT adapter has no
DevNonce command.

### MAC requests and certification

| Command | Effect |
| --- | --- |
| `AT+LINKCHECK=0` | Disable automatic LinkCheck requests. |
| `AT+LINKCHECK=1` | Submit one request now. After acceptance `AT+LINKCHECK=?` returns `AT+LINKCHECK=0`. |
| `AT+LINKCHECK=2` | Submit a request now and request again with subsequent application uplinks. |
| `AT+TIMEREQ=1` | Submit DeviceTime now and request it on subsequent application uplinks. `AT+TIMEREQ=?` reads the switch. |
| `AT+TIMEREQ=0` | Disable automatic DeviceTime requests. |
| `AT+LTIME=?` | Read network time as `LTIME: GPS <seconds>`. A network time must be available. |
| `AT+CERTIF` | Write 1 for certification mode or 0 for normal mode. `AT+CERTIF=?` reads the mode. |

If the modem rejects the immediate LinkCheck or DeviceTime request, the
previous automatic policy remains in force. `OK` confirms submission. A
later missing network answer does not undo the policy. The C callbacks
report the [MAC request results](../api/lorawan.md#mac-request-results).

`AT+CERTIF` requires certification support. The independent modem
[permission for FPort 224](../api/lorawan.md#certification-commands-on-fport-224)
has C accessors only. Processing new certification commands requires both
the mode and the permission.

### Class B and multicast

`AT+PGSLOT` reads or sets unicast ping-slot periodicity from 0 through 7.
The following read commands depend on Class B support. A query without
the required timing or beacon data returns `AT_ERROR`.

| Command | Response before the final `OK` |
| --- | --- |
| `AT+BFREQ=?` | `BCON: <DR>, <MHz>` with three digits after the decimal point. The C frequency getter returns Hz. |
| `AT+BTIME=?` | `BTIME: <GPS seconds>` from a received beacon. |
| `AT+BGW=?` | `BGW: <has_coordinates>, <NetID>, <gateway_id>, <longitude>, <latitude>`. The first field is 1 for coordinates and 0 otherwise. |

Join and select Class B or C before adding a multicast session. Use these
forms on a build with multicast support.

```text
AT+ADDMULC=<B or C>:<DevAddr>:<NwkSKey>:<AppSKey>:<frequency_hz>:<DR>:<periodicity>
AT+RMVMULC=<DevAddr>
AT+LSTMULC=?
```

Use 8 hex digits for the multicast address and 32 for each session key.
The three numeric fields each take 1–10 decimal digits without signs or
spaces. Frequency must be nonzero and fit in 32 bits. DR is 0–15. Radio
and regional limits still apply. Class B accepts periodicity 0–7.
Class C requires the numeric field and ignores its value. Malformed or
out-of-range fields return `AT_PARAM_ERROR` before any group is changed.

`AT+LSTMULC` and `AT+LSTMULC=?` read a single snapshot, including groups
waiting for a Class B beacon. An empty list returns an empty value and
`OK`. Here is a two-row response.

```text
MC1:B:01020304:869525000:3:7
MC2:B:ABCDEF12:869525000:3:0
OK
```

`MC1` and `MC2` are one-based row labels. Remove a session by address,
for example `AT+RMVMULC=01020304`. Use the
[C snapshot](../api/lorawan.md#multicast-sessions) for actual group IDs
and receive states. Neither list exposes session keys.

### Channel selection

`AT+MASK` and `AT+CHE` select uplink channels for US915 and AU915.
They return `AT_ERROR` for every other band, including CN470. LBM's
CN470 is the RP002 plan, which switches between four sub-plans of 48 or 64
channels, so RUI3's 96-channel numbering does not apply. The commands work
before `AT+JOIN`, are stored, and take effect at the next join. A channel mask
from the network (LinkADRReq) may change the live selection. These AT queries
continue to report the saved selection. Use the C function
`rzi_lorawan_get_active_channel_mask()` to inspect current MAC channels.

Both commands use the same eight blocks. Block *n* selects eight 125 kHz
channels starting at `8 * (n - 1)` and the 500 kHz channel `63 + n`.
In the four-digit hexadecimal `AT+MASK` value, bit `n - 1` selects block *n*.
Bit 8 independently adds all eight 500 kHz channels.

| Selection | CHE write | MASK write | Enabled channels |
| --- | --- | --- | --- |
| Block 2 | `AT+CHE=2` | `AT+MASK=0002` | 8–15 and 65 |
| Blocks 1 and 2 | `AT+CHE=1:2` | `AT+MASK=0003` | 0–15, 64 and 65 |
| All channels | `AT+CHE=0` | `AT+MASK=0000` | 0–71 |
| 500 kHz only | — | `AT+MASK=0100` | 64–71 |

`AT+CHE` accepts 0 alone or a colon-separated list of block numbers 1–8.
Replace the former `AT+CHE=9` with `AT+MASK=0100` and `AT+CHE=1:9` with
`AT+MASK=0101`. Invalid selections return `AT_PARAM_ERROR` and preserve the
previous mask.

With every channel enabled, reads return `AT+CHE=0` and `AT+MASK=01FF`.
`AT+CHE=?` lists the 125 kHz groups and omits the extra MASK bit. It
returns `AT_ERROR` for a 500 kHz-only selection. Group queries summarize
complete groups, falling back to partially enabled groups when none are
complete. Use `rzi_lorawan_get_channel_mask()` for the exact saved bits.

`AT+CHS` is retained for compatibility. Reads (`AT+CHS=?`) and writes
(including `AT+CHS=0`) return `AT_ERROR` in every region and leave the
stored mask intact. `AT+CHS?` reports that the command is unsupported.
Use `AT+MASK=0000` to restore all channels on US915 or AU915.

Class B, Class C and multicast support depend on their respective build
options. A command requiring an unavailable capability returns `AT_ERROR`.
The AT sample enables all three.

## Implemented P2P and radio-test commands

These commands require `CONFIG_RZI_AT_COMMAND_LORA=y` and call `rzi_lora_*`.
On dual-service firmware, ordinary P2P commands work before and after LoRaWAN join.

### Compatible with limits

- `AT+P2P`, `AT+PFREQ`, `AT+PSF`, `AT+PBW`, `AT+PCR`, `AT+PPL`, `AT+PTP`
- `AT+PSEND=<hex>`, `AT+PRECV=<timeout_ms>`
- `AT+CAD`, `AT+ENCRY`, `AT+ENCKEY`, `AT+CRYPIV`, `AT+IQINVER`, `AT+SYNCWORD`
- `AT+PBR`, `AT+PFDEV`
- `AT+TRSSI`, `AT+TTONE`, `AT+TTX`, `AT+TRX`, `AT+TCONF`, `AT+TTH`, `AT+TRTH`,
  `AT+TOFF`, `AT+CW`

After an accepted transmit request, wait for `+EVT:TXP2P DONE` or
`+EVT:TXP2P ERROR`. Receive payloads arrive as `+EVT:RXP2P:<rssi>:<snr>:<hex>`.
LoRaWAN has radio priority. A finite receive keeps its original deadline.
Encryption XORs the payload with the stored key and IV.

`TCONF` reads or writes the six P2P configuration fields. `TRX` and `TRTH`
share RAC receive windows with LoRaWAN. `TTX` and `TRX` stop after the
requested packet count. Zero means continuous operation. `TTH` and `TRTH`
use the last legacy hop parameter as the count and stay on one frequency.

`TRSSI`, `TTONE`, `CW`, `TTX` and `TTH` require an idle radio. Leave an
active network with `AT+JOIN=0` and stop ordinary P2P reception first.
During an exclusive test, JOIN, region changes and ordinary P2P requests
return `AT_BUSY_ERROR`. The last field of `AT+CW=<Hz>:<dBm>:<ms>` sets
the duration in milliseconds. Zero keeps the carrier on like `TTONE`.
`AT+TOFF` stops a running test without cancelling ordinary P2P reception.

## RUI3 commands not implemented

RZI deliberately does not register commands whose service semantics are not
implemented. This avoids accepting configuration that the backend silently
ignores.

The main gaps compared with the full RUI3 command set are:

- `AT+ARSSI` (channel RSSI scan; not provided)
- P2P long-name aliases (`RFFREQUENCY`, `TXOUTPUTPOWER`, `BANDWIDTH`,
  `SPREADINGFACTOR`, `CODINGRATE`, `PREAMBLELENGTH`) and
  `SYMBOLTIMEOUT` / `FIXLENGTHPAYLOAD`
- `AT+BLEDTM`
- `AT+EXTFLASH`
- Cellular, GNSS, and WisBlock-sensor commands;
- BLE advertising, UART-over-BLE, and DTM commands other than `AT+BLEMAC`;
- Bootloader-only `AT+RUN`, `AT+BOOTSTATUS`, and `AT+UPDATE`;
- Transparent / protocol modes (`AT+APM`, `ATD`, `+++`);
- RUI3 LPTP segmentation (`AT+LPSEND` here is a single frame);
- Filesystem and external-flash management commands.

Cellular, bootloader-only, and passthrough commands stay out of scope on
RAK4631 / RAK3372 product images. Software using the documented LoRaWAN, P2P,
system, and radio-test commands can share command names with RUI3. Values that
the selected backend does not support return `AT_ERROR`.

## Persistence and security

With `CONFIG_RZI_STORAGE=y`, C and AT share the
[LoRaWAN settings](../api/storage.md#shared-lorawan-configuration) for
credentials, activation, band, public/private sync word, LBT parameters,
confirmed-uplink default, retry setting, NetID fallback and channel mask.
The C API also stores optional CSMA settings. Select a Zephyr settings
backend such as NVS for persistence.

`CONFIG_RZI_AT_NVM=y` enables storage and also saves AT-owned settings,
including the `AT+NWM` preference. An AT build without this option can
still persist shared LoRaWAN settings when RZI Storage is enabled.
Class, ADR, DR and the MAC request policies are runtime choices.

<a id="factory-reset"></a>

### Factory reset

Use `AT+JOIN=0` and wait for `OK` before issuing `ATR` or `AT+FACTORY`
while joining or joined. If leave reports `AT_BUSY_ERROR`, retry it after
the current radio operation.

Both reset commands preserve the factory serial number (`rzi/sn`) and
run the registered reset handlers. A successful reset
returns `OK` and reboots. The AT adapter restores its configured defaults
and the LoRaWAN service clears application settings. Protocol-stack
context, including DevNonce, survives. Any configured devicetree defaults
can be provisioned again at startup.

A failed reset leaves the device running. `ATR` reports `AT_ERROR`.
`AT+FACTORY` maps the first failing handler's error to an AT status,
including `AT_BUSY_ERROR` when LoRaWAN is busy. Some AT settings can
already have changed. Resolve the failure and repeat the reset. The
[LoRaWAN clear marker](../api/storage.md#security-and-reset-limits)
allows an interrupted deletion to finish on the next settings access
after reboot.

### Credential readback

Credential read commands intentionally match RUI3 and expose keys in plaintext.
Products that require secret readout protection must enforce it in their
adapter access policy or replace the credential command package. Zephyr
settings/NVS does not encrypt values by itself.
