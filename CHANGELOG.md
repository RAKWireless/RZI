# Changelog

## V0.1.0 - Unreleased

<!-- Replace Unreleased with the actual release date when publishing. -->

### Added

- Read P2P receive drops with `rzi_lora_get_rx_drops()`.
  Set `CONFIG_RZI_LORA_USP_RX_QUEUE_SIZE` to
  tune P2P receive buffering.

- USP accepts one-shot ADR, fixed uplink DR and supported Class
  settings before OTAA or ABP. USP also supports ADR profiles, NbTrans and
  Class B ping-slot periodicity in capable builds. The JOINED callback can
  read per-setting results with `rzi_lorawan_get_prejoin_result()`.

### Changed

- AT dispatch and help now use static command groups. Replace `rzi_at_register()`
  with `rzi_at_init(&io, commands, count)` or `rzi_at_uart_init(uart, commands, count)`.
  Pass `NULL, 0` for built-ins alone. Remove `CONFIG_RZI_AT_MAX_COMMANDS` and
  `CONFIG_RZI_AT_MAX_EXTENSIONS` from application configurations.
- USP now reports the build-time LBM version through `rzi_lorawan_get_protocol_version()`.
  The first query during modem test mode now succeeds instead of returning `-RZI_ERR_BUSY`.
- Call `rzi_init()` once to prepare all enabled radio services. Replace
  `rzi_lorawan_init(region)` with `rzi_lorawan_set_region(region)` and
  `rzi_lora_init(modulation)` with `rzi_lora_set_modulation(modulation)`.
  Remove service-level stop and deinit calls. Leave the network, stop RX
  or stop a test explicitly. Registered callbacks remain in place.
- During an OTAA attempt, leave returns busy through the receive windows.
  Cancel before launch or between retries. End the pending activation or
  active session before changing region.


- The P2P `rx_done` callback now receives SNR in whole dB. Use the signed
  value directly. The `+EVT:RXP2P` format and units stay the same.
- LoRaWAN reads and clears only registered settings in `lorawan`. If a test
  device has credentials or radio settings only in the old `rzi` namespace,
  provision them again through the C API or AT. The old records remain in
  flash until erased separately.

- LoRaWAN now reports SNR in whole dB. Use `snr_db` in downlink and LinkCheck
  results and read `rzi_lorawan_get_last_snr()` directly. Remove any division
  by four in the application. Fractional values truncate toward zero.

- Remove `CONFIG_RZI_LORAWAN_DOWNLINK_QUEUE_SIZE` from application configs.
  The LoRaWAN dispatcher now reads the USP FIFO directly through the backend.
  One DOWNDATA notification can deliver several frames before the next event.
  Copy any payload you need after the callback returns.

- Pending Class B and regional duty-cycle updates now deliver only the latest
  value. Each event type has independent storage for its first result.
  `CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE` now sizes additional results.
- `rzi_lorawan_is_busy()` can return false before TXDONE reaches subscribers.
  Wait for TXDONE or the corresponding AT `+EVT` before the next uplink.
  The periodic sample starts its interval when it receives TXDONE.

- Dual-service AT firmware can exchange ordinary LoRa or FSK P2P packets
  between uplinks on one LoRaWAN session. NWM selects the P2P preference.
  Scripts can continue after OK on the same serial connection. Exclusive
  radio tests require the device to leave the network first. TOFF releases
  exclusive mode so that the host can request JOIN immediately.

- Applications using `AT+JOIN` must call `rzi_init()` before starting AT.
  The AT package no longer allocates a dedicated 4 KiB initialization stack.

- RAK3172 and RAK3372-F follow the RAK19007 LED aliases, with `led0` for
  green (PA0) and `led1` for blue (PA1). RAK3372-F also uses the labels
  `Green LED` and `Blue LED` and retains the `&led1` and `&led2` node labels.
- RAK3172 (RZI) and RAK3372-F default to SysTick as the system timer and
  the LSE-clocked RTC for low-power wakeup. Both boards disable LPTIM1 and
  offer STOP1 and STOP2 to the system power policy. Applications default to
  system PM and a 512-byte idle stack. MCUboot keeps system PM off and the
  Zephyr default 256-byte idle stack.
- RAK3372-F defaults I2C2, SPI1 and the AES accelerator to disabled.
  Applications using these peripherals can enable them in a devicetree overlay.
- RAK3172 and RAK3372-F use HSI16 and the receive FIFO on LPUART1 for
  115200-baud wakeup from STOP. Applications inherit this board configuration.
