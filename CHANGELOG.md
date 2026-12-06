# Changelog

## V0.1.0 - Unreleased

<!-- Replace Unreleased with the actual release date when publishing. -->

### Added

- USP and Zephyr accept one-shot ADR, fixed uplink DR and supported Class
  settings before OTAA or ABP. USP also supports ADR profiles, NbTrans and
  Class B ping-slot periodicity in capable builds. The JOINED callback can
  read per-setting results with `rzi_lorawan_get_prejoin_result()`.

### Changed

- LinkCheck, PingSlotInfo and DeviceTime callbacks report their answer status
  through `event->mac_request.status`. LinkCheck answer data is available at
  `event->mac_request.link_check`.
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
