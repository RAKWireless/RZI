# LoRaWAN API

Status: normative

Public C contract for the RZI LoRaWAN service on USP/LBM.
The precise ABI is `include/rzi/lorawan/lorawan.h` (group 0.1.0) plus
`multicast.h`, `certification.h`, and `fuota.h`.

See also: [error-codes.md](error-codes.md),
[lorawan-backends.md](backends.md),
[fuota.md](fuota.md), [RZI API and backend coverage](../compatibility/rzi-coverage.md).

## 1. Purpose

The RZI LoRaWAN API is the stable C interface between applications and a
concrete protocol stack. Public interfaces follow these rules:

- Join, uplink and modem events follow the USP/LBM lifecycle;
- Asynchronous results use RUI3-style callbacks instead of making the
  application poll an internal queue;
- Public types do not expose USP, LoRa Basics Modem, or other backend types;
- One backend and one modem instance, with multiple independent callback
  subscribers;
- No heap. RZI copies all data that crosses threads;
- Asynchronous join/send returns report acceptance; completion arrives through
  callbacks. Synchronous getters and setters report their completed operation.

Class B, network/channel management, last-downlink RSSI/SNR, DeviceTimeReq,
and LinkCheckReq stay in the LoRaWAN service. Multicast and certification are
also service facades with dedicated public headers. FUOTA
lives under `src/lorawan/services/fuota/`. Clock Synchronization, Remote
Multicast Setup, Fragmentation, and the Firmware Management Package
required by FUOTA come from the selected backend. RZI does not copy those
package implementations.

Public facades live in `include/rzi/lorawan/`. Private backend operation
tables stay out of the public include path. Capability bits advertise Class
B, Class C, multicast, and FUOTA. A missing or NULL operation returns
`-RZI_ERR_NOT_SUPPORTED`. FUOTA remains Kconfig-gated. Raw LoRa P2P and FSK use the
separate `CONFIG_RZI_LORA` and `include/rzi/lora/lora.h`.

## 2. Relationship to Zephyr and RUI3

Configure the credentials and initialize the service before joining:

```text
set credentials -> init(region) -> join() -> JOINED -> send
```

- DevEUI, AppEUI, AppKey, GenAppKey, and ABP credentials are stored before join;
- `join()` uses those stored values and starts the backend's retry sequence;
- `send` uses a confirmed/unconfirmed message type;
- Region, activation, device class, and message type are explicit enums;
- Standard capabilities the backend does not support return `-RZI_ERR_NOT_SUPPORTED`.

RZI does not copy Zephyr's synchronous join semantics. USP/LBM join, TX, and
downlink are already asynchronous events, so RZI delivers one `on_event()`
call per queued public event. That avoids long blocks on the caller thread
and does not invent a synchronous result.

### Pre-join session settings

After initialization and before requesting activation, USP's `set_adr`, `set_adr_profile`, `set_data_rate`, `set_nb_trans`,
`set_class` and `set_ping_slot_periodicity` accept settings for the next
successful OTAA or ABP session. The last accepted uplink policy wins.
An invalid replacement leaves the previous value intact. A join in progress
returns `-RZI_ERR_BUSY`. Once joined, setters apply immediately.

The service applies the policy before NbTrans, and an explicitly supplied ping
period before Class B. Selecting B alone uses the modem's current period.
Check Class B readiness separately. Applications that need per-setting diagnostics
can call `rzi_lorawan_get_prejoin_result()` in the JOINED callback. For each bit in `requested`, read its
`errors` entry. Bits in `attempted` identify backend setter calls. A failed
dependency gives `-RZI_ERR_INVALID_STATE`. Independent settings still run.

A failed or canceled join preserves the batch. Completing the application
attempt consumes it, including any failures. Stop or reboot clears queued
settings. Leaving a session invalidates its result. A session with no
batch returns `-RZI_ERR_NO_DATA`.
Session getters report actual values. Sending, issuing MAC requests and
starting multicast still require their respective active sessions. Both
uplink APIs return BUSY while an established session awaits its batch.

## Shared configuration and persistence

