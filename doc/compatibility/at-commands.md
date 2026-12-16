# AT command compatibility

Status: implemented

Normative list of AT commands this tree actually registers, and how they
differ from RUI3.

See also: [at-framework.md](../api/at-framework.md),
[storage-api.md](../api/storage.md),
[RZI API and backend coverage](rzi-coverage.md).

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
- `AT?` lists every registered command and its help text.
- `ATE` toggles input echo; `ATE?` returns help.
- `ATZ?` returns help; `ATZ` performs a cold reboot.
- `ATR?` returns help; `ATR` erases RZI AT settings and reboots.
- `AT+VER?` returns help; `AT+VER=?` returns
  `AT+VER=RZI_<version>_<board>`. The value is RZI-specific, as firmware version
  strings are product-specific in RUI3 as well.
- `AT+FIRMWAREVER`, `AT+CLIVER`, `AT+APIVER` report `RZI_VERSION_STRING`.
- `AT+HWMODEL` reports `CONFIG_BOARD`; `AT+HWID` reports `CONFIG_SOC`.
- `AT+SN` and `AT+FSN` report a serial derived from `hwinfo` when available.
- `AT+ALIAS` stores an operator name (max 16 characters).
- `AT+BUILDTIME`, `AT+REPOINFO`, `AT+BOOTVER`, `AT+DEBUG`.
- `AT+FACTORY` restores persisted AT settings and reboots.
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

These commands are compatible with RUI3 and call `rzi_lorawan_get/set_*`.
Values are hexadecimal, MSB first.

- `AT+DEVEUI`: read or write the 8-byte DevEUI.
- `AT+APPEUI`: read or write the 8-byte JoinEUI. The `APPEUI` name is retained
  for RUI3 compatibility.
- `AT+APPKEY` and `AT+NWKKEY`: read or write the same 16-byte root key
  (1.0.x AppKey / 1.1 NwkKey), not the ABP network session key.
- `AT+GENAPPKEY`: provision the separate root key for multicast derivation.
  If never set, the next OTAA join uses APPKEY for both slots.

Example:

```text
AT+DEVEUI=1122334455667788
AT+APPEUI=0102030405060708
AT+APPKEY=00112233445566778899AABBCCDDEEFF
```

### Network mode and region

- On dual-service firmware, `AT+NWM=0` selects LoRa for ordinary P2P,
  `2` selects FSK, and the default `1` permits LoRa P2P on demand.
  LoRaWAN remains available with each preference. Changing modulation or returning
  to 1 ends the previous receive window. Existing scripts should wait for the command
  response and continue on the same connection. The board stays running.
  With AT NVM enabled, the preference survives reboot. A LoRaWAN-only image
  rejects a P2P selection with `AT_ERROR`.
- `AT+BAND` is compatible with limits. RZI accepts RUI3 band numbers 1 through
  11: CN470, RU864, IN865, EU868, US915, AU915, KR920, and AS923 groups 1
  through 4. EU433 (`0`) and LA915 (`12`) are not exposed by the current RZI
  LoRaWAN region API.
- The region must be selected before the LoRaWAN service starts. A later write
  returns `AT_BUSY_ERROR`.

### Activation and class

- `AT+NJM` is compatible with limits. OTAA (`1`) and ABP (`0`) are accepted
  by the USP backend. `AT+NJM` saves
  activation mode; it does not initiate activation or probe an ABP flag.
- `AT+NJS=?` is compatible and returns `AT+NJS=0` or `AT+NJS=1`.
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

### Uplink, confirmation, and downlink

Confirmation and receive behavior are compatible with RUI3 for Class A:

- `AT+CFM=0|1` selects unconfirmed or confirmed uplinks.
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

Asynchronous events are:

```text
+EVT:TX_DONE
+EVT:SEND_CONFIRMED_OK
+EVT:SEND_CONFIRMED_FAILED
+EVT:RX_1:<rssi>:<snr>:UNICAST:<port>:<payload>
```

### Network, channel, and last-downlink info

These commands call the public `rzi_lorawan_*` APIs while the LoRaWAN service
is active. A backend that does not implement the operation returns
`AT_ERROR` (`-RZI_ERR_NOT_SUPPORTED`). Timing commands use seconds on the AT wire and
milliseconds in the C API.

