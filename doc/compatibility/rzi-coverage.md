# RZI API and backend coverage

Status: implemented

The [API design guide](../api-design/index.md) explains why each RUI3 group became
a public API, moved to another service, stayed in AT, or was omitted.
The [SDK migration guide](sdk-migration.md) covers changes between RZI
snapshots. The [RUI3 mapping](rui3-mapping.md) covers RUI3-to-RZI migration.
This page indexes RZI signatures and describes USP support.

Public C surface that corresponds to the RUI3 C service
(`service_lora*`). Headers are the ABI. This page is the function index,
backend coverage, and C-level gap versus RUI3. AT grammar and events are
in [at-command-compatibility.md](at-commands.md).

See also: [lorawan-api.md](../api/lorawan.md),
[at-command-compatibility.md](at-commands.md),
[lora-api.md](../api/raw-lora.md).

## Purpose

These signatures are the RZI LoRaWAN ABI. Unsupported operations return
`-RZI_ERR_NOT_SUPPORTED`. The reference behavior is the RUI3 C service and C AT
implementation, not `component/rui_v3_api/RAKLorawan.*`. OTAA/ABP credentials are `rzi_lorawan_get/set_*` inputs to
`rzi_lorawan_join()`. The backend owns join retries and their timing. Confirmation defaults belong to the shared LoRaWAN service. Last-payload
readback stays in the AT package; native clients copy DOWNDATA in callbacks.
P2P/FSK is `include/rzi/lora/lora.h`, not this ABI.