The public LoRaWAN service owns shared configuration. AT commands call the
same setters and getters as C applications; they do not maintain a second
copy of radio settings. Enable `CONFIG_RZI_STORAGE=y` and select a Zephyr
settings backend (for example `CONFIG_NVS=y`, `CONFIG_FLASH_MAP=y`, and
`CONFIG_SETTINGS_NVS=y`) to retain configuration across reboots. Without
storage, the same APIs keep settings in RAM. `CONFIG_RZI_AT_NVM` is only
needed for AT-owned system settings and also enables the public storage service.

| Setting | Public API | AT command |
| --- | --- | --- |
| Region | `rzi_lorawan_get/set_region` | `BAND` |
| Default confirmation mode | `rzi_lorawan_get/set_confirmed` | `CFM` |
| Retry policy, 0–7 | `rzi_lorawan_get/set_retries` | `RETY` |
| Configured NetID fallback | `rzi_lorawan_get/set_net_id` | `NETID` |
| Credentials, activation, channel mask | Existing credential/join/channel APIs | Corresponding commands |

Storage errors propagate to both API and AT callers. All credential and shared
configuration setters commit storage before publishing a new RAM value.
A central schema in `src/lorawan/lorawan_settings.c` owns keys, defaults,
validation, and the reset manifest. The service reads only the `lorawan`
namespace. First reads validate and cache values without writing defaults.
Invalid values return an error. Setters skip writes of unchanged cached values.
Use the service APIs to keep the cache consistent. A zero channel mask clears
the channel restriction.

`rzi_lorawan_get_region()` restores the configured region before initialization.
To start with it, read the region and pass it to `rzi_lorawan_init(region)`.
An explicit `init(region)` overrides and persists that region; applications
that hardcode a region deliberately replace the saved selection.

`rzi_lorawan_send()` still accepts an explicit confirmed/unconfirmed type;
call `get_confirmed()` when the application wants the stored default. `RETY`
remains stored policy only, as before: it does not implement backend retries
or replace `NbTrans`. Configuring NetID does not change a joined network's
NetID; `get_net_id()` prefers the active session and otherwise reads the fallback.

`rzi_lorawan_clear_settings()` deletes registered credentials and settings in
`lorawan`. Reboot after success to discard runtime state and reload defaults.
The service caches are cleared after a successful reset; a join sequence in
progress returns BUSY. Partial reset failures require retry and are not an
atomic transaction across all keys. AT factory reset delegates to this API.
Protocol-stack contexts, including
DevNonce, remain owned by the backend. Other setters such as ADR, class and
P2P radio configuration retain their existing runtime-only behavior.

## 3. Lifecycle

Typical call order:

```c
static const struct rzi_lorawan_callbacks callbacks = {
    .on_event = on_event,
    .user_data = context,
};

rzi_init(); /* Shared engine first; check each return before continuing. */
rzi_lorawan_register_callbacks(&callbacks);
rzi_lorawan_set_dev_eui(dev_eui, sizeof(dev_eui));
rzi_lorawan_set_app_eui(app_eui, sizeof(app_eui));
rzi_lorawan_set_app_key(app_key, sizeof(app_key));
rzi_lorawan_set_activation(RZI_LORAWAN_ACTIVATION_OTAA);
rzi_lorawan_init(RZI_LORAWAN_REGION_EU_868);
/* init() blocks until the backend can accept a join */
rzi_lorawan_join();
```

Rules:

1. Callbacks may be registered before `init`. Doing so is recommended so
   no early event is missed;
2. `set_region` stores a region for channel-mask commands before `init`.
   `set_join_backoff_bypass` may be called only before `init`. After
   `init` both return `-RZI_ERR_INVALID_STATE`. `init` overwrites the
   stored region;
3. `init` returns `-RZI_ERR_ALREADY` while the service is active. After a
   successful `stop` or `deinit`, it may be called again;
4. `rzi_lorawan_init()` configures the backend synchronously. With USP,
   the application must have called `rzi_init()` successfully; otherwise
   service startup returns `-RZI_ERR_NOT_READY`. P2P need not be started.
   A startup error is returned to the caller and can be retried.
   Success means a join can be requested, not that the device has joined;
