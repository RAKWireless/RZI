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
- On RAK3372, RAK3372-F and RAK4631, reset the board and send an SMP
  command during the 500 ms startup window. Install matching MCUboot
  and application images over SWD. RAK3372-F also accepts `AT+BOOT`.

Applications and LLEXT extensions built from earlier development snapshots
can follow the [SDK migration guide](doc/compatibility/sdk-migration.md)
for removed functions, replacement queries and AT compatibility.

### Fixed

- RAK4631 counts USB enumeration toward the startup window. A bootable
  board returns to the application if the host never opens the port.
- Retry a transient FUOTA fragment Flash write once when readback confirms
  that reprogramming is safe.
- Reboot without swapping after an incomplete FUOTA transfer finishes its
  status exchange or times out, then rejoin and report the stored failure.