Read `tx_power` as an LBM byte and cast to `int8_t` for signed dBm.
USP reads TX power, RX and join-accept windows and RX2 settings
from the modem. Their setters return `-RZI_ERR_NOT_SUPPORTED`. USP duty-cycle enable uses the modem debug control and can
be read back. `query_tx_possible()` returns `0` when `size` fits the current data
rate. Class B ping-slot periodicity is 0–7. US915 and AU915 use a
[72-channel mask](../api/lorawan.md#channel-selection). The setter accepts
five or six words and saves the selection for the next join. Both getters
need at least five words. The live getter requires initialization and can
differ from the saved mask after a network update.

## `include/rzi/lorawan/lorawan.h`

Core lifecycle, network, channel, last-downlink RSSI/SNR, and Class B.
`rzi_lorawan_callbacks.on_event` reports all public asynchronous results,
including LinkCheck, DeviceTime, and Class B state changes.

```c
int rzi_lorawan_register_callbacks(const struct rzi_lorawan_callbacks *callbacks);
int rzi_lorawan_unregister_callbacks(const struct rzi_lorawan_callbacks *callbacks);
int rzi_lorawan_set_region(enum rzi_lorawan_region region);
int rzi_lorawan_set_join_backoff_bypass(bool enabled);
int rzi_lorawan_get_join_backoff_bypass(bool *enabled);
int rzi_lorawan_get_confirmed(bool *enabled);
int rzi_lorawan_set_confirmed(bool enabled);
int rzi_lorawan_get_retries(uint8_t *count);
int rzi_lorawan_set_retries(uint8_t count);
int rzi_lorawan_set_net_id(uint32_t net_id);
int rzi_lorawan_clear_settings(void);
int rzi_lorawan_get_dev_eui(uint8_t *eui, size_t len);
int rzi_lorawan_set_dev_eui(const uint8_t *eui, size_t len);
int rzi_lorawan_get_app_eui(uint8_t *eui, size_t len);
int rzi_lorawan_set_app_eui(const uint8_t *eui, size_t len);
int rzi_lorawan_get_app_key(uint8_t *key, size_t len);
int rzi_lorawan_set_app_key(const uint8_t *key, size_t len);
int rzi_lorawan_get_nwk_key(uint8_t *key, size_t len);
int rzi_lorawan_set_nwk_key(const uint8_t *key, size_t len);
int rzi_lorawan_get_gen_app_key(uint8_t *key, size_t len);
int rzi_lorawan_set_gen_app_key(const uint8_t *key, size_t len);
int rzi_lorawan_get_dev_addr(uint32_t *dev_addr);
int rzi_lorawan_set_dev_addr(uint32_t dev_addr);
int rzi_lorawan_get_nwk_skey(uint8_t *key, size_t len);
int rzi_lorawan_set_nwk_skey(const uint8_t *key, size_t len);
int rzi_lorawan_get_app_skey(uint8_t *key, size_t len);
int rzi_lorawan_set_app_skey(const uint8_t *key, size_t len);
int rzi_lorawan_get_activation(enum rzi_lorawan_activation *mode);
int rzi_lorawan_set_activation(enum rzi_lorawan_activation mode);
int rzi_lorawan_join(void);
int rzi_lorawan_leave(void);
int rzi_lorawan_send(uint8_t port, const uint8_t *data, size_t size,
                     enum rzi_lorawan_message_type type);
int rzi_lorawan_send_tracked(uint8_t port, const uint8_t *data, size_t size,
                             enum rzi_lorawan_message_type type, uint32_t *id);
int rzi_lorawan_get_prejoin_result(struct rzi_lorawan_prejoin_result *result);
int rzi_lorawan_set_class(enum rzi_lorawan_class device_class);
int rzi_lorawan_is_joined(bool *joined);
uint32_t rzi_lorawan_get_capabilities(void);

int rzi_lorawan_get_region(enum rzi_lorawan_region *region);
int rzi_lorawan_get_class(enum rzi_lorawan_class *device_class);
int rzi_lorawan_get_adr(bool *enabled);
int rzi_lorawan_set_adr(bool enabled);
int rzi_lorawan_get_data_rate(enum rzi_lorawan_data_rate *data_rate);
int rzi_lorawan_set_data_rate(enum rzi_lorawan_data_rate data_rate);
int rzi_lorawan_get_tx_power(uint8_t *tx_power);
int rzi_lorawan_set_tx_power(uint8_t tx_power);
int rzi_lorawan_get_duty_cycle(bool *enabled);
int rzi_lorawan_set_duty_cycle(bool enabled);
int rzi_lorawan_get_rx1_delay(uint32_t *delay_ms);
int rzi_lorawan_set_rx1_delay(uint32_t delay_ms);
int rzi_lorawan_get_rx2_delay(uint32_t *delay_ms);
int rzi_lorawan_set_rx2_delay(uint32_t delay_ms);
int rzi_lorawan_get_rx2_data_rate(enum rzi_lorawan_data_rate *data_rate);
int rzi_lorawan_set_rx2_data_rate(enum rzi_lorawan_data_rate data_rate);
int rzi_lorawan_get_rx2_frequency(uint32_t *frequency_hz);
int rzi_lorawan_set_rx2_frequency(uint32_t frequency_hz);
int rzi_lorawan_get_join_accept_delay1(uint32_t *delay_ms);
int rzi_lorawan_set_join_accept_delay1(uint32_t delay_ms);
int rzi_lorawan_get_join_accept_delay2(uint32_t *delay_ms);
int rzi_lorawan_set_join_accept_delay2(uint32_t delay_ms);
int rzi_lorawan_get_public_network(bool *enabled);
int rzi_lorawan_set_public_network(bool enabled);
int rzi_lorawan_get_lbt(bool *enabled);
int rzi_lorawan_set_lbt(bool enabled);
int rzi_lorawan_get_lbt_rssi(int16_t *rssi_dbm);
int rzi_lorawan_set_lbt_rssi(int16_t rssi_dbm);
int rzi_lorawan_get_lbt_scan_time(uint32_t *time_ms);
int rzi_lorawan_set_lbt_scan_time(uint32_t time_ms);

int rzi_lorawan_get_channel_mask(uint16_t *mask, size_t words);
int rzi_lorawan_get_active_channel_mask(uint16_t *mask, size_t words);
int rzi_lorawan_set_channel_mask(const uint16_t *mask, size_t words);

int rzi_lorawan_get_last_rssi(int16_t *rssi_dbm);
int rzi_lorawan_get_last_snr(int8_t *snr_db);
int rzi_lorawan_get_protocol_version(const char **version);
int rzi_lorawan_get_net_id(uint32_t *net_id);
int rzi_lorawan_get_dev_nonce(uint16_t *dev_nonce);
int rzi_lorawan_query_tx_possible(size_t size);
int rzi_lorawan_is_busy(bool *busy);

int rzi_lorawan_get_ping_slot_periodicity(uint8_t *periodicity);
int rzi_lorawan_set_ping_slot_periodicity(uint8_t periodicity);
int rzi_lorawan_request_ping_slot_info(void);
int rzi_lorawan_get_beacon_frequency(uint32_t *frequency_hz);
int rzi_lorawan_get_beacon_time(uint32_t *gps_time);
int rzi_lorawan_get_beacon_data_rate(enum rzi_lorawan_data_rate *data_rate);
int rzi_lorawan_get_beacon_gateway(struct rzi_lorawan_beacon_gateway *gateway);
int rzi_lorawan_get_class_b_state(enum rzi_lorawan_class_b_state *state);
int rzi_lorawan_stop_class_b(void);
```

Link control (no RUI3 equivalent; LoRa Basics Modem controls):

```c
int rzi_lorawan_get_adr_profile(enum rzi_lorawan_adr_profile *profile);
int rzi_lorawan_set_adr_profile(enum rzi_lorawan_adr_profile profile,
                                const uint8_t *distribution);
int rzi_lorawan_get_nb_trans(uint8_t *nb_trans);
int rzi_lorawan_set_nb_trans(uint8_t nb_trans);
int rzi_lorawan_get_adr_ack(uint8_t *limit, uint8_t *delay);
int rzi_lorawan_set_adr_ack(uint8_t limit, uint8_t delay);
int rzi_lorawan_set_join_data_rates(const uint8_t *distribution);
int rzi_lorawan_get_duty_cycle_status(int32_t *time_ms);
int rzi_lorawan_get_join_backoff(uint32_t *remaining_s);
int rzi_lorawan_get_csma(bool *enabled);
int rzi_lorawan_set_csma(bool enabled);
int rzi_lorawan_get_csma_params(struct rzi_lorawan_csma_params *params);
int rzi_lorawan_set_csma_params(const struct rzi_lorawan_csma_params *params);
int rzi_lorawan_get_lost_connection_count(uint16_t *count);
int rzi_lorawan_get_no_downlink_threshold(uint16_t *uplinks);
int rzi_lorawan_set_no_downlink_threshold(uint16_t uplinks);
int rzi_lorawan_get_crystal_error(uint32_t *ppm);
int rzi_lorawan_set_crystal_error(uint32_t ppm);
int rzi_lorawan_send_empty(bool with_port, uint8_t port,
                           enum rzi_lorawan_message_type type);
```

`get_last_rssi` (dBm) and `get_last_snr` (whole dB) use the latest application
downlink. `get_protocol_version` comes from the selected backend. USP builds
`"LoRaWAN 1.0.4 (LBM <firmware>)"` from `lora_basics_modem_version.h`.
The query works before initialization and in modem test mode.

## LinkCheck and DeviceTime (`lorawan.h`)

```c
int rzi_lorawan_get_link_check_mode(enum rzi_lorawan_link_check_mode *mode);
int rzi_lorawan_request_link_check(enum rzi_lorawan_link_check_mode mode);
int rzi_lorawan_get_device_time_enabled(bool *enabled);
int rzi_lorawan_request_device_time(bool enabled);
int rzi_lorawan_get_network_time(struct rzi_lorawan_network_time *time);
```

An enabled LinkCheck or DeviceTime policy submits an immediate request.
A rejected submission preserves the previous policy. An accepted one-shot
LinkCheck leaves the automatic policy disabled. The callback receives
`RZI_LORAWAN_EVENT_LINK_CHECK` or `RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME`.
Network time uses the GPS epoch.

## `include/rzi/lorawan/multicast.h`

```c
int rzi_lorawan_add_multicast_session(const struct rzi_lorawan_multicast_session *session);
int rzi_lorawan_remove_multicast_session(uint32_t dev_addr);
int rzi_lorawan_get_multicast_count(size_t *count);
int rzi_lorawan_get_multicast_session(size_t index,
                                      struct rzi_lorawan_multicast_session *session);
int rzi_lorawan_list_multicast_sessions(struct rzi_lorawan_multicast_info *sessions,
                                         size_t capacity, size_t *count);
int rzi_lorawan_clear_multicast_sessions(void);
```

Groups are 0–3. `group_id` of `-1` allocates the next free slot. Listed
sessions omit keys.

## `include/rzi/lorawan/certification.h`

```c
int rzi_lorawan_get_certification_mode(bool *enabled);
int rzi_lorawan_set_certification_mode(bool enabled);
int rzi_lorawan_get_certification_port_enabled(bool *enabled);
int rzi_lorawan_set_certification_port_enabled(bool enabled);
```

## `include/rzi/lorawan/fuota.h`

FUOTA coordination stays Kconfig-gated (`CONFIG_RZI_LORAWAN_FUOTA`). See
[fuota.md](../api/fuota.md).

```c
int rzi_fuota_process(bool *poll);
int rzi_fuota_register_callbacks(const struct rzi_fuota_callbacks *callbacks);
int rzi_fuota_init(void);
int rzi_fuota_get_status(struct rzi_fuota_status *status);
bool rzi_fuota_plain_reboot_pending(void);
int rzi_fuota_set_device_code(uint8_t device_code);
int rzi_fuota_get_round(struct rzi_fuota_round *out);
bool rzi_fuota_uplink_allowed(void);
int rzi_fuota_set_expected_size(size_t size);
int rzi_fuota_read_image(size_t offset, void *buffer, size_t size);
int rzi_fuota_apply(void);
```

## Backend coverage

Public facades always compile except FUOTA. Capability bits cover Class B,
Class C, multicast, and FUOTA. A NULL operation still returns
`-RZI_ERR_NOT_SUPPORTED`.

| Group | USP / LBM |
|---|---|
| Join / send / class | OTAA, ABP, Class A; Class B/C per LBM Kconfig |
| ADR, DR, public network, LBT | Yes |
| Link control (ADR profile, NbTrans, ADR ACK, CSMA, duty-cycle status, …) | Yes (CSMA with `CONFIG_LORA_BASICS_MODEM_CSMA`, switch and parameters saved separately with storage) |
| TX power, RX / join windows | Read-only from LBM |
| Duty-cycle enable | `smtc_modem_debug_set_duty_cycle_state()`; read via the modem state |
| Channel mask (US915 / AU915) | Yes (`usp/0003` patch) |
| RSSI / SNR | Core downlink cache |
| Protocol version | `"LoRaWAN 1.0.4 (LBM <firmware>)"` from `lora_basics_modem_version.h` |
| `query_tx_possible` / `is_busy` | TX size and busy |
| NwkKey | Both operations return `-RZI_ERR_NOT_SUPPORTED` on LoRaWAN 1.0.4. Use AppKey for 1.0.4. |
| DevNonce | Read the current LBM counter. The write API and its LLEXT export were removed. |
| Class B ping-slot / state | Yes, including beacon frequency, DR, time and gateway queries with Class B enabled. |
| LinkCheckReq / DeviceTimeReq | Yes |
| Multicast 0–3 | Requires `CONFIG_LORA_BASICS_MODEM_MULTICAST`. Class B accepts periodicity 0–7. Class C ignores it. |
| Certification | With `CONFIG_LORA_BASICS_MODEM_CERTIFICATION`, the modem exposes separate [mode and FPort 224 controls](../api/lorawan.md#certification-commands-on-fport-224). Both must be enabled to accept new commands. |
| FUOTA | When `CONFIG_RZI_LORAWAN_FUOTA` |

The [AT reference](at-commands.md) lists the available commands.
The active channel mask, join-backoff switch and separate FPort 224
permission have no AT query. `-RZI_ERR_NOT_SUPPORTED` becomes `AT_ERROR`.

## Out of this ABI

Do not add these as `rzi_lorawan_*`:

- last confirm status — AT `CFS` (confirmation/retry policy uses the shared configuration API)
- last received payload buffer — AT `RECV`; C uses `downlink`
- work-mode switch to P2P/FSK — `rzi_lora_*`
- sleep / suspend / resume — `rzi_power_*`
- LPTP, LmHandler, LoRaMac types
- channel RSSI scan (`ARSSI`)

## RUI3 C coverage

RUI3 source of truth: `component/service/lora/service_lora*.h`.
Out of product scope for RAK4631 / RAK3372: cellular, bootloader-only
commands, and transparent / binary API modes. See [AT command compatibility](at-commands.md)
for the STM32 and Nordic `AT+UID=?` queries.

| Status | Meaning |
|---|---|
| present | Same capability exists |
| limited | Exists, with a documented subset or different model |
| AT-only | RUI3 has a C getter/setter; RZI keeps it in AT / `join()` |
| missing | In RUI3 product firmware, not in RZI |
| out of scope | Other SKU or bootloader |

| Group | RUI3 | RZI | Status | Note |
|---|---|---|---|---|
| Lifecycle | `service_lora_init` | `rzi_init` and `rzi_lorawan_set_region` | present | Explicit region selection after shared startup |
| Lifecycle | `service_lora_get/set_band` | `rzi_lorawan_get/set_region` | limited | No EU433 / LA915 enum |
| Lifecycle | `service_lora_region_isActive` | — | missing | No public “region compiled in?” probe |
| Lifecycle | `service_lora_set_lora_default` | `rzi_lorawan_clear_settings`; `ATR` / `AT+FACTORY` | limited | Clears persisted service settings; reboot to reload defaults |
| Credentials | `get/set` AppEUI, AppKey, DevEUI, DevAddr, NwkSKey, AppSKey | `rzi_lorawan_get/set_*` | present | AppEUI is the JoinEUI. GenAppKey is separate. OTAA DevAddr, NwkSKey, and AppSKey are read from the stack after join |
| Credentials | `get/set_nwk_id` | `rzi_lorawan_get/set_net_id` | limited | OTAA reads the active NetID. ABP uses the configured fallback. |
| Credentials | `get_McRoot_key` | — | missing | `AT+MCROOTKEY=?` returns AppKey. There is no derived McRootKey getter. |
| Join / send | `service_lora_join` | `rzi_lorawan_join` / `rzi_lorawan_leave` | partial | Leave stops retries or ends the session. The backend owns retry policy. |
| Join / send | `get/set_njm`, `get_njs` | `rzi_lorawan_get/set_activation`; `rzi_lorawan_is_joined` | present | `AT+NJM` maps 0/1 onto the activation enum |
| Join / send | `get/set_nwm` | `rzi_lora_set_modulation`; AT `NWM` | AT-only | Dual-service preference selects P2P modulation and preserves the LoRaWAN session |
| Join / send | `get/set_retry`, `get/set_cfm`, `get_cfs` | `rzi_lorawan_get/set_retries`, `get/set_confirmed`, AT `CFS` | limited | RETY stores a preference only. CFS remains AT-owned. |
| Join / send | `get/set_join_start`, `auto_join*` | `rzi_lorawan_join` / `rzi_lorawan_leave` | partial | AT keeps the input format. The three trailing policy fields are ignored. |
| Join / send | `service_lora_send` | `rzi_lorawan_send` | present | C passes the message type explicitly. `AT+SEND` uses the shared confirmation default. |
| Join / send | `get_last_recv` | AT `RECV` | AT-only | |
| Join / send | `service_lora_lptp_send` | AT `LPSEND` | missing | LPSEND is one frame, max 242, not LPTP |
| Network | ADR, class, DR, PNM | matching `rzi_lorawan_get/set_*` | present | |
| Network | DCS | `rzi_lorawan_get/set_duty_cycle` | present | Reads and configures the USP modem state. |
| Network | TXP | `rzi_lorawan_get/set_tx_power` | limited | Read-only on USP |
| Network | `get_real_class_from_stack` | `rzi_lorawan_get_class` | limited | USP returns the pending class or A before activation, then queries the modem. |
| Network | RX1/RX2 delays, RX2 DR/freq, JN1/JN2 | matching getters/setters | limited | Read-only on USP |
| Network | LBT / RSSI / scantime | matching getters/setters | present | |
| Network | `get/set_linkcheck` | `get_link_check_mode`, `request_link_check` | present | Read or change the automatic policy. |
| Network | `get/set_timereq` | `get_device_time_enabled`, `request_device_time` | present | Read or change the automatic policy. |
| Network | `query_txPossible`, `isbusy` | `query_tx_possible`, `is_busy` | present | The size check submits no packet. Read the busy flag only on success. |
| Network | `get/set_DevNonce` | `get_dev_nonce` | limited | Read the current LBM counter only. |
| Network | `systemMaxRxError` | — | missing | Internal RX-window calibration |
| Channels | mask | `channel_mask` | limited | US915 / AU915; applied at the next join |
| Channels | C only | `rzi_lorawan_get_active_channel_mask` | present | MAC-enabled US915 / AU915 channels after initialization |
| Channels | CHE | `channel_mask` | limited | US915 / AU915. Each block 1–8 selects eight 125 kHz channels and its paired 500 kHz channel. |
| Channels | CHS | — | unsupported | Reads and writes return `AT_ERROR` and preserve the mask. |
| Info | RSSI, SNR, version | matching getters | present | C and AT report SNR in whole dB. |
| Info | ARSSI | — | missing | Channel RSSI scan not provided |
| Class B | ping slot, beacon freq/time/DR, BGW, state, force stop | matching getters/setters | present | |
| Class B | `get_local_time` UTC text | `get_network_time` / AT `LTIME` | limited | GPS seconds, not RUI UTC string |
| MAC | recv/join/send/linkcheck/timereq callbacks | `rzi_lorawan_register_callbacks` | present | |
| Cert | `certification`, `IsCertPortOn` | `set_certification_mode`, `set_certification_port_enabled` | present | |
| Multicast | add / remove / list / clear | `rzi_lorawan_*_multicast_session` | present | Live group status, including pending Class B groups. Keys omitted. |
| Power | `suspend` / `resume` | — | missing | Thread sleep and system power policy do not directly suspend or resume the radio. |
| FUOTA | RUI LmHandler FUOTA packages | `rzi_fuota_*` | limited | ChirpStack dual-slot, not LoRa Alliance FUOTA |
| P2P | `p2p_init/config/send/recv` | `rzi_lora_set_modulation/set_config/send/receive` | present | USP runs P2P as RAC transactions below LoRaWAN priority |
| P2P | freq/SF/BW/CR/preamble/power/IQ/sync/CAD/FSK | `rzi_lora_get/set_config` | present | |
| P2P | `check_runtime_*` validators | inside `set_config` | missing | No standalone validator APIs |
| P2P | crypto enable/key/IV | `config.encrypt/key/iv` | limited | XOR of key+IV, not AES-CTR |
| P2P | `p2p_encrpty` / `decrpty` | — | missing | No public AES helpers |
| P2P | send / recv callbacks | `rzi_lora_register_callbacks` | present | |
| P2P | `register_send_CAD_cb` | — | missing | No dedicated CAD-send callback |
| P2P | `get/set_public_network` | `config.sync_word` | limited | No separate P2P public-network flag |
| P2P | `get/set_symbol_timeout` | `config.symbol_timeout` | present | No AT command |
| P2P | `get/set_fix_length_payload` | `config.fixed_length` | present | No AT command |
| P2P | `get_radio_stat` | — | missing | No “radio busy” P2P getter |
| Test | TRSSI, TTONE, TTX, TRX, TOFF, CW | `rzi_lora_test_*` | present | |
| Test | `get/set_tconf` | `get/set_config` | limited | Six P2P fields, not RUI long TCONF |
| Test | `tth` | `test_tx` | limited | No frequency hopping |
| Test | `trth` | `test_rx` | limited | RUI is random TX hop; RZI is RX |
| Test | `set_dr/txp_for_trth` | — | missing | |

C API still missing if the goal is parity with `service_lora*`:

- LPTP (`service_lora_lptp_send`)
- `region_isActive`, `systemMaxRxError`, derived McRootKey readback
- channel RSSI scan (`ARSSI`)
- P2P AES encrypt/decrypt helpers, CAD-send callback, `get_radio_stat`,
  standalone `check_runtime_*`
- Radio-test hopping (`TCONF` hop fields, `TTH`/`TRTH` as RUI implements them)

Intentional: last confirm status / last payload stay AT-only; `LPSEND` is not LPTP;
P2P encrypt is XOR; EU433 / LA915 are not regions.
