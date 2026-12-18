# 3. Call paths and runtime relationships

Status: normative

<a id="overview"></a>

The text trees trace major USP calls and continuation steps. Checks/secondary branches remain in source. Asynchronous events are separate from synchronous requests and do not imply blocking waits.

<a id="dispatch"></a>

<details>
<summary>Source layout</summary>

```text
include/rzi/lorawan/*.h
         ↓
lorawan.c                 Lifecycle, join/leave/send, state, subscribers, event queue
../common/radio_dispatch.c Shared callback thread for LoRaWAN and P2P
api/*.c                   Configuration, credentials, channels, domain facades
         ↓
backend/lorawan_backend.h  base + typed optional ops
         ↓
backend/usp/*.c → USP / LoRa Basics Modem
         ↓
stack -> backend event -> fixed queue -> dispatcher -> callbacks / hooks
```

Runtime controls usually check arguments/readiness before ops dispatch. Credentials/settings may use caches/Storage before init. Not every facade follows one ready -> ops path.

</details>

<a id="call-init"></a>

## 3.1 Shared infrastructure and initialization

At boot, `rzi_init()` attaches the selected services synchronously.
Only explicit operations start radio traffic.

<details>
<summary>Initialization call tree</summary>

```text
rzi_init()                                      [src/common/common_init.c]
├─ rzi_storage_init()                           [CONFIG_RZI_STORAGE]
├─ rzi_usp_init()                               [CONFIG_RZI_USP]
│  ├─ SMTC_SW_PLATFORM_INIT()
│  ├─ smtc_rac_init()
│  └─ smtc_modem_init(modem_event_callback)
├─ rzi_lora_prepare()                           [CONFIG_RZI_LORA]
│  └─ reserve P2P TX and RX contexts
└─ rzi_lorawan_prepare()                        [CONFIG_RZI_LORAWAN]
   ├─ load the saved region or board default
   ├─ configure the modem and attach the event sink
   └─ invoke the registered service hooks
```

</details>

After successful startup, configure the region if needed and request a join.
The USP platform consumes modem RESET events internally.

