# Changelog

## V0.1.0 - Unreleased

Initial release of RZI, a C SDK for RAKWireless devices running Zephyr.

- LoRaWAN Class A, B and C with OTAA and ABP activation.
- RAC-based P2P tests for RSSI, packet transmission and reception, and continuous wave. LoRaWAN certification events stay inside LBM.
- A [multiprotocol sample](samples/lorawan/multiprotocol/README.rst) that reports P2P ping-pong results over LoRaWAN Class A.
- Board definitions and examples for RAK3172, RAK3362, RAK3372-F and RAK4631.
- Firmware updates over the air (FUOTA) on RAK3372-F.
- Applications and modules can register and remove AT command groups
  independently before or after AT initialization.
- With `CONFIG_RZI_AT_ADAPTER_UART=y`, `rzi_init()` now starts AT on
  `rzi-at-uart`. Remove the separate `rzi_at_uart_init()` call and register
  custom commands with `rzi_at_register_commands()`.

Applications and LLEXT extensions built from earlier development snapshots
can follow the [SDK migration guide](doc/compatibility/sdk-migration.md)
for removed functions, replacement queries and AT compatibility.
P2P applications should check the result of `rzi_init()` and remove calls
to `rzi_lora_is_active()` and `rzi_lora_poll()`. The radio dispatcher now
delivers P2P callbacks automatically and shares one thread with LoRaWAN.

### Fixed

- Retry a transient FUOTA fragment Flash write once when readback confirms
  that reprogramming is safe.
- Reboot without swapping after an incomplete FUOTA transfer finishes its
  status exchange or times out, then rejoin and report the stored failure.
