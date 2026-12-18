# Changelog

## V0.1.0 - Unreleased

Initial release of RZI, a C SDK for RAKWireless devices running Zephyr.

- LoRaWAN Class A, B and C with OTAA and ABP activation.
- RAC-based P2P tests for RSSI, packet transmission and reception, and continuous wave. LoRaWAN certification events stay inside LBM.
- A [multiprotocol sample](samples/lorawan/multiprotocol/README.rst) that reports P2P ping-pong results over LoRaWAN Class A.
- Board definitions and examples for RAK3172, RAK3362, RAK3372-F and RAK4631.
- Firmware updates over the air (FUOTA) on RAK3372-F.
- MCUboot serial recovery on RAK3372, RAK3372-F and RAK4631.
- Applications and modules can register and remove AT command groups
  independently before or after AT initialization.
- With `CONFIG_RZI_AT_ADAPTER_UART=y`, `rzi_init()` now starts AT on
  `rzi-at-uart`. Remove the separate `rzi_at_uart_init()` call and register
  custom commands with `rzi_at_register_commands()`.

### Added

- `AT+UID=?` reads the full MCU device ID in lowercase hexadecimal.
  RAK3172, RAK3372 and RAK3372-F return 24 digits in RUI3 order.
  RAK4631 and RAK3362 return 16 digits from the Nordic device ID.

### Changed

- `AT+BOOTVER=?` now reports the installed MCUboot version, for example
  `AT+BOOTVER=2.5.0`. Flash the updated merged image once to install the
  version descriptor. Older bootloaders without it return `AT_ERROR`.
- The build now generates the SDK version from the first version heading
  in this changelog. Applications continue to include `<rzi/version.h>`.
- Use `ATZ` for a normal reboot. With serial recovery enabled on RAK3372-F,
  `AT+BOOT` enters recovery. Other builds return `AT_ERROR` for `AT+BOOT`.
- On RAK3372, RAK3372-F and RAK4631, reset the board and send an SMP
  command during the 500 ms startup window. Install matching MCUboot
  and application images over SWD. RAK3372-F also accepts `AT+BOOT`.

Applications and LLEXT extensions built from earlier development snapshots
can follow the [SDK migration guide](doc/compatibility/sdk-migration.md)
for removed functions, replacement queries and AT compatibility.
P2P applications should check the result of `rzi_init()` and remove calls
to `rzi_lora_is_active()` and `rzi_lora_poll()`. The radio dispatcher now
delivers P2P callbacks automatically and shares one thread with LoRaWAN.

### Fixed

- `AT+SN=?` and `AT+FSN=?` now read all 18 characters of a stored serial
  number. Hosts parsing the factory query should expect `AT+FSN=` in the
  response. Earlier builds returned `AT+SN=` for both queries.
  The `AT?` list now shows `AT+SN` and hides `AT+FSN`.
  Both queries return an empty value when no serial number is stored.
  `ATR` and `AT+FACTORY` preserve the stored serial number.
  Hosts that need the MCU identifier can use `AT+UID=?` on supported boards.
- RAK4631 counts USB enumeration toward the startup window. A bootable
  board returns to the application if the host never opens the port.
- Retry a transient FUOTA fragment Flash write once when readback confirms
  that reprogramming is safe.
- Reboot without swapping after an incomplete FUOTA transfer finishes its
  status exchange or times out, then rejoin and report the stored failure.