5. While LoRaWAN is active, USP forwards a modem `RESET` with its original count.
   It does not reconfigure the modem, change join state, or synthesize a TX completion.
   Resets before the service starts are not replayed;
6. `stop` cancels join activity, leaves the network, drains accepted uplink
   completions and callbacks, and retains configuration and subscribers.
   `deinit` additionally releases backend resources and public callback
   references. Neither operation erases persistent settings;
7. While the state is `NOT_READY`, APIs that require a ready backend return
   `-RZI_ERR_NOT_READY`.

The public lifecycle states are:

```text
NOT_READY -> NOT_JOINED -> JOINED
                 ^            |
                 +------------+
```

`rzi_lorawan_get_state()` reports `NOT_READY` before initialization, during
startup, or after stop.
Once the backend is ready, it reports `NOT_JOINED` both before activation and while
a join request is in flight. A successful `join()` return means the request was
accepted. During activation another join request and changes to supported prejoin
settings return `-RZI_ERR_BUSY`. The query is available from any context. The state is
updated before the callback for the operation that caused it. Transitions are
not delivered as callback events.

`JOINED` reports successful
activation and changes the service state to `RZI_LORAWAN_STATE_JOINED`.
`JOINFAIL` reports one failed attempt while the backend stays in
charge of retries.

`rzi_lorawan_stop()` is idempotent. It may return `-RZI_ERR_BUSY` while an
uplink or optional service owns a non-cancellable operation, and
`-RZI_ERR_NOT_SUPPORTED` when the selected backend has no safe stop primitive.
It cannot be called from a LoRaWAN callback because it waits for the dispatcher
to drain. `rzi_lorawan_deinit()` first applies the same stop contract, then
releases backend resources and clears registered application callbacks. A
failed stop or deinit preserves ownership so the caller can retry.

### Join-backoff status

After `rzi_lorawan_init()` returns, applications may query
`rzi_lorawan_get_join_backoff(uint32_t *remaining_s)` before, during, or after
joining. USP/LBM reports the remaining join-backoff restriction in seconds,
using LBM's seconds clock. An expired deadline, a joined session, or an
active bypass/certification mode returns zero. Query failures leave the
output unchanged. Backends without this operation return
`-RZI_ERR_NOT_SUPPORTED`.

The value is a snapshot, not a scheduled transmit time. It excludes random
join delay, regional channel duty cycle, radio arbitration, and application
retry delay. Zero does not imply an active join request or immediate radio
availability. Use wording such as `Join backoff remaining: N s`, rather than
`Retrying in N s`. Do not use the value to bypass the stack's scheduling.

The USP adapter uses the internal LBM
`lorawan_api_next_join_time_second_get()` getter under the modem lock.
Its prototype is checked at configure time in `lbm_checks.cmake`, so an
upstream signature change fails the build. Applications include only the
public RZI header and do not depend on LBM types or headers.

## 4. Activation

Credentials and the join mode are stored with `rzi_lorawan_set_*` /
`rzi_lorawan_set_activation()` and applied on the next `rzi_lorawan_join()`. The
backend still receives one private join configuration:

- OTAA: DevEUI, AppEUI (JoinEUI), and AppKey. AppKey is both the LoRaWAN
  1.0.x AppKey and the NwkKey. `rzi_lorawan_set_gen_app_key()` stores the
  USP/LBM GenAppKey; when it is unset, join copies AppKey into that field.
- ABP: `dev_addr`, NwkSKey, and AppSKey.

`rzi_lorawan_get_dev_addr()`, `rzi_lorawan_get_nwk_skey()`, and
`rzi_lorawan_get_app_skey()` follow RUI3. ABP returns the stored values.
OTAA returns zeros until the device has joined, then the address and
session keys from the active stack. DevAddr is host byte order; AT prints
it as big-endian hex. A secure element that cannot export keys, such as
the LR11xx crypto engine, returns `-RZI_ERR_NOT_SUPPORTED` for the two
session-key reads after an OTAA join. DevAddr is still read from the MAC.

`rzi_lorawan_join()` starts activation with the configured credentials. USP
calls LBM once and LBM schedules subsequent OTAA Join-Requests using its
regional backoff. Each LBM `JOINFAIL` is mapped to
`RZI_LORAWAN_EVENT_JOINFAIL`. A successful activation reports
`RZI_LORAWAN_EVENT_JOINED`.