- LinkCheck, PingSlotInfo and DeviceTime callbacks report their answer status
  through `event->link_check.status`, `event->class_b_ping_slot_info.status`
  and `event->lorawan_mac_time.status` respectively, matching LBM's event
  members. LinkCheck also carries its answer data in `event->link_check`.
- `rzi_lorawan_get_state()` reports NOT_READY (0) for the former STOPPED and
  STARTING states, and NOT_JOINED (2) for the former READY and JOINING states.
  Applications that need to track a pending request can use the return from `join()` and
  the JOINED notification. JOINED retains its numeric value of 4.

### Removed

- Removed `RZI_LORAWAN_EVENT_RESET`, `RZI_LORAWAN_EVENT_ERROR`, `event->reset.count`
  and `event->error`. Remaining event numbers are unchanged.
- Removed `event->missed_events` from LoRaWAN callbacks. Enable `CONFIG_LOG`
  to diagnose modem event loss and missing downlink frames.
- Removed `rzi_lorawan_get_event_stats()`, `struct rzi_lorawan_event_stats` and
  `rzi_lorawan_get_dropped_event_mask()`. RZI logs event loss internally.

### Fixed

- Cancellation and leave discard stale queued JOINFAIL and JOINED results.
  JOINED and TXDONE have independent slots even when repeated results fill the queue.
  FUOTA builds also retain the return to idle and transfer completion.
- A rejected send can no longer change the confirmation policy of a pending
  uplink. A confirmed send without an ACK reports `SEND_CONFIRMED_FAILED`
  and clears `AT+CFS`.

- Align the periodical uplink sample's Class B logs with modem readiness:
  `READY` and `NOT_READY`.
- Stop generating a Class B acquisition event when USP accepts a class change.
  Use the return value to check acceptance and wait for `ACTIVE` to detect
  readiness. The public Class B enum values are unchanged.
- Only schedule automatic per-uplink MAC requests after the backend accepts
  the uplink.
- Log missing downlinks only when the modem FIFO has fewer frames than indicated.
- Distinguish ALCSync and MAC DeviceTime in FUOTA logs.
- Accept `AT+CLASS=B` or `AT+CLASS=C` on supported backends before joining
  and apply the selection after a successful join. A deferred class change
  failure is reported separately from the join result.

### Known issues

### Upgrade notes

- Replace `rzi_lorawan_cancel_join()` with `rzi_lorawan_leave()` and rebuild
  applications and LLEXT extensions. The old symbol has been removed.
  Leave stops pending retries and also ends a session that has just joined,
  even if the application has yet to receive JOINED. Call it only when both
  outcomes are acceptable. An idle service returns success. An uninitialized
  service returns `-RZI_ERR_NOT_READY`.

- Remove reads of `event->missed_events`, update the callback fields below and
  rebuild LoRaWAN applications and extensions. Status values are unchanged.

  | Previous field | Current field |
  | --- | --- |
  | `class_b_status.status` or `class_b` | `class_b.state` |
  | `test_mode_status.status` or `test_mode_status` | `test_mode.status` |
  | `regional_duty_cycle.status` or `duty_cycle_limited` | `regional_duty_cycle.limited` |
  | `no_downlink.status` or `no_downlink` | `no_downlink.reason_mask` |

  The reason mask is a `uint8_t`. Test each `RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_*`
  bit independently with `&` because both reasons can apply to one event.

- Use `event->txdone` in place of `event->tx` (including its `status` and
  `error` fields). Use `event->txdone.message_type` to distinguish a
  confirmed uplink without an ACK from an unconfirmed uplink.

- Remove `CONFIG_RZI_LORAWAN_INIT_TIMEOUT_MS` from application configurations.
  USP now reads the modem's startup RESET during shared initialization instead
  of waiting for a later event. Applications using either USP radio service
  must now call `rzi_init()` successfully at boot, before starting LoRaWAN,
  raw LoRa, or their AT command worker. Service initialization no longer
  starts the shared engine implicitly.
- Delete RESET and ERROR cases and remove calls to the LoRaWAN event statistics
  and dropped-event mask getters. Check `rzi_init()` for startup failures.
  Handle JOINFAIL without reading a payload. Keep checking `event->txdone.error`
  on TXDONE. Use a deadline when waiting for asynchronous results.

- Product LoRaWAN and raw LoRa builds use USP. Applications that selected
  the Zephyr radio backends must remove those selections and use the board's
  USP transceiver binding. See the [backend migration guide](doc/api/backends.md#migrating-an-existing-zephyr-backend-build).
