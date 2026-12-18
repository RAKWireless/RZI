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
rzi_init() -> register callbacks -> set region and credentials -> join() -> JOINED -> send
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

Before and during join, `rzi_lorawan_get_class()` returns the pending class
or Class A if none was requested. Reading it neither consumes the request
nor activates the Class C power lock. After activation, USP queries the modem.
A query error leaves the output unchanged.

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
| Public or private sync word | `rzi_lorawan_get/set_public_network` | `PNM` |
| Listen before talk | `rzi_lorawan_get/set_lbt` | `LBT` |
| LBT threshold in dBm | `rzi_lorawan_get/set_lbt_rssi` | `LBTRSSI` |
| LBT duration in ms | `rzi_lorawan_get/set_lbt_scan_time` | `LBTSCANTIME` |
| CSMA switch | `rzi_lorawan_get/set_csma` | C only |
| CSMA parameters | `rzi_lorawan_get/set_csma_params` | C only |
| Default confirmation mode | `rzi_lorawan_get/set_confirmed` | `CFM` |
| Retry policy, 0–7 | `rzi_lorawan_get/set_retries` | `RETY` |
| Configured NetID fallback | `rzi_lorawan_get/set_net_id` | `NETID` |
| Credentials, activation, channel mask | Existing credential/join/channel APIs | Corresponding commands |

Storage errors propagate to both API and AT callers. Setters update the
RZI configuration cache after a successful save. For parameters applied to the
modem first, a failed save triggers rollback.
A central schema in `src/lorawan/lorawan_settings.c` owns keys, defaults,
validation, and the reset manifest. The service reads only the `lorawan`
namespace. First reads validate and cache values without writing defaults.
Invalid values return an error. Setters skip writes of unchanged cached values.
Use the service APIs to keep the cache consistent. A zero channel mask clears
the channel restriction.

`rzi_init()` loads the saved region or a board-compatible default. Use
`rzi_lorawan_get_region()` to read the saved selection before startup or the
actual modem region once initialized. To select a different region, call
`rzi_lorawan_set_region()` before joining. The service applies the new
region before saving it. A failed save rolls the modem back. If rollback
also fails, set a valid region successfully before joining.

The public/private network setting (`AT+PNM`), LBT and CSMA require an initialized service.
RZI reads the current value, applies the change, then saves it if storage
is enabled. A modem error prevents the save. A failed save restores the
previous value. If that rollback fails, join and uplink submission return
`-RZI_ERR_NOT_READY` until the affected setter succeeds or startup restores
the saved configuration. Other successful setters cannot clear this error.

On startup, absent settings leave modem defaults intact. The service restores
the public/private sync word after region selection and after a region rollback.
The service restores LBT threshold and duration before the enable switch.
Toggling LBT preserves both parameters. Changing either parameter preserves
the other and the modem bandwidth. Clearing settings removes the saved
overrides. Reboot to restore the modem defaults.

With `CONFIG_LORA_BASICS_MODEM_CSMA`, the switch and the parameter group
are saved independently when RZI storage is enabled. Both counts must be
1–6 even when backoff is off. Changing the switch preserves the group.
Startup restores the group before the switch. Builds without CSMA skip
these keys and return `-RZI_ERR_NOT_SUPPORTED` for CSMA operations.

`rzi_lorawan_send()` still accepts an explicit confirmed/unconfirmed type;
call `get_confirmed()` when the application wants the stored default. `RETY`
remains stored policy only, as before: it does not implement backend retries
or replace `NbTrans`.

`rzi_lorawan_get_net_id()` reads the 24-bit NetID received in the current
OTAA Join-Accept, including zero. Before initialization, after leave, during
ABP or when the backend has no NetID query, it uses the stored fallback.
A missing fallback returns `-RZI_ERR_NO_DATA`. Modem errors propagate.
`rzi_lorawan_set_net_id()` only updates the fallback. Reading a session
leaves that setting and the stored root keys unchanged.