Use `rzi_lorawan_leave()` to stop retrying or end an active session. If the
modem has already joined but JOINED is still queued, leave ends that session
too. After success the dispatcher skips queued JOINED and JOINFAIL events
for the old activation. A callback already running may finish.

| State when leave runs | Result |
| --- | --- |
| Service stopped or starting | `-RZI_ERR_NOT_READY` |
| Initialized and idle | Success without calling the backend |
| Joining or joined | Stop retries or end the session and return to idle on success |
| Uplink outstanding or modem busy | `-RZI_ERR_BUSY`. Retry after the operation finishes. |

Leave keeps the service initialized, so the application can call
`rzi_lorawan_join()` again without another initialization.

`rzi_lorawan_set_join_backoff_bypass()` bypasses the LBM restriction for test
setups.

USP ABP join writes DevAddr, NwkSKey, and AppSKey and becomes joined
without a Join-Request. The next OTAA join restores OTAA inside the USP
backend, because leaving the network does not. USP supports OTAA and ABP as baseline
operations. `set_activation()` validates and saves the
mode; it does not probe a backend-specific ABP support flag.
`rzi_lorawan_get_capabilities()` reports the optional packages compiled into
the selected backend. It follows the LoRa Basics Modem switches and does not
advertise baseline operations. Typical applications call the API and handle
`-RZI_ERR_NOT_SUPPORTED`.

| Backend | Capability bits | With `CONFIG_RZI_LORAWAN_FUOTA` |
|---|---|---|
| USP | Class B, Class C, and multicast when the matching `CONFIG_LORA_BASICS_MODEM_*` option is enabled | Adds FUOTA, which also selects Class B, Class C, multicast, and ALCSync |

`AT+APPKEY` and `AT+NWKKEY` address the same network root key.
Use `AT+GENAPPKEY` or `rzi_lorawan_set_gen_app_key()` to provision an
independent ChirpStack GenAppKey before join.

Credential setters copy their input before returning. A return of `0` from
`rzi_lorawan_join()` only means the backend accepted the request.
`RZI_LORAWAN_EVENT_JOINED` means network activation finished.
`RZI_LORAWAN_EVENT_JOINFAIL` identifies a failed attempt. Its
`error` is negative if the backend reported a specific error, or zero
if the reason is unavailable. USP reports zero for LBM `JOINFAIL`.

When `CONFIG_RZI_STORAGE=y`, the service persists credentials in the
`lorawan` namespace. Without storage, the values stay in RAM.

## 5. Uplink and downlink

`rzi_lorawan_send()` ports are 1 through 223. Maximum payload is
`RZI_LORAWAN_MAX_PAYLOAD`. A larger payload returns `-RZI_ERR_TOO_LARGE`,
the same code `rzi_lorawan_query_tx_possible()` uses when the current data
rate cannot carry the frame. The backend copies the payload before the
function returns. Only one outstanding uplink is allowed. A second request
returns `-RZI_ERR_BUSY`. Unjoined devices return `-RZI_ERR_NOT_JOINED`.

`RZI_LORAWAN_EVENT_TXDONE` carries a `rzi_lorawan_tx_result` in `event->txdone`,
valid for the duration of `on_event()`. Use `event->txdone.message_type` for the
confirmation policy of the accepted request and `event->txdone.status` for
the result.

- `RZI_LORAWAN_EVENT_TXDONE_CONFIRMED`: a confirmed uplink received an acknowledgment;
- `RZI_LORAWAN_EVENT_TXDONE_SENT`: the frame was sent and no acknowledgment was reported.
  This is the expected result for an unconfirmed uplink. USP can also report it
  for a confirmed uplink without an ACK.
- `RZI_LORAWAN_EVENT_TXDONE_NOT_SENT`: the uplink did not complete successfully.
  `event->txdone.error` is negative when the backend reports a failure code. USP maps
  an unsuccessful modem status to `-RZI_ERR_IO`.

Metadata and payload pointers in `RZI_LORAWAN_EVENT_DOWNDATA` are valid only
until `on_event()` returns. Subscribers that need the data later must copy it.

