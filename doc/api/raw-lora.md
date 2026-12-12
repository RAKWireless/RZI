# Raw LoRa API

Status: implemented

Public C contract for P2P LoRa, P2P FSK, and radio certification tests.
The ABI is `include/rzi/lora/lora.h` (group 0.1.0).

See also: [error-codes.md](error-codes.md),
[at-command-compatibility.md](../compatibility/at-commands.md),
[lorawan-api.md](lorawan.md).

## Purpose

`rzi_lora_*` owns raw radio operation that is not a LoRaWAN session.
Applications and the AT package share this API. Public types do not expose
USP or LoRa Basics Modem types.

A return value of zero from `rzi_lora_send()` or `rzi_lora_receive()` means
the request was accepted. Completion is `tx_done` / `rx_done`.

With the USP backend, `tx_done` fires when the packet has left the radio,
and each received packet produces one `rx_done`. Both are delivered from
`rzi_lora_poll()` in the calling thread, so a client that waits for them
must call `rzi_lora_poll()` periodically (the AT package does this from its
process loop). The receive callback reports RSSI in dBm and SNR in whole dB.
Use `snr_db` directly. The RAC backend supplies zero for FSK.

`rzi_lora_test_rssi()` starts a measurement at the configured frequency;
`rzi_lora_test_get_rssi()` returns `-RZI_ERR_BUSY` until the result is
ready.

## Completion model

USP schedules radio work asynchronously through RAC. Call
`rzi_lora_poll()` to deliver completions in the calling thread. The host
test backend delivers software loopback callbacks directly.

## P2P low-power policy

Status: implemented for USP; hardware acceptance pending.

P2P LoRa and FSK follow activity-based power ownership:

- During timed or continuous RX, the service holds a PM reference while
  listening unless `CONFIG_RZI_LORA_USP_RX_IRQ_WAKE` is enabled.
- TX in flight: prevent system STOP until completion, timeout, or cancellation.
- Neither RX nor TX active: permit low power when other system constraints allow.

An initialized P2P service alone is not an active receive operation. Ending
TX must not release the protection of a receive operation that remains active.
Failures, explicit stop, timeout, and deinit balance activity ownership.
USP stop/deinit can return BUSY while RAC completes cancellation; keep polling
and retry. A new receive request returns BUSY while another RX or its
cancellation is pending; stop reception first before starting another window.
Shared-radio ownership must be respected when putting the radio to sleep.

USP buffers up to `CONFIG_RZI_LORA_USP_RX_QUEUE_SIZE` packets (default 2).
A full queue drops the newest packet. `rzi_lora_get_rx_drops()` returns the
cumulative count since boot, wrapping at 32 bits. Each delivery snapshots
the callback and its `user_data` together. Keep the previous context alive
until in-flight callbacks have returned.

Keeping the CPU out of STOP does not dispatch USP callbacks by itself.
The current poll-based completion contract still applies. AT runs extensions
once at startup and wakes immediately when the USP backend queues a TX or RX
completion, without periodic timer polling or another serial command. Native
clients retain their explicit poll responsibility.
With `CONFIG_RZI_LORA_USP_RX_IRQ_WAKE` (enabled by default on STM32WL SUBGHZ
when `CONFIG_PM=y`), an open receive window does not hold the PM reference
while listening; TX, pending cancellation, and queued completions still do.
See [P2P power ownership](../architecture/power.md#p2p-activity-and-low-power-policy)
for the RUI3 reference and the current implementation gaps. This policy does
not require adding a dedicated raw-radio dispatcher thread.

## Lifecycle

`rzi_lora_init()` selects LoRa or FSK operation and applies the stored
configuration. Calling it while active returns `-RZI_ERR_ALREADY`.
With USP, call `rzi_init()` at boot before `rzi_lora_init()`; raw LoRa
does not initialize the shared engine itself. LoRaWAN startup is not required.

`rzi_lora_stop()` ends receive, transmit, or certification-test activity while
retaining configuration, callbacks, and backend resources needed for a fast
restart. It is idempotent; after success, `init` may select either modulation
again. A backend without a safe stop operation returns
`-RZI_ERR_NOT_SUPPORTED` and remains active.

`rzi_lora_deinit()` first stops the service, then releases backend resources
and clears the callback table. Configuration remains available for the next
`init`. A stop or release failure preserves ownership so the caller may retry.
Callers serialize stop/deinit with send, receive, poll, and their callbacks;
the current raw-radio API does not own a dispatcher thread.

## Backends

| Kconfig | Radio |
|---|---|
| `CONFIG_RZI_LORA_BACKEND_USP` | USP radio access controller (RAC); LBM test mode for certification tests |
| `CONFIG_RZI_LORA_BACKEND_TEST` | Software loopback for Ztest only |

With USP, P2P send and receive run as RAC transactions at
`RAC_LOW_PRIORITY` (TX) and `RAC_VERY_LOW_PRIORITY` (RX), below every LoRaWAN
radio task. They share the radio with a running LoRaWAN session: LoRaWAN
preempts them, an aborted transmission completes with `-RZI_ERR_BUSY`, and
continuous or timed receive is rescheduled after the preemption until its
deadline. Shared test receive uses the same RAC path. Exclusive CW, RSSI
and packet transmit tests require an idle LoRaWAN session. A dual-service
device returns busy for ordinary P2P while an exclusive test is active.
Call `rzi_lora_test_stop()` to end the test and release the radio.

The dual-service AT package starts LoRa P2P on demand with the default
preference. Select FSK with `AT+NWM=2`. See the
[AT command reference](../compatibility/at-commands.md#implemented-p2p-and-radio-test-commands).
Payload encryption uses XOR with the stored key and IV.

## Limits

- Spreading factor 5 through 12, TX power 5 through 22 dBm.
- Payload up to `RZI_LORA_MAX_PAYLOAD` (255 bytes).
- `timeout_ms` 0 stops receive, 65535 receives continuously.
- Radio tests that the selected backend does not implement return
  `-RZI_ERR_NOT_SUPPORTED`. Backend and driver codes are mapped at the
  boundary and never forwarded as POSIX errno.
