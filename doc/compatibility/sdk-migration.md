# Migrating an existing RZI application

This guide covers applications and LLEXT extensions built against earlier
development snapshots. For a RUI3 application, start with the
[RUI3 service mapping](rui3-mapping.md). For a serial host, see the
[AT command reference](at-commands.md).

## UART AT startup

With `CONFIG_RZI_AT_ADAPTER_UART=y`, define the `rzi-at-uart` devicetree
alias and remove the application call to `rzi_at_uart_init()`. Register
application commands with `rzi_at_register_commands(commands, ARRAY_SIZE(commands))`
before `rzi_init()` to handle the first request. Retry `rzi_init()` on a
UART startup failure. For a custom transport, disable the UART adapter and
call `rzi_at_init()` after `rzi_init()`.

## Removed C interfaces

Remove calls to `rzi_lora_is_active()` and check the return value of
`rzi_init()` at startup. After successful initialization, call the P2P
operations directly and handle their return values. To check whether a
receive window is open, use `rzi_lora_receive_active()`.

Remove `rzi_lora_poll()` from application loops. Register callbacks and prepare
their state before submitting a request. The radio dispatcher now delivers
`tx_done` and `rx_done` automatically. Use a semaphore to wake a waiting
application thread, or copy the received bytes into a message queue before
returning. P2P and LoRaWAN share this thread, so waiting for another radio
callback inside one blocks both services.

The eight functions in the table also left the LLEXT export table. Update the
source and rebuild affected applications and extensions together with their
firmware. A previously built extension that imports a removed name cannot
resolve it on the new firmware.

| Previous symbol or type | Migration |
| --- | --- |
| `rzi_lorawan_get_state()`, `enum rzi_lorawan_state` | In a thread, call `rzi_lorawan_is_joined(&joined)`. See [activation timing](#activation-timing) for the old three-state check. |
| `rzi_lorawan_set_dev_nonce()` | Delete the write. Read the current counter with `rzi_lorawan_get_dev_nonce()`. LBM advances it. Reads and application settings resets preserve the counter. |
| `rzi_lorawan_set_sub_band()`, `rzi_lorawan_get_sub_band()` | Use `rzi_lorawan_set_channel_mask()` and `rzi_lorawan_get_channel_mask()`. Compare the saved bits with the intended US915 or AU915 group. A custom mask can span multiple groups. |
| `rzi_lorawan_set_fixed_channel()`, `rzi_lorawan_get_fixed_channel()` | Fixed-frequency uplink selection has no direct replacement. Inspect the saved mask and select a group or restore all channels. An upgrade preserves an old single-channel mask. |
| `rzi_get_network_mode()`, `rzi_set_network_mode()`, `enum rzi_network_mode`, `<rzi/network_mode.h>` | Remove the include and the mode switch. Call LoRaWAN directly. For P2P, select `RZI_LORA_MOD_LORA` or `RZI_LORA_MOD_FSK` with `rzi_lora_set_modulation()`. Store application preferences under an application key. |

The [channel selection example](../api/lorawan.md#channel-selection) includes
the exact five-word mask for block 2 and the mask that restores all channels.
C writes store the supplied bits. The AT group commands add the paired
500 kHz channel. Replace `AT+CHE=9` with `AT+MASK=0100`. Both reads and
writes of `AT+CHS` return `AT_ERROR`. Use `AT+MASK=0000` for all channels.

The AT adapter retains `AT+NWM` and the existing version 1 record at
`rzi/network_mode` when AT persistence is enabled. This preference selects
P2P modulation on a dual-service image. `AT+PNM` controls the LoRaWAN
public/private sync word independently.

<a id="activation-timing"></a>

## Activation timing

| Previous check | Current behavior |
| --- | --- |
| `RZI_LORAWAN_STATE_NOT_READY` | Check the query return code for `-RZI_ERR_NOT_READY`. Read the output only on success. Move queries from an ISR to a worker thread. |
| `RZI_LORAWAN_STATE_NOT_JOINED` | A successful query with `joined == false` covers idle and pending activation. Track an accepted join in the application if that distinction matters. A single `JOINFAIL` can be followed by a retry. |
| `RZI_LORAWAN_STATE_JOINED` | The modem can report `true` before RZI finishes applying pending settings. For the first uplink after a new join, wait for `RZI_LORAWAN_EVENT_JOINED` and check any [pre-join results](../api/lorawan.md#pre-join-session-settings). |

Register the callback before requesting activation. A successful
`rzi_lorawan_join()` accepts the request. To change region or OTAA credentials
during a session or pending join, call `rzi_lorawan_leave()` and wait for
success. If it returns `-RZI_ERR_BUSY`, retry the leave after the radio
operation. On AT, use `AT+JOIN=0` and check for `OK`.
`AT+NJS=?` stays at 0 while AT is applying the selected class.

## Existing calls with changed behavior

| Area | Action |
| --- | --- |
| Initialization | Call `rzi_init()` before setting the region, DevEUI, AppEUI (JoinEUI), AppKey or GenAppKey. Provision each field while idle and check each return code. A successful write applies that field and saves it when storage is enabled. |
| LoRaWAN 1.0.4 keys | Replace former NwkKey alias calls with `rzi_lorawan_set_app_key()` and `rzi_lorawan_get_app_key()`. Independent NwkKey operations return `-RZI_ERR_NOT_SUPPORTED`. Replace `AT+NWKKEY` with `AT+APPKEY`. The separate ABP session key remains `AT+NWKSKEY`. |
| Transmit power | Cast the byte from `rzi_lorawan_get_tx_power()` to `int8_t` for signed dBm. Remove power-index round trips. USP supports reads only for TX power, RX1/RX2 delays, RX2 data rate and frequency, and both join-accept delays. |
| Clearing settings | Leave first, check `rzi_lorawan_clear_settings()` and reboot after success. On a storage failure retry the clear. A subsequent boot finishes [marked deletions](../api/storage.md#security-and-reset-limits) before using saved settings. |

## Choosing a query

| Need | Query | LLEXT export |
| --- | --- | --- |
| Join duty-cycle bypass switch | `rzi_lorawan_get_join_backoff_bypass()`. A remaining time of zero alone cannot identify the switch. | Yes |
| Current MAC channels | `rzi_lorawan_get_active_channel_mask()` after initialization on US915 or AU915. The saved mask may differ after a network update. | No |
| All multicast sessions | `rzi_lorawan_list_multicast_sessions()` returns one [snapshot](../api/lorawan.md#multicast-sessions) with group IDs and receive states. The count and indexed queries remain available. | Yes |

The export column assumes an image built with the LoRaWAN export table.
The current table also omits `rzi_lora_set_modulation()`. Keep P2P selection
in the host application when migrating an extension. Verify the linked
firmware's exports before deploying an extension.