`rzi_lorawan_send_empty()` sends an uplink without application payload,
optionally with an FPort, for example to flush pending MAC answers or open
class A receive windows. It follows the same joined and one-outstanding-uplink
rules and completes with `RZI_LORAWAN_EVENT_TXDONE`. `rzi_lorawan_is_busy()`
reports backend activity once the service is running. The backend can be
idle while TXDONE is waiting for dispatch. Wait for TXDONE or the corresponding
AT `+EVT` before starting the next uplink. A rejected request has no TXDONE.

`enum rzi_lorawan_data_rate` names the 4-bit MAC index (0-15). The core does
not keep regional tables. `rzi_lorawan_set_data_rate()` checks the intrinsic regional uplink
rates when staging a USP preset. At application time it also checks the active
channel and dwell-time mask (`smtc_modem_get_enabled_datarates()`). Multicast data rates are checked
against 0-15 and validated by the stack.

`RZI_LORAWAN_EVENT_DOWNDATA` carries the reception metadata LoRa Basics Modem
reports: `window` (`RX1`, `RX2`, `RXC`, `RXB`, or `UNKNOWN`), `data_rate`,
`frequency_hz`, and `flags`:

- `RZI_LORAWAN_DOWNLINK_FPENDING`: the network has more data queued;
- `RZI_LORAWAN_DOWNLINK_TIME_UPDATED`: reserved downlink flag. USP reports DeviceTime through
  `RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME`;
- `RZI_LORAWAN_DOWNLINK_MULTICAST`: received in a multicast window;
  `multicast_group` holds the group index.

Two stack status events report conditions LoRa Basics Modem detects on its own:

- `RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE`: `event->regional_duty_cycle.status` is true while regional
  duty-cycle limits block transmission, false when they lift;
- `RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD`: `event->no_downlink.status` holds
  `RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_ADR_BACKOFF_END` and/or
  `RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD` after too many uplinks without a
  downlink (see `rzi_lorawan_set_no_downlink_threshold()`).

### MAC request results

The event type selects the payload. The `status` field of each MAC request
result uses `RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED` or
`RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED`, matching LBM's values.

- `RZI_LORAWAN_EVENT_LINK_CHECK` uses `event->link_check.status`. The remaining
  `link_check` fields are valid when the network answered. If
  USP/LBM reports an answer whose data cannot be read, RZI reports
  `RZI_LORAWAN_EVENT_ERROR`.
- After joining, `rzi_lorawan_request_ping_slot_info()` submits a one-shot
  PingSlotInfo request on USP builds with Class B enabled. A zero return
  means the modem accepted the request. An active backend without this
  feature returns `-RZI_ERR_NOT_SUPPORTED`.
- The USP/LBM network result arrives as
  `RZI_LORAWAN_EVENT_CLASS_B_PING_SLOT_INFO` with the answer status in
  `event->class_b_ping_slot_info.status`.
  Read `RZI_LORAWAN_EVENT_CLASS_B_STATUS` separately for Class B readiness. Setting
  the periodicity only changes the setting. Automatic Class B management
  follows LBM's own event behavior.
- The DeviceTime result arrives as `RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME` with the
  answer status in `event->lorawan_mac_time.status`.
  Use `rzi_lorawan_get_network_time()` to read the stored GPS time after an answer.

All three results use the `on_event()` subscription and dispatcher.
Backend or queue event loss continues to use the existing overflow event.

### LBM to RZI event mapping

The RZI names in the middle column omit the RZI_LORAWAN_EVENT_ prefix.