`rzi_lorawan_clear_settings()` clears the idle modem's EUIs, root keys,
unicast session keys and DevAddr before deleting registered `lorawan` settings.
Before backend startup only storage and caches need clearing. While joining
or joined, leave first or the call returns `-RZI_ERR_BUSY`. A modem error
prevents deletion. If storage fails, retry the clear before reading or writing
saved settings again. On restart, the first settings access completes any
[marked deletion](storage.md#security-and-reset-limits) before using saved values.
Reboot after success to reload application defaults.
AT factory reset delegates to this API.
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

rzi_init(); /* Check each return value before continuing. */
rzi_lorawan_register_callbacks(&callbacks);
rzi_lorawan_set_region(RZI_LORAWAN_REGION_EU_868);
rzi_lorawan_set_dev_eui(dev_eui, sizeof(dev_eui));
rzi_lorawan_set_app_eui(app_eui, sizeof(app_eui));
rzi_lorawan_set_app_key(app_key, sizeof(app_key));
rzi_lorawan_set_activation(RZI_LORAWAN_ACTIVATION_OTAA);
rzi_lorawan_join();
```

Call `rzi_init()` once at boot. It prepares all enabled radio services.
Retry the same call on startup failure. Repeating a successful call preserves
the current session, settings, subscriptions and pending results.

- Configure the region while idle. An accepted join request (including the
  first scheduling delay and retry intervals), an active session or an
  exclusive test makes `rzi_lorawan_set_region()` return `-RZI_ERR_BUSY`.
  The rejected change leaves the previous selection intact.
- Cancel the request or leave the session explicitly before changing region.
  Check that leave succeeded, then set the region and request a new join when
  needed. Changing region never starts a join.
- For development tests only, configure the join backoff override after
  initialization. It has its own modem constraints.

### Checking activation

The public lifecycle getter and its enum have been removed. Use
`rzi_lorawan_is_joined(&joined)` in thread context to read the modem's
session status. Move queries from an ISR to a worker. Check the return
code before reading `joined`. An uninitialized service returns
`-RZI_ERR_NOT_READY`. A successful query with `joined == false` covers both
an idle device and one still trying to join.

A successful `join()` return means the request was accepted. During activation
another join request and changes to supported prejoin settings return
`-RZI_ERR_BUSY`. `JOINFAIL` reports one failed attempt while the backend
manages retries.

The modem can report an active session before the service has applied prejoin
settings. Wait for `RZI_LORAWAN_EVENT_JOINED` and check the prejoin result
before sending the first uplink.

### Join-backoff status

Use `rzi_lorawan_get_join_backoff_bypass(&enabled)` to read the modem's
current switch. USP initializes it to false on each boot. Repeating
`rzi_init()` on a running service preserves the switch. Changing certification
mode can also change the switch. Reading it leaves the retry policy untouched.

After `rzi_init()` returns, applications may query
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

Call `rzi_init()` before setting DevEUI, AppEUI (JoinEUI), AppKey
or GenAppKey. Applications that previously provisioned these before startup
must move those calls after initialization. While joining or joined, call
`rzi_lorawan_leave()` first. Otherwise the setters return `-RZI_ERR_BUSY`.

Each change updates only the affected backend fields before RZI saves
the corresponding setting. For example, changing AppEUI updates JoinEUI
alone. Startup restores the complete set. A normal join reuses it.
With `CONFIG_RZI_STORAGE`, startup restores the saved identity and root keys.
Without storage, changes last until reboot. DevEUI and AppEUI getters read
the saved configuration before initialization and the modem once ready.
They return `-RZI_ERR_NO_DATA` for missing identifiers. A modem read error
leaves the output unchanged. AppKey and GenAppKey getters read committed
RZI settings. On LoRaWAN 1.0.4, AppKey supplies the LBM network key and,
until GenAppKey is configured, the LBM application key. GenAppKey updates
only the application key.

LoRaWAN 1.0.4 has no independent NwkKey. Valid calls to
`rzi_lorawan_get_nwk_key()` and `rzi_lorawan_set_nwk_key()` return
`-RZI_ERR_NOT_SUPPORTED` without changing the output buffer, modem or
storage. Migrate former alias calls to `rzi_lorawan_get_app_key()` and
`rzi_lorawan_set_app_key()`.

On failure RZI restores the affected fields. A failed rollback blocks
OTAA join with `-RZI_ERR_NOT_READY` until the affected fields are repaired
or startup restores the saved credentials. Updating an unrelated field
does not clear this error. Reconfigure credentials after clearing settings. Normal OTAA join uses the
installed credentials. ABP still applies DevAddr, NwkSKey and AppSKey together
at activation.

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
| Initialization incomplete | `-RZI_ERR_NOT_READY` |
| Initialized and idle | Success without calling the backend |
| Before the first attempt or between attempts | Cancel the pending request. No further Join-Request for this activation. |
| Attempt running, including TX, RX1, RX2 and the gaps between them | `-RZI_ERR_BUSY`. This attempt continues. Retry cancellation during the next waiting interval. |
| Joined | End the session and return to idle on success. |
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

On LoRaWAN 1.0.4 use `AT+APPKEY`. Both reads and writes of `AT+NWKKEY`
return `AT_ERROR`.
Use `AT+GENAPPKEY` or `rzi_lorawan_set_gen_app_key()` to provision an
independent ChirpStack GenAppKey before join.

Credential setters copy their input before returning. A return of `0` from
`rzi_lorawan_join()` only means the backend accepted the request.
`RZI_LORAWAN_EVENT_JOINED` means network activation finished.
`RZI_LORAWAN_EVENT_JOINFAIL` reports one failed attempt without a payload.
LBM controls subsequent retries.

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

- `RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE`: `event->regional_duty_cycle.limited` is true while regional
  duty-cycle limits block transmission, false when they lift;
- `RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD`: `event->no_downlink.reason_mask` holds
  `RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_ADR_BACKOFF_END` and/or
  `RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD` after too many uplinks without a
  downlink (see `rzi_lorawan_set_no_downlink_threshold()`). Both bits can be set.
  Test each reason independently with `&`.

### MAC request results

`rzi_lorawan_request_link_check()` and `rzi_lorawan_request_device_time()`
commit a new automatic request policy only after the modem accepts the
immediate request. If it fails, the previous policy continues on subsequent
uplinks. A successful one-shot LinkCheck leaves the policy disabled. Disabling
either policy sends no request. An unanswered request was already accepted
and does not roll back the policy.

The event type selects the payload. The `status` field of each MAC request
result uses `RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED` or
`RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED`, matching LBM's values.

- `RZI_LORAWAN_EVENT_LINK_CHECK` uses `event->link_check.status`. The remaining
  `link_check` fields are valid when the network answered. If
  the backend cannot read the answer data, RZI logs the failure and skips
  the callback. A missing callback leaves the result unknown.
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

### LBM to RZI event mapping

Remove any switch case for the former `RZI_LORAWAN_EVENT_TEST_MODE` and
references to `event->test_mode.status`. Its event ID 9 stays reserved.
Regional duty cycle and no-downlink notifications retain IDs 10 and 11.
[Raw radio tests](raw-lora.md) use RAC independently of LCTT.

The RZI names in the middle column omit the RZI_LORAWAN_EVENT_ prefix.

| USP/LBM source | RZI LoRaWAN event | Delivery |
| --- | --- | --- |
| SMTC_MODEM_EVENT_RESET | Internal | The platform consumes this event without notifying applications. |
| SMTC_MODEM_EVENT_TEST_MODE | Internal | LBM handles LCTT radio tests internally. The public dispatcher ignores this event. |
| SMTC_MODEM_EVENT_JOINED | JOINED | The modem reports successful activation. |
| SMTC_MODEM_EVENT_JOINFAIL | JOINFAIL | Each failed attempt has no payload. LBM controls retries. |
| SMTC_MODEM_EVENT_TXDONE | TXDONE | The USP result maps to SENT, CONFIRMED, or NOT_SENT. |
| SMTC_MODEM_EVENT_DOWNDATA | DOWNDATA | The dispatcher reads each available frame through the USP backend. |
| SMTC_MODEM_EVENT_LINK_CHECK | LINK_CHECK | `link_check` carries the answer data when available. RZI logs a read failure and skips the result. |
| SMTC_MODEM_EVENT_LORAWAN_MAC_TIME | LORAWAN_MAC_TIME | The modem reports the DeviceTime answer status. |
| SMTC_MODEM_EVENT_CLASS_B_PING_SLOT_INFO | CLASS_B_PING_SLOT_INFO | The modem reports the PingSlotInfo answer status. |
| SMTC_MODEM_EVENT_CLASS_B_STATUS | CLASS_B_STATUS | `event->class_b.state` reports changes. USP maps LBM READY to ACTIVE and NOT_READY to IDLE. Selecting Class B does not emit a progress event; the queried state remains IDLE until ready. Switching from ready Class B to A or C, including via `stop_class_b()`, reports IDLE. The intermediate enum values are retained for compatibility but USP does not emit them. |
| SMTC_MODEM_EVENT_REGIONAL_DUTY_CYCLE / SMTC_MODEM_EVENT_NO_DOWNLINK_THRESHOLD | REGIONAL_DUTY_CYCLE / NO_DOWNLINK_THRESHOLD | USP reports the modem status or threshold reasons. |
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

USP reads the following values from LBM after service initialization. These
queries leave the modem state and RZI storage unchanged.

| Getter suffix | Result |
| --- | --- |
| `get_rx1_delay`, `get_rx2_delay` | Current RX1 delay in ms and that delay plus 1000 ms |
| `get_join_accept_delay1`, `get_join_accept_delay2` | Regional first join window in ms and that delay plus 1000 ms |
| `get_rx2_data_rate`, `get_rx2_frequency` | Current RX2 data-rate index and frequency in Hz |
| `get_tx_power` | Raw `uint8_t` from `lorawan_api_next_power_get()`. Cast to `int8_t` for signed dBm. |
| `get_dev_nonce` | Current LBM counter, including 0 and 65535. Reading never increments it. |

The seven power and window setters still return `-RZI_ERR_NOT_SUPPORTED`.
DevNonce is read-only. Clearing application settings preserves the counter.
The DevNonce setter and its LLEXT export were removed. Remove calls to
that setter and rebuild affected applications and extensions.

With `CONFIG_LORA_BASICS_MODEM_CLASS_B`, `get_beacon_data_rate` returns
the regional index. `get_beacon_frequency` reports a network override,
the fixed regional frequency or the next hopping frequency in Hz. Hopping
without a scheduled beacon or synchronized time returns `-RZI_ERR_NO_DATA`.

`get_beacon_time` reads GPS seconds from the available beacon in the current
session. `get_beacon_gateway` checks the gateway CRC separately and returns
raw 24-bit coordinates or network and gateway IDs. Missing or invalid data
returns `-RZI_ERR_NO_DATA`. A bad gateway field leaves a valid time readable.
See [LoRaWAN 1.0.4 beacon fields](https://read.uberflip.com/i/1428395-ts001-1-0-4-lorawan-l2-1-0-4-specification/67).

### Channel selection

US915 and AU915 use one 72-channel uplink mask. The core stores the mask
with the credentials (key `chmask`) and passes it to the backend at the
next join. USP applies the selection through the `usp/0003` LBM patch.

The fixed-frequency uplink getter and setter have been removed from the
C API and LLEXT exports. Rebuild extensions that used those symbols after
switching to channel groups. An upgrade preserves the stored mask, even
if a previous firmware version selected a single channel. To clear that
restriction, use the all-channel mask below or `AT+MASK=0000`.

To migrate from the removed sub-band calls, select channels with
`rzi_lorawan_set_channel_mask()` and compare the saved mask returned by
`rzi_lorawan_get_channel_mask()` with the desired selection. For sub-band
*n* (1 through 8), enable eight consecutive channels starting at
`8 * (n - 1)` and the 500 kHz channel `63 + n`. For example, sub-band 2
selects channels 8–15 and 65, equivalent to `AT+CHE=2` or `AT+MASK=0002`.

```c
const uint16_t mask[] = {0xff00, 0, 0, 0, 0x0002};
int rc = rzi_lorawan_set_channel_mask(mask, ARRAY_SIZE(mask));
```

The C setter stores exactly the selected channels. Only group commands
expand a block to include its paired 500 kHz channel. Firmware upgrades
preserve the saved bits. To add the paired channel to an older selection,
write the group again. To restore all channels, pass
`{0xffff, 0xffff, 0xffff, 0xffff, 0x00ff}`.

| US915 / AU915 query | Source | Available |
| --- | --- | --- |
| `rzi_lorawan_get_channel_mask()` | Exact saved selection for the next join | Before and after initialization |
| `AT+MASK=?` and `AT+CHE=?` | Group summary of the saved mask | Before and after join |
| `rzi_lorawan_get_active_channel_mask()` | Channels currently enabled in the MAC, including accepted LinkADRReq changes | After initialization, including before join |

Both C queries use at least five 16-bit words. Channel 0 is bit 0 of word 0
and channel 71 is bit 7 of word 4. Extra words are cleared. Other regions
return `-RZI_ERR_NOT_SUPPORTED`. The live query excludes temporary transmit
rotation and pending MAC changes. It never changes the saved selection.

### Certification commands on FPort 224

With `CONFIG_LORA_BASICS_MODEM_CERTIFICATION`, the USP certification package
accepts new FPort 224 commands only when certification mode and the port
permission are both enabled. `rzi_lorawan_get_certification_port_enabled()`
reads this permission from the modem. It defaults to enabled at service
startup and survives mode changes within that run.

Use `rzi_lorawan_set_certification_port_enabled(false)` to discard new
FPort 224 commands while certification mode continues. This leaves other
ports and previously scheduled operations alone. Enabling the port does
not start certification mode. Both port functions return
`-RZI_ERR_NOT_SUPPORTED` when the package is omitted.

### Multicast sessions

Join and select Class B or C before adding a session. To read the whole
list, pass an array of public metadata records. USP reads all four shared
group slots under one modem lock and returns entries in ascending group ID
order. A session created by a modem package such as FUOTA also appears.

```c
struct rzi_lorawan_multicast_info sessions[RZI_LORAWAN_MAX_MULTICAST_SESSIONS];
size_t count;
int rc = rzi_lorawan_list_multicast_sessions(sessions, ARRAY_SIZE(sessions), &count);

if (rc == 0) {
    for (size_t i = 0; i < count; ++i) {
        const struct rzi_lorawan_multicast_info *s = &sessions[i];
        printk("Group %u, address %08X, %s\n", (unsigned int)s->group_id, s->dev_addr,
               s->state == RZI_LORAWAN_MULTICAST_RUNNING ? "running" : "waiting for beacon");
    }
}
```

Use the group ID and address to identify a session. For example, the first
entry can have group ID 2 if slots 0 and 1 are free. Each entry includes
class, frequency in Hz, data rate, and Class B periodicity. Class C reports
periodicity zero. The list contains no key fields. Stopped groups drop out
immediately. Class A and unjoined devices report zero sessions.

Capacity is measured in entries. A short array returns `-RZI_ERR_NO_RESOURCE`
and the required count without writing any entries. Other errors preserve
both outputs. The original `rzi_lorawan_get_multicast_count()` and
`rzi_lorawan_get_multicast_session()` each read the modem independently, so
an index can change between calls. The indexed getter zeros both key arrays.

Adding a session checks the same occupied slots and addresses before writing
group credentials. For Class B, supply a periodicity of 0 through 7.
An out-of-range value returns `-RZI_ERR_INVALID` before writing credentials
or allocating a slot. Class C ignores periodicity. Removal uses the current
group address.

## 6. Callbacks and concurrency

The backend queues notifications without waiting for space. For DOWNDATA
the payload stays in the modem FIFO until the dispatcher requests it.
The dispatcher delivers events serially to a snapshot of subscribers.
With P2P enabled, the same thread also delivers raw LoRa and FSK callbacks.
Each service has its own queue. A long callback delays both services.

```text
USP/LBM callback -> private event queue -> RZI dispatcher -> subscribers
```

**Return promptly from `on_event()`.** One slow subscriber delays the others
and all later events. Never wait inside a callback for the dispatcher to
deliver another event. Copy any data you need and defer lengthy work to
another thread.

Callbacks run in thread context with both the USP/LBM `rac_api_mutex` and
the LoRaWAN session mutex released. They may call non-blocking RZI LoRaWAN APIs.
You can also call `rzi_lorawan_leave()` from a callback or another thread.
For example, a `JOINFAIL` callback can request cancellation of further
retries. Check the return value. If it returns `-RZI_ERR_BUSY`, the request
did not cancel the retries. Do not wait or loop in the callback.

If a callback successfully ends the activation, the dispatcher skips the
remaining subscribers for that activation's current `JOINED` or `JOINFAIL`
event. Leave does not wait for the dispatcher. A callback already in progress
may finish, and queued TXDONE and DOWNDATA events can still be delivered.
Leave keeps both services available.

Each public event type has room for its first pending notification. A burst
of other events cannot displace TXDONE or JOINED. Only the current activation
can deliver JOINED. FUOTA builds also reserve space for READY and each FUOTA
event kind. The dispatcher processes pending notifications
in arrival order. A DOWNDATA notification can deliver several frames.

Pending `CLASS_B_STATUS` and `REGIONAL_DUTY_CYCLE` updates of the
same type merge. The latest value takes the latest position in the order.
Merging pending states is normal and does not trigger a warning. Each recovered
downlink has its own metadata and payload.

With `CONFIG_LOG=y`, the `rzi_lorawan` module logs modem losses, invalid
results and queue overflow. The `rzi_usp` module logs modem event read errors.
For DOWNDATA, USP compares the indicated frame count with the frame just
read plus the remaining FIFO count. Only a shortfall triggers a loss warning.

`CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE` limits additional results such as
repeated JOINFAIL, MAC answers and internal notifications. Additional
TXDONE results from independent callers also consume this capacity. Once
it is exhausted, RZI drops further results needing it and logs a warning.
Set an application deadline for results you depend on. A missing TXDONE leaves
the transmission outcome unknown. Retrying may send a duplicate.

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

RZI logs a read error and ends the current drain. A subsequent modem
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
- `-RZI_ERR_ALREADY`: duplicate callback subscriber;
- `-RZI_ERR_INVALID_STATE` for an invalid operation or dependency state.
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
- `-RZI_ERR_IO`: a backend failure without a more precise error;
- `-RZI_ERR_NOT_JOINED`: uplink requested without an active session.

Check synchronous return codes at the call site. For an accepted uplink,
inspect `event->txdone.status` and `event->txdone.error` in the callback.

## 8. Backend contract

Private `src/lorawan/backend/lorawan_backend.h` defines the backend vtable
and the internal event envelope. Every backend follows LoRa Basics Modem
semantics as described in [LoRaWAN backends](backends.md).

- Provide the optional-package capability mask and the mandatory `is_busy`
  operation.
- Accept the region and event sink at startup. Apply region and backoff changes separately.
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
pointers. The core checks these at startup with `CONFIG_ASSERT`. Core public
APIs are always compiled except FUOTA, which remains Kconfig-gated.

A new backend implements the lifecycle operations and fills in the tables it
has. Applications should not have to change the public call flow.

## 9. Compatibility policy

The [SDK migration guide](../compatibility/sdk-migration.md) lists the
removed functions and types, replacement calls and LLEXT export changes.

Migrate old applications to one `rzi_init()` call and optional
`rzi_lorawan_set_region()`. Remove per-service startup and teardown calls.
Use `rzi_lorawan_leave()` to end a session and unregister callbacks explicitly
when their owners go away. Later breaking public ABI changes must:

1. Update this document and the public header;
2. Update every RZI sample, the AT service, and integrated applications;
3. Pass style checks, unit tests, and at least one real backend build;
4. State the migration in the release note.
