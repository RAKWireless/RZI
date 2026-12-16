# Changelog

## V0.1.0 - Unreleased

Initial release of RZI, a C SDK for RAKWireless devices running Zephyr.

- LoRaWAN Class A, B and C with OTAA and ABP activation.
- Board definitions and examples for RAK3172, RAK3362, RAK3372-F and RAK4631.
- Firmware updates over the air (FUOTA) on RAK3372-F.
- MCUboot serial recovery on RAK3372, RAK3372-F and RAK4631.

### Changed

- Use `ATZ` for a normal reboot. With serial recovery enabled on RAK3372-F,
  `AT+BOOT` enters recovery. Other builds return `AT_ERROR` for `AT+BOOT`.
- RAK3372-F no longer enters recovery on a double reset. Send `RZI-DFU`
  at 1200 baud to the running application or use `AT+BOOT` on its AT port.

### Fixed

- Retry a transient FUOTA fragment Flash write once when readback confirms
  that reprogramming is safe.
- Reboot without swapping after an incomplete FUOTA transfer finishes its
  status exchange or times out, then rejoin and report the stored failure.
