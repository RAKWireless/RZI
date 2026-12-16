# FUOTA

Status: implemented

RZI owns update state, image read, and optional MCUboot installation. Clock
Synchronization, Remote Multicast Setup, and Fragmentation run in LoRa
Basics Modem, which supports a separate GenAppKey for multicast.

See also: [lorawan-backends.md](backends.md),
[boot.md](../architecture/boot.md).

`CONFIG_RZI_LORAWAN_FUOTA` depends on `CONFIG_RZI_MCUBOOT_DUAL_SLOT` when
MCUBoot is enabled. `rak4631/nrf52840/rzi` and `rak3372_f` select it.
`rak3172/stm32wle5xx/rzi` is single-slot and cannot.

## Device-side flow

The application owns OTAA join and periodic uplinks, and observes progress
with `rzi_fuota_register_callbacks()`. Protocol and reassembly run
automatically when `CONFIG_RZI_LORAWAN_FUOTA=y`:

```text
rzi_init() -> automatic rzi_fuota_init()
  -> init returns -> application requests OTAA join -> JOINED
  -> start ALCSync and request MAC DeviceTime
  -> periodic uplink (ChirpStack advances unicast steps from this)
  -> FPort 202 / 200 / 201 handled transparently by the backend
  -> FragSessionSetupReq selects the store from the descriptor
  -> 0x00000000 erases slot1; 0x304B4152 (bytes 52 41 4B 30, ASCII RAK0)
     erases fuota_delta; any other value is rejected
  -> Class C multicast writes reconstructed bytes into the selected partition
  -> sample pauses business and log uplinks throughout reception and installation
  -> after reconstruction, verify the optional 32-byte @RAK trailer in place
  -> wait for the natural multicast timeout (SESSION_ENDED)
  -> original Class A: attempt one empty unconfirmed uplink with no FPort every 5 seconds
  -> original Class C: confirm the multicast group stopped, restore unicast RXC and listen
  -> local FragStatusAns transmission or exchange deadline, then wait for radio idle
  -> rejected header on this path: erase the candidate, persist the refusal and reboot on the current image
  -> accepted full image: request MCUboot TEST; delta: restore slot1, then request MCUboot TEST
  -> reboot; normal application and log uplinks resume on the new boot
```

The two time sources are intentional: LBM uses valid MAC DeviceTime for
multicast scheduling when available and otherwise uses ALCSync time. RZI
logs the two synchronization results separately.

If a JOINED subscriber leaves the network, FUOTA skips clock synchronization
for that session. Leave does not wait for FUOTA callbacks to return. The
dispatcher resets FUOTA to IDLE when it processes the leave notification.
Pending keepalives cannot send on a new session before its JOINED is handled.

This flow uses the optional `process_needed` callback. Sample main calls
`rzi_fuota_process()` when woken. While waiting for the window to end, the
sample may sleep according to board PM policy. Its periodic business
interval does not drive the exchange. A successful transfer callback can
precede TEST and leaves business and log transmission paused.

Full images and RAK0 packages follow the same status exchange on header success
or refusal. The service keeps the precise refusal reason for the FPort 101
report after rejoin. Only accepted delta packages reach patch restoration.

For original Class A, the 35-second deadline starts at the natural multicast
timeout. For original Class C, it starts once the modem successfully restores
unicast RXC after timeout. A failure to stop multicast or restore the class
ends the round with an error. Only a FragStatusAns transmitted for this round
during the exchange can finish it early. Pending control traffic or a busy
radio delays the final action. During this Class C exchange, a standalone FPort 201
status request on unicast RXC schedules the fragmentation task immediately.
The task submits the status answer for timed TX 200 ms after launch.

Incomplete reception also enters the status exchange. When it ends, the
sample saves the failure, requests a reboot without a swap and reports the
result after rejoining. If persistence fails, the service stays up and
reports the error to the application.

Provision AppKey with `rzi_lorawan_set_app_key()` and the separate
ChirpStack Gen App Key with `rzi_lorawan_set_gen_app_key()`. On USP,
GenAppKey falls back to AppKey when unset. Applications do not construct
private backend join configurations.

## ChirpStack configuration

1. Device profile → Application layer, enable:
   - Application Layer Clock Synchronization **v1**
   - Remote Multicast Setup **v1**
   - Fragmented Data Block Transport **v1**
2. Match the expected uplink interval to the application (15 seconds for this sample). ChirpStack checks unicast
   step completion on that interval; a longer interval looks like a stall
   in Multicast Setup. For fragmentation-status acceptance testing, use a
   dedicated 15-second profile and record the actual interval with the result.
3. Fill the device OTAA keys: AppKey and Gen App Key.
4. Create a FUOTA deployment:
   - Multicast group type: **Class C**
   - Use one active window per DUT and let it expire naturally. Configure the
     server to request fragmentation status after the multicast session timeout
     (`AFTER_SESSION_TIMEOUT`). The sample starts polling at the natural end on original Class A.
     Allow 30 seconds for the request plus one 5-second scheduling interval.
     A busy radio or pending control answer defers installation until idle.
   - Let ChirpStack compute fragment size and multicast timeout. EU868
     DR2, DR3 and DR4 yield 48, 112 and 219 byte fragments
   - Keep redundant fragments at or below 200. That is about 20% at DR4,
     10% at DR3 and 4.5% at DR2