- `AT+ADR`, `AT+DR`, `AT+PNM`
- `AT+LBT`, `AT+LBTRSSI`, `AT+LBTSCANTIME`
- `AT+LINKCHECK` (`0` disabled, `1` once, `2` every uplink)
- `AT+TIMEREQ`
- `AT+RSSI`, `AT+SNR`
- `AT+PGSLOT`, `AT+BFREQ`, `AT+BTIME`, `AT+BGW`
- `AT+LTIME` reports GPS seconds (`LTIME: GPS <seconds>`), not RUI3 UTC text
- `AT+ADDMULC`, `AT+RMVMULC`, `AT+LSTMULC` (listed sessions omit keys)
- `AT+CERTIF`
- `AT+DEVADDR`, `AT+NWKSKEY`, `AT+APPSKEY`, `AT+NETID`, `AT+MCROOTKEY`
- `AT+RETY` stores 0 through 7 as shared confirmed-uplink retry policy
- `AT+LPSEND=<port>:<ack>:<hex>` sends one frame up to
  `RZI_LORAWAN_MAX_PAYLOAD`; it is not RUI3 LPTP segmentation

`AT+DR` accepts only the uplink data rates the backend reports for the current
region (LoRa Basics Modem: `smtc_modem_get_enabled_datarates()`).

`AT+DCS` enables or disables the regional duty-cycle limit. On USP, disabling
calls `smtc_modem_debug_set_duty_cycle_state(false)`. Enabling returns
`AT_ERROR` until the regional bands exist. A query reports the limit as off
while the modem has fully disabled it or suspended it internally.

The following commands stay registered for RUI3 command-set compatibility but
always return `AT_ERROR` (`-RZI_ERR_NOT_SUPPORTED`) on every current backend.
LoRa Basics Modem takes these values from the regional parameters and network
MAC commands and has no application override:

- `AT+TXP`
- `AT+RX1DL`, `AT+RX2DL`, `AT+RX2DR`, `AT+RX2FQ`, `AT+JN1DL`, `AT+JN2DL`

`AT+MASK`, `AT+CHE` and `AT+CHS` follow RUI3 for US915 and AU915.
They return `AT_ERROR` for every other band, including CN470. LBM's
CN470 is the RP002 plan, which switches between four sub-plans of 48 or 64
channels, so RUI3's 96-channel numbering does not apply. The commands work
before `AT+JOIN`, are stored, and take effect at the next join. A channel mask
from the network (LinkADRReq) replaces them until the following join.

- `AT+MASK=XXXX`: bit b (0–7) enables 125 kHz channels 8b–8b+7 and 500 kHz
  channel 64+b; bit 8 enables 500 kHz channels 64–71. `0000` enables every
  channel. A read reports `01FF` when every channel is enabled.
- `AT+CHE=n[:n…]`: n = 1–8 enables 125 kHz channels 8(n-1)–8(n-1)+7, n = 9
  enables 64–71, `0` enables every channel. A read lists fully enabled groups,
  or groups with any enabled channel when none is full.
- `AT+CHS=<Hz>`: restricts uplinks to one channel; `0` enables every channel.
  A read returns 0 unless exactly one channel is enabled.

Class B and class C commands (`AT+CLASS=B|C`, `AT+PGSLOT`, `AT+BFREQ`,
`AT+BTIME`, `AT+BGW`) and multicast commands return `AT_ERROR` when the image
does not enable `CONFIG_LORA_BASICS_MODEM_CLASS_B`, `_CLASS_C`, or
`_MULTICAST`. `samples/at` enables all three.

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
start shared continuous receive. `TRTH` accepts the legacy hop parameters
and listens on the configured frequency. `TRSSI`, `TTONE`, `CW`, `TTX`
and `TTH` use exclusive test mode when supported. An active join or joined
session returns `AT_BUSY_ERROR`. To run one of these tests, explicitly leave
with `AT+JOIN=0` first. During the test, JOIN and ordinary P2P requests
return busy. `AT+TOFF` stops a test receiver or exits exclusive mode. On OK,
a provisioned device can issue `AT+JOIN` immediately and wait for `+EVT:JOINED`.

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

With `CONFIG_RZI_STORAGE=y`, the public LoRaWAN service stores credentials,
activation, band, confirmed uplink mode, retry policy, configured NetID,
and channel masks through Zephyr settings. AT and C APIs
share this storage and restore path. `CONFIG_RZI_AT_NVM` additionally persists
AT-owned system settings and enables RZI_STORAGE. The application must select
and configure a settings backend, normally NVS. `ATR` deletes these values
and restores devicetree defaults after reboot. The service reads radio settings
only from the [LoRaWAN namespace](../api/storage.md#shared-lorawan-configuration).

Credential read commands intentionally match RUI3 and expose keys in plaintext.
Products that require secret readout protection must enforce it in their
adapter access policy or replace the credential command package. Zephyr
settings/NVS does not encrypt values by itself.