| USP/LBM source | RZI LoRaWAN event | Delivery |
| --- | --- | --- |
| SMTC_MODEM_EVENT_RESET | RESET | For resets while LoRaWAN is active, `event->reset.count` carries the modem counter. |
| SMTC_MODEM_EVENT_TEST_MODE | TEST_MODE | `event->test_mode_status.status` reports the USP radio test result. TX_DONE indicates a repetition remains, while TX_COMPLETED marks the final packet. |
| SMTC_MODEM_EVENT_JOINED | JOINED | The modem reports successful activation. |
| SMTC_MODEM_EVENT_JOINFAIL | JOINFAIL | USP reports each failed attempt with `error = 0` because LBM supplies no reason. LBM controls the retries. |
| SMTC_MODEM_EVENT_TXDONE | TXDONE | The USP result maps to SENT, CONFIRMED, or NOT_SENT. |
| SMTC_MODEM_EVENT_DOWNDATA | DOWNDATA | The dispatcher reads each available frame through the USP backend. |
| SMTC_MODEM_EVENT_LINK_CHECK | LINK_CHECK | `link_check` carries the answer data when available. Unreadable answer data is reported as ERROR. |
| SMTC_MODEM_EVENT_LORAWAN_MAC_TIME | LORAWAN_MAC_TIME | The modem reports the DeviceTime answer status. |
| SMTC_MODEM_EVENT_CLASS_B_PING_SLOT_INFO | CLASS_B_PING_SLOT_INFO | The modem reports the PingSlotInfo answer status. |
| SMTC_MODEM_EVENT_CLASS_B_STATUS | CLASS_B_STATUS | `event->class_b_status.status` reports changes. USP maps LBM READY to ACTIVE and NOT_READY to IDLE. Selecting Class B does not emit a progress event; the queried state remains IDLE until ready. Switching from ready Class B to A or C, including via `stop_class_b()`, reports IDLE. The intermediate enum values are retained for compatibility but USP does not emit them. |
| SMTC_MODEM_EVENT_REGIONAL_DUTY_CYCLE / SMTC_MODEM_EVENT_NO_DOWNLINK_THRESHOLD | REGIONAL_DUTY_CYCLE / NO_DOWNLINK_THRESHOLD | USP reports the modem status or threshold reasons. |
| Event loss or backend failure | ERROR | RZI reports source or queue overflow and backend errors. Invalid modem status values produce `-RZI_ERR_BAD_MESSAGE`. |
| RZI dispatcher queue overflow | ERROR (`-RZI_ERR_OVERFLOW`) | `rzi_lorawan_get_dropped_event_mask()` returns and clears the affected public event types as bits. The mask does not reconstruct dropped results. |
| LBM FUOTA and multicast-session progress | Separate FUOTA callbacks | The FUOTA service consumes these events when configured. See [FUOTA](fuota.md). |

## 5a. Link control

These functions map one-to-one onto LoRa Basics Modem controls. A backend
without the control returns `-RZI_ERR_NOT_SUPPORTED`.

- `rzi_lorawan_set_adr_profile()`: network-controlled ADR, the two LBM mobile
  profiles, or a custom distribution of
  `RZI_LORAWAN_DR_DISTRIBUTION_LENGTH` (16) slots. Each slot holds a data
  rate; the stack picks uniformly among slots, so the share of a data rate is
  the number of slots holding it. Slots with data rates the region does not
  allow are ignored. USP stages this setting before joining.
  `rzi_lorawan_set_adr(false)` and `rzi_lorawan_set_data_rate()` are shortcuts
  that fill every slot with one data rate;
- `rzi_lorawan_set_nb_trans()`: 1 through 15 transmissions per uplink; only
  valid while the profile is not network-controlled;
- `rzi_lorawan_set_adr_ack()`: ADR_ACK_LIMIT and ADR_ACK_DELAY, 2 through 127;
- `rzi_lorawan_set_join_data_rates()`: distribution used for Join-Requests;
  rejected with `-RZI_ERR_BUSY` while joining or joined;
- `rzi_lorawan_set_duty_cycle()`: USP enforces or fully disables the regional
  limit through `smtc_modem_debug_set_duty_cycle_state()`. Enabling returns
  `-RZI_ERR_NOT_READY` before the region has duty-cycle bands. The getter
  reports only the enforcing state; a temporary internal suspension is
  reported as disabled;
- `rzi_lorawan_get_duty_cycle_status()`: remaining regional duty-cycle budget
  in milliseconds (negative while blocked);
- `rzi_lorawan_set_csma()` / `rzi_lorawan_set_csma_params()`: LBM CSMA,
  present when `CONFIG_LORA_BASICS_MODEM_CSMA` is enabled;
