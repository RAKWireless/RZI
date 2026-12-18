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

Check the `tx_done` error to distinguish successful transmission from
failure or preemption. Each buffered packet produces one `rx_done`.
The receive callback reports RSSI in dBm and SNR in whole dB.
Use `snr_db` directly. The RAC backend supplies zero for FSK.

`rzi_lora_test_rssi()` starts a measurement at the configured frequency;
`rzi_lora_test_get_rssi()` returns `-RZI_ERR_BUSY` until the result is
ready.

## Completion model

USP schedules radio work through RAC. The backend queues results and wakes
the radio dispatcher. Both USP and host loopback deliver callbacks on that
thread automatically. LoRaWAN and P2P have separate queues and share the
dispatcher when both services are enabled.

Prepare callback state before submitting a request. A callback can run
before the submitting thread resumes. It can start another operation, but
waiting for another callback here blocks both services. Copy payload bytes
before returning and hand longer work to an application thread. The
[ping-pong sample](https://github.com/RAKWireless/RZI/blob/main/samples/lora/ping_pong/src/main.c)
uses a semaphore for TX completion and a message queue for received frames.

## P2P low-power policy

Status: implemented for USP; hardware acceptance pending.

P2P LoRa and FSK follow activity-based power ownership:

- During timed or continuous RX, the service holds a PM reference while
  listening unless `CONFIG_RZI_LORA_USP_RX_IRQ_WAKE` is enabled.
- TX in flight: prevent system STOP until completion, timeout, or cancellation.
- Neither RX nor TX active: permit low power when other system constraints allow.

An initialized P2P service alone is not an active receive operation. Ending
TX must not release the protection of a receive operation that remains active.
A new receive request returns BUSY while another RX or its cancellation is
pending. Stop reception before starting another window.
Shared-radio ownership must be respected when putting the radio to sleep.

USP buffers up to `CONFIG_RZI_LORA_USP_RX_QUEUE_SIZE` packets (default 2).
A full queue drops the newest packet. `rzi_lora_get_rx_drops()` returns the
cumulative count since boot, wrapping at 32 bits. Each delivery snapshots
the callback and its `user_data` together. Keep the previous context alive
until in-flight callbacks have returned.

The dispatcher sleeps between events. AT receives results through the same
callbacks as native applications, even when the serial port is idle.
With `CONFIG_RZI_LORA_USP_RX_IRQ_WAKE` (enabled by default on STM32WL SUBGHZ
when `CONFIG_PM=y`), an open receive window does not hold the PM reference
while listening; TX, pending cancellation, and queued completions still do.
See [P2P power ownership](../architecture/power.md#p2p-activity-and-low-power-policy)
for the RUI3 reference and hardware validation notes.

## Lifecycle

Call `rzi_init()` once at boot. It reserves the P2P transmit and receive
contexts and installs internal callbacks. The service stays ready while idle.
It defaults to LoRa. Select FSK with `rzi_lora_set_modulation(RZI_LORA_MOD_FSK)`.
Changing modulation preserves application subscriptions and ends the previous
receive window. Repeating the current selection leaves reception unchanged.

An in-flight transmission, an undelivered result, pending RX cancellation or a
radio test can make a change return `-RZI_ERR_BUSY`. Retry the change after
the conflict clears.
Use `rzi_lora_receive(0)` to end reception and `rzi_lora_test_stop()` to end a
test. Remove old service startup, stop and teardown calls.

## Backends

| Kconfig | Radio |
|---|---|
| `CONFIG_RZI_LORA_BACKEND_USP` | USP radio access controller (RAC) for normal traffic and all seven radio test operations |
| `CONFIG_RZI_LORA_BACKEND_TEST` | Software loopback for Ztest only |

With USP, P2P send and receive run as RAC transactions at
`RAC_LOW_PRIORITY` (TX) and `RAC_VERY_LOW_PRIORITY` (RX), below every LoRaWAN
radio task. They share the radio with a running LoRaWAN session: LoRaWAN
preempts them, an aborted transmission completes with `-RZI_ERR_BUSY`, and
continuous or timed receive is rescheduled after the preemption until its
deadline.

## Radio tests on USP

The seven test operations work with `CONFIG_LORA_BASICS_MODEM_TEST_MODE=n`.
LoRaWAN certification keeps its own LBM test mode for TS224 continuous wave.
Neither path sends a LoRaWAN radio-test event to applications.

| Operation | Behavior |
|---|---|
| `test_rssi` and `test_get_rssi` | Lock radio access via RAC and sample the channel for 100 ms at 125 kHz. Read the average in dBm after completion. Cancellation discards partial data. |
| `test_tone` and `test_cw` | Tone uses the configured frequency and power. CW uses explicit values and starts its timer at the radio grant. Zero duration means continuous transmission. |
| `test_tx` | Send one 16-byte packet at a time. Stop on completion, preemption or submission failure. Test packets do not trigger ordinary TX callbacks. |
| `test_rx` | Count valid packets across receive windows and deliver them through the P2P receive callback. LoRaWAN can preempt the receiver. |
| `test_stop` | Cancel a running test and preserve ordinary RX. If cancellation is pending, retry after BUSY. An idle stop succeeds. |

Packet count zero requests continuous operation. A finite test releases the
radio on completion. CW, tone, RSSI and packet TX require idle P2P and
LoRaWAN sessions. During these exclusive tests, ordinary P2P operations,
LoRaWAN activation and region changes return `-RZI_ERR_BUSY`.
Call `rzi_lora_test_stop()` for an early stop.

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