5. Upload the file to send. For protocol bring-up use
   `samples/lorawan/fuota/test_payload/rzi-fuota-test.bin` (4096 bytes,
   ASCII `RZI1` at the start). That is not bootable firmware. For MCUboot
   installation, switch to a signed image.

Device firmware must select the same package versions:

```
CONFIG_RZI_LORAWAN_FUOTA=y
CONFIG_LORA_BASICS_MODEM_FUOTA_V1=y
```

Optional RZI knobs (see `zephyr/Kconfig.lorawan`):

- `CONFIG_RZI_LORAWAN_FUOTA_KEEPALIVE_INTERVAL_S` — automatic one-byte
  unicast keepalive. Default `0` (off); the application should send its
  own periodic uplinks.
- `CONFIG_RZI_LORAWAN_FUOTA_KEEPALIVE_PORT` — LoRaWAN port used by the
  keepalive uplink when the interval is non-zero.
- `CONFIG_RZI_LORAWAN_FUOTA_HW_VERSION` — 32-bit hardware version reported
  to FMP.

If the ChirpStack device profile uses v2, switch to
`CONFIG_LORA_BASICS_MODEM_FUOTA_V2=y`.

ChirpStack core FUOTA does **not** use the Firmware Management Protocol
(TS006). LBM still builds FMP by default; it only runs when the network
server sends FPort 203.

## Image capacity

USP writes the reassembled bytes into the partition selected by the
fragmentation descriptor. Descriptor 0 uses the MCUboot secondary slot
(`slot1` / `image-1`). Descriptor `0x304B4152` is the little-endian value of
the bytes `52 41 4B 30` (ASCII `RAK0`); it uses `fuota_delta` (32 KiB at
`0x36000` on RAK3372-F). With delta support enabled, the installer applies
the stored patch to the running image and writes the signed result to slot1. A file
whose fragment span exceeds the selected partition is rejected. The context
partition is no longer the firmware image store.

The decoder caps one session at `FRAG_MAX_NB` fragments of at most
`FRAG_MAX_SIZE` bytes, and the number of lost fragments at
`FRAG_MAX_REDUNDANCY`. The sample sets these to 4438, 242 bytes and 200
fragments. On EU868 the fragment sizes are 48 bytes at DR2, 112 at DR3 and 219 at DR4.
The padded span must fit the partition, including any package trailer. The 200-fragment redundancy cap is
about 20% of a DR4 session, 10% of DR3 and 4.5% of DR2; a 20% cap at DR2
does not fit in 64 KB RAM. A slot1 upload must be a signed MCUboot image.
The service derives the logical image or patch length from its format, reads
the optional trailer there, and validates it when present. It initiates the
test upgrade automatically. Applications providing `process_needed` keep
calling the service from their application thread. Applications without the
callback passively wait for FragStatusAns or the deadline. The LoRaWAN
dispatcher then handles the installation.

Without `CONFIG_IMG_MANAGER`, installation returns `-RZI_ERR_NOT_SUPPORTED`.
`rzi_fuota_read_image()` can still read the stored bytes from the partition
selected for that session.

`rak3172/stm32wle5xx/rzi` is single-slot (no `image-1`), so
`CONFIG_RZI_LORAWAN_FUOTA` cannot be selected. `rak3372_f` places
`image-1` on the on-module MX25L400 (208 KiB, same size as `image-0`).
RAK3372-F defaults to MCUboot scratch swap. By default, `rzi_init()` confirms
a trial image after service initialization. The FUOTA sample sets
`CONFIG_RZI_MCUBOOT_DEFER_CONFIRM=y` to reconcile the update journal and
join the network before confirming the trial. A reset before confirmation
allows MCUboot to restore the previous image.
A whole-image upgrade needs
enough fragments for the signed image and must fit in the secondary slot
with the MCUboot trailer. If the installed bootloader or partition layout
is unknown, use the matching merged image before testing updates.
See the [RAK3372-F flash layout](../architecture/boot.md#rak3372-f-flash-layout).

## Public API

See `include/rzi/lorawan/fuota.h`:

- `rzi_fuota_register_callbacks()`
- `rzi_fuota_process()` (application thread, after a `process_needed` wake)
- `rzi_fuota_init()`
- `rzi_fuota_get_status()`
- `rzi_fuota_get_round()`
- `rzi_fuota_set_device_code()`
- `rzi_fuota_plain_reboot_pending()`
- `rzi_fuota_set_expected_size()` (optional override; the backend reports
  reassembly length, and MCUboot images are measured automatically)
- `rzi_fuota_read_image()`
- `rzi_fuota_uplink_allowed()`
- `rzi_fuota_apply()` (used by the service after a reconstructed session)

Reference sample: `samples/lorawan/fuota`.