- `rzi_lorawan_get_lost_connection_count()`: uplinks since the last downlink;
- `rzi_lorawan_set_no_downlink_threshold()`: uplink count that raises
  `RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD`;
- `rzi_lorawan_set_crystal_error()`: crystal error in ppm used to widen
  receive windows.

Parameters LoRa Basics Modem takes from the regional parameters and network
MAC commands stay in the header for RUI3 compatibility but return
`-RZI_ERR_NOT_SUPPORTED` on every current backend: TX power, RX1/RX2
delays, RX2 data rate and frequency, and join-accept delays. Duty-cycle
control is implemented by USP as described above.

US915 and AU915 uplink channels can be limited before join. The core stores
one 72-channel mask with the credentials (storage key `chmask`) and passes it
to the backend at the next join. `rzi_lorawan_set_sub_band()` (LoRaWAN FSB)
and `rzi_lorawan_set_fixed_channel()` both write that mask. A LinkADRReq from
the network replaces it until the next join. With USP this needs the
`usp/0003` LBM patch. CN470 and the other regions return
`-RZI_ERR_NOT_SUPPORTED`.

## 6. Callbacks and concurrency

The backend queues notifications without waiting for space. For DOWNDATA
the payload stays in the modem FIFO until the dispatcher requests it.
The dispatcher delivers events serially to a snapshot of subscribers.

```text
USP/LBM callback -> private event queue -> RZI dispatcher -> subscribers
```

Callbacks run in thread context with the USP/LBM `rac_api_mutex` released.
They may call non-blocking RZI LoRaWAN APIs.

Callbacks must return quickly and must not block for long. One slow
subscriber delays the others. Public LoRaWAN callbacks run without the
dispatcher mutex, so another thread can call `rzi_lorawan_leave()` while a
callback runs. Stop waits for in-flight delivery before returning.

Each public event type has room for its first pending notification. A burst
of other events cannot displace TXDONE or JOINED. Only the current activation
can deliver JOINED. FUOTA builds also reserve space for READY and each FUOTA
event kind. The dispatcher processes pending notifications
in arrival order. A DOWNDATA notification can deliver several frames.

Pending `CLASS_B_STATUS` and `REGIONAL_DUTY_CYCLE` updates of the
same type merge. The latest value takes the latest position in the order.
`event->missed_events` includes the modem count. Replacing a pending value
adds its count plus one, saturating at 255. For example, a pending update
with a count of two followed by one with a count of three yields six.
Local merging leaves the overflow counters and mask unchanged. Each recovered
downlink has its own metadata and bytes and a count of zero.

RZI reports events lost in its queue or inside LBM as
`RZI_LORAWAN_EVENT_ERROR` carrying `-RZI_ERR_OVERFLOW`. For DOWNDATA, USP compares the
number of indicated frames with the frame just read plus the remaining
FIFO count. Only a shortfall signals overflow. A modem read failure
produces its own error. Loss in the RZI queue also sets
bits in the mask read by `rzi_lorawan_get_dropped_event_mask()`.
`rzi_lorawan_get_event_stats()` reads cumulative counts since boot without
clearing them. `modem_missed_events` excludes DOWNDATA, `modem_missing_frames`
counts missing frames detected during FIFO reads and `queue_drops` counts
events rejected by RZI. The counters wrap at 32 bits.

`CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE` limits additional results such as
repeated JOINFAIL, MAC answers, errors and internal notifications. Additional
TXDONE results from independent callers also consume this capacity. Once
it is exhausted, further results needing it are dropped and reported.

For DOWNDATA, read `event->downlink.rssi_dbm` and `event->downlink.snr_db`
directly. The callback, `rzi_lorawan_get_last_snr()` and `AT+SNR` all report
whole dB. The USP backend converts the modem value once per frame and
truncates toward zero. For example, -2.75 dB becomes -2 dB.

USP keeps unread downlinks in its 512-byte FIFO. Frame headers and metadata
also use this space. If the next frame does not fit, the modem removes the
oldest frames until it does. RZI queues one DOWNDATA notification and reads
one frame at a time in the dispatcher. Each read releases the modem lock
before the callback. The next read reuses the same buffer after all subscribers
return. This preserves frame order. Frames arriving during a drain can be
delivered before another queued event such as TXDONE.