Sources: [shared init](https://github.com/RAKWireless/RZI/blob/main/src/common/common_init.c), [core](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/lorawan.c), [USP init](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/usp/lorawan_backend_usp.c), [USP events](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/usp/lorawan_backend_usp_event.c), [platform](https://github.com/RAKWireless/RZI/blob/main/src/usp/usp_platform.c).

<a id="call-join"></a>

## 3.2 Join through USP and LBM

The service calls USP/LBM. The USP thread queues backend events; the service dispatcher consumes them and invokes subscribers.

<details>
<summary>Join call tree</summary>

```text
rzi_lorawan_join()
├─ rzi_lorawan_credentials_build_config()
└─ rzi_lorawan_backend.base.join → usp_join()
   ├─ configure_credentials() and configure_channel_mask()
   ├─ [OTAA] smtc_modem_join_network() → LBM schedules retries and backoff
   └─ [ABP] smtc_modem_debug_connect_with_abp()

[asynchronous JOINED / JOINFAIL]
modem_event_callback() → rzi_lorawan_usp_on_event() → rzi_lorawan_usp_publish()
→ submit_event() → event queue → dispatcher() → rzi_lorawan_dispatch_one() → dispatch()
  ├─ apply_joined()                             [JOINED only]
  ├─ notification_is_current() → on_event       [before each subscriber]
  └─ notify_services()                         [unless the join was invalidated]
```

</details>

ABP activates without sending a Join-Request. `rzi_lorawan_leave()` returns
success immediately when idle. During activation or an active session, it
calls `usp_leave()` directly. On success, the service invalidates queued
results for that activation and returns to READY. See
[activation](../api/lorawan.md#4-activation).

Sources: [join/retries](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/lorawan.c), [credentials](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/api/lorawan_credentials.c), [USP](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/usp/lorawan_backend_usp.c), [USP events](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/usp/lorawan_backend_usp_event.c).

<a id="call-send"></a>

## 3.3 Uplink and downlink paths

TXDONE carries the uplink result. DOWNDATA signals that the dispatcher
can read frames from the modem FIFO.

<details>
<summary>Send and event call tree</summary>

```text
rzi_lorawan_send(port, data, size, type)
├─ check_joined()
│  ├─ check_context()
│  └─ rzi_lorawan_backend.base.is_joined → usp_is_joined()
└─ rzi_lorawan_backend.base.send → usp_send()
   ├─ rzi_lorawan_usp_lock()
   ├─ rzi_lorawan_usp_tx_pending()                [reject overlapping uplinks]
   ├─ smtc_modem_request_uplink()
   ├─ rzi_lorawan_usp_uplink_accepted()           [on success]
   └─ rzi_lorawan_usp_unlock(rc)

[asynchronous modem event, not a synchronous child of send]
modem_event_callback()                           [src/usp/usp_platform.c]
├─ smtc_modem_get_event()
└─ rzi_lorawan_usp_on_event(...)                 [built-in USP LoRaWAN handler]
   ├─ [TXDONE] publish_txdone()
   └─ [DOWNDATA] count unread frames, notify once
   Both branches publish through rzi_lorawan_usp_publish()
   └─ event_sink(...) → submit_event()
      └─ queue_entry() → sys_dlist_append()

[RZI dispatcher thread]
dispatcher()               [one turn per enabled service, repeat until idle]
├─ rzi_lorawan_dispatch_one()
└─ rzi_lora_dispatch_one()                       [P2P TX or RX]

rzi_lorawan_dispatch_one()
├─ take_event()
├─ [DOWNDATA] dispatch_downlinks()               [repeat while frames remain]
│  ├─ base.get_downlink → usp_get_downlink()
│  │  └─ smtc_modem_get_downlink_data()          [under USP lock]
│  └─ dispatch()                                  [once per frame]
└─ [other events] dispatch()

dispatch()
├─ rzi_lorawan_callbacks_snapshot()
├─ on_event()                                     [outside USP and session locks]
└─ notify_services()
```

</details>

USP tracks the accepted uplink with `uplink_pending`. It clears that flag and
publishes TXDONE under the same modem lock. The backend checks the flag for both normal
and empty uplinks. The dispatcher can still have a pending TXDONE when the
backend becomes idle. Serial callers wait for their completion event.

Application callbacks run in the dispatcher, not inside modem submission. Chapter 5 covers loss.

Sources: [send and event queue](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/lorawan.c), [dispatcher](https://github.com/RAKWireless/RZI/blob/main/src/common/radio_dispatch.c), [USP uplink](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/usp/lorawan_backend_usp.c), [USP events](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/usp/lorawan_backend_usp_event.c), [modem events](https://github.com/RAKWireless/RZI/blob/main/src/usp/usp_platform.c).

DOWNDATA is independent reception, including Class B/C windows. A single DOWNDATA notification drains the FIFO in frame order, including frames that arrive during earlier callbacks.

<a id="call-ops"></a>

## 3.4 Domain dispatch: join-backoff query

CALL_NETWORK_OP expands into readiness/member checks, not another runtime layer. USP queries share one enter/finish pair; errors skip later queries and release the lock.

<details>
<summary>Join-backoff query call tree</summary>

```text
rzi_lorawan_get_join_backoff(&remaining_s)         [api/lorawan_network.c]
└─ CALL_NETWORK_OP(get_join_backoff, remaining_s) [macro expansion]
   ├─ rzi_lorawan_check_ready()
   ├─ Check network table and get_join_backoff member for NULL
   └─ rzi_lorawan_backend.network->get_join_backoff → usp_get_join_backoff()
      ├─ rzi_lorawan_usp_lock()
      ├─ smtc_modem_get_status()
      ├─ smtc_modem_get_join_duty_cycle_backoff_bypass()
      ├─ smtc_modem_get_certification_mode()
      ├─ lorawan_api_next_join_time_second_get()  [not joined, no bypass/certification]
      ├─ smtc_modem_hal_get_time_in_s()          [same branch; remaining seconds]
      └─ rzi_lorawan_usp_unlock(rc)
```

</details>

Sources: [facade/macros](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/api/lorawan_network.c), [USP network](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/usp/lorawan_backend_usp_network.c).

Certification mode is also queried. Remaining time is computed only when not joined, without bypass/certification. Other successful branches output zero; errors return early.

See also: [API design index](index.md).
