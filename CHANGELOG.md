# Changelog

## V0.1.0 - Unreleased

<!-- Replace Unreleased with the actual release date when publishing. -->

### Added

- USP accepts one-shot ADR, fixed uplink DR and supported Class
  settings before OTAA or ABP. USP also supports ADR profiles, NbTrans and
  Class B ping-slot periodicity in capable builds. The JOINED callback can
  read per-setting results with `rzi_lorawan_get_prejoin_result()`.

### Changed

- Dual-service AT firmware can exchange ordinary LoRa or FSK P2P packets
  between uplinks on one LoRaWAN session. NWM selects the P2P preference.
  Scripts can continue after OK on the same serial connection. Exclusive
  radio tests require the device to leave the network first. TOFF releases
  exclusive mode so that the host can request JOIN immediately.

- Applications using `AT+JOIN` must initialize LoRaWAN with
  `rzi_lorawan_init()` first. Until then the command returns `AT_ERROR`.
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

### Fixed

- Align the periodical uplink sample's Class B logs with modem readiness:
  `READY` and `NOT_READY`.
- Stop generating a Class B acquisition event when USP accepts a class change.
  Use the return value to check acceptance and wait for `ACTIVE` to detect
  readiness. The public Class B enum values are unchanged.
- Only schedule automatic per-uplink MAC requests after the backend accepts
  the uplink.
- Do not report overflow when USP reads every frame from coalesced downlink
  notifications.
- Distinguish ALCSync and MAC DeviceTime in FUOTA logs.
- Accept `AT+CLASS=B` or `AT+CLASS=C` on supported backends before joining
  and apply the selection after a successful join. A deferred class change
  failure is reported separately from the join result.

### Known issues

### Upgrade notes

- Product LoRaWAN and raw LoRa builds use USP. Applications that selected
  the Zephyr radio backends must remove those selections and use the board's
  USP transceiver binding. See the [backend migration guide](doc/api/backends.md#migrating-an-existing-zephyr-backend-build).