A read error ends the current drain and produces ERROR. A subsequent modem
notification starts another drain. Keep callbacks short so the FIFO can be
serviced promptly. Leaving the network does not explicitly flush unread frames.

The callback table, including `user_data`, is copied at registration. The
object `user_data` points to remains owned by the caller. A subscriber is
the pair of `on_event` and `user_data`. `rzi_lorawan_unregister_callbacks()`
takes a table with that same pair. Unregistration stops new dispatch
snapshots from including that subscriber, but a callback already in flight
may still run. The caller must free `user_data` only after every in-flight
callback has returned.

## 7. Error semantics

Every fallible API returns `0` or a negative `enum rzi_err`. The closed
catalog and AT mapping are in [error-codes.md](error-codes.md). LoRaWAN
uses this subset:

- `-RZI_ERR_INVALID`: invalid argument, enum, or port;
- `-RZI_ERR_ISR`: a thread-context API was called from an ISR;
- `-RZI_ERR_NOT_READY`: the service or backend is not ready;
- `-RZI_ERR_ALREADY`: repeated `init`, or the same callback subscriber;
- `-RZI_ERR_INVALID_STATE`: a setting changed after `init`;
- `-RZI_ERR_BUSY`: a conflicting asynchronous operation is already in
  flight;
- `-RZI_ERR_NOT_SUPPORTED`: the selected backend does not support the
  requested capability;
- `-RZI_ERR_NO_RESOURCE`: callback subscriber slots are full;
- `-RZI_ERR_NOT_FOUND`: callback subscriber or multicast session does not exist;
- `-RZI_ERR_NO_DATA`: no downlink, beacon, or modem time/event is available;
- `-RZI_ERR_TOO_LARGE`: the payload exceeds the API maximum or the current
  data rate;
- `-RZI_ERR_TIMEOUT`: the backend reported a timeout;
- `-RZI_ERR_OVERFLOW`: the dispatcher event queue overflowed or the stack
  dropped events;
- `-RZI_ERR_IO`: a backend failure without a more precise error;
- `-RZI_ERR_NOT_JOINED`: uplink requested without an active session.

`RZI_LORAWAN_EVENT_ERROR` reports asynchronous backend errors and event-queue
overflow. It does not replace synchronous API argument checks.

## 8. Backend contract

Private `src/lorawan/backend/lorawan_backend.h` defines the backend vtable
and the internal event envelope. Every backend follows LoRa Basics Modem
semantics as described in [LoRaWAN backends](backends.md).

- Provide the optional-package capability mask and the mandatory `is_busy`
  operation.
- Accept the region, join-backoff bypass setting and event sink at `init`.
- Copy join credentials and outgoing payloads before returning.
- Implement `base.get_downlink` when signaling DOWNDATA. Each read fills
  the dispatcher buffer and returns the unread frame count.
- Convert vendor return values to negative `RZI_ERR_*` codes.
- Send events through the service dispatcher and keep vendor objects,
  enums and thread models private.

`src/lorawan/backend/lorawan_backend.h` hangs typed ops tables on the
backend contract. A NULL table means the backend does not implement that
group; a NULL member still returns `-RZI_ERR_NOT_SUPPORTED`. The Class B,
multicast, and FUOTA capability bits stay aligned with their non-NULL
pointers; `rzi_lorawan_init()` asserts this with `CONFIG_ASSERT`. Core public
APIs are always compiled except FUOTA, which remains Kconfig-gated.

A new backend implements the lifecycle operations and fills in the tables it
has. Applications should not have to change the public call flow.

## 9. Compatibility policy

This interface replaces the early v0.1 `rzi_lorawan_init(config)` and
`rzi_lorawan_get_event()`. RZI has not published a stable 1.0 ABI, so it
does not keep compatibility wrappers that would create dual event consumers
or ambiguous semantics. Later breaking public ABI changes must:

1. Update this document and the public header;
2. Update every RZI sample, the AT service, and integrated applications;
3. Pass style checks, unit tests, and at least one real backend build;
4. State the migration in the release note.
