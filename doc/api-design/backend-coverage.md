# 4. USP operation groups and build selection

Status: normative

<a id="backends"></a>

This chapter describes private ops, assigned slots, and compile-time selection. Assigned pointers do not establish availability in every state, region, or board.

<a id="private-ops"></a>

## 4.1 Groups and coverage

LoRaWAN has one embedded base table and nine optional domain tables. Assignments count the union of enabled conditional features. Raw LoRa has its own table.

| Group | Responsibility | USP assigned / slots | Conditions/gaps |
| --- | --- | --- | --- |
| [base](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/lorawan_backend.h) | Startup, region, join/leave, uplink, downlink, class and state | 13 / 13 | Required members are init, join, leave, send, set_class, is_joined and is_busy. Backends that signal DOWNDATA also need get_downlink. |
| [credentials](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/ops/lorawan_credentials_ops.h) | DevEUI, JoinEUI, OTAA provisioning and credential clearing | 4 / 4 | EUI getters fall back to stored values when readers are absent. Clearing requires the OTAA setter for rollback. |
| [prejoin](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/lorawan_backend.h) | Regional uplink rates for staged settings | 1 / 1 | Table presence enables staging before join. |
| [network](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/ops/lorawan_network_ops.h) | ADR, DR, NbTrans, duty cycle, join backoff and bypass, LBT, CSMA | 42 / 42 | 38 assignments without CSMA. Includes live channel mask, power and window queries. |
| [session](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/ops/lorawan_session_ops.h) | Identity/key reads | 5 / 5 | OTAA NetID, DevAddr, NwkSKey, AppSKey and current DevNonce. No DevNonce write. |
| [mac](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/ops/lorawan_mac_ops.h) | LinkCheck, DeviceTime, time, PingSlotInfo | 4 / 4 | PingSlotInfo requires CLASS_B. |
| [class_b](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/ops/lorawan_class_b_ops.h) | Ping slots, beacons, state/stop | 8 / 8 | Requires CLASS_B. Some beacon queries require synchronization or received data. |
| [multicast](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/ops/lorawan_multicast_ops.h) | Sessions | 6 / 6 | Requires MULTICAST. One list call reads all live Class B/C groups. |
| [certification](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/ops/lorawan_certification_ops.h) | Mode/port | 4 / 4 | Requires CERTIFICATION; no separate capability bit. |
| [fuota](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/ops/lorawan_fuota_ops.h) | Sync, images, reboot, multicast stop | 5 / 5 | Requires RZI_LORAWAN_FUOTA; backend owns packages. |
| **LoRaWAN total** | Ten groups | **92 / 92** | Maximum assigned union. |
| [Raw LoRa](https://github.com/RAKWireless/RZI/blob/main/src/lora/backend/lora_backend_usp.c) | RAC traffic, configuration, tests | 14 / 14 | All seven test operations use RAC, including builds without LBM test mode. The radio dispatcher drains completions separately. |

After `base.init`, the service checks for an active session. If idle, it restores OTAA fields through `credentials->set_otaa_credentials`. It then restores network settings before entering READY or JOINED. Later credential changes apply only the affected fields. If `credentials->clear_credentials` fails, the service uses the OTAA setter to restore the prior credentials. Channel masks enter through the join configuration. Class C uses a capability bit and `base.set_class`.

<a id="coverage"></a>

## 4.2 Public availability

- Missing ops may return NOT_SUPPORTED, but arguments/state can fail first. Assigned functions still have regional/session/hardware prerequisites.
- NetID comes from the OTAA session when available, with a stored fallback for ABP and inactive sessions. USP provides read-only access to the current DevNonce.
- Capabilities report Class B/C, multicast, and FUOTA, not complete per-function availability.

The 92 / 92 total counts assigned operation slots in the source.

<a id="build-selection"></a>

<a id="trimming"></a>

## 4.3 Build selection

Kconfig selects features, CMake selects sources, and the linker retains code/data. NULL ops express unsupported behavior, not compile switches.

| Configuration | Effect |
| --- | --- |
| `CONFIG_RZI`, `CONFIG_RZI_LORAWAN`, `CONFIG_RZI_LORAWAN_BACKEND_USP` | Foundation, service, USP backend; facades compile per service rather than per ops group. |
| `CONFIG_RZI_LORA`, `CONFIG_RZI_LORA_BACKEND_USP` | Raw LoRa facades and USP RAC. Raw LoRa can enable the shared USP platform independently of the RZI LoRaWAN service. |
| `CONFIG_LORA_BASICS_MODEM_CLASS_B`, `CONFIG_LORA_BASICS_MODEM_CLASS_C` | Class B ops/capability and Class C capability respectively; declarations remain. |
| `CONFIG_LORA_BASICS_MODEM_MULTICAST`, `CONFIG_LORA_BASICS_MODEM_CSMA` | Multicast ops and four CSMA members respectively. |
| `CONFIG_LORA_BASICS_MODEM_CERTIFICATION`, `CONFIG_LORA_BASICS_MODEM_TEST_MODE` | Both default to `y`. Certification automatically selects LBM test mode for LCTT continuous wave. With certification off, test mode is independently configurable. Raw LoRa tests use RAC. |
| `CONFIG_RZI_LORAWAN_FUOTA`, `CONFIG_IMG_MANAGER` | FUOTA/backend integration and optional image-copy/upgrade path respectively. |
| `CONFIG_RZI_STORAGE`, `CONFIG_RZI_POWER` | Storage/Power. Without Storage, LoRaWAN settings stay in RAM. AT persists `AT+NWM` when `CONFIG_RZI_AT_NVM` is enabled. Modem context is separate. System PM uses CONFIG_PM. |

USP cannot coexist with Zephyr LoRaWAN/LoRa driver selections. FUOTA selects LBM dependencies; inspect final .config. Ending a session leaves the dispatcher and queues available for the next join.

<a id="trim-profile"></a>

## 4.4 Class A profile and resource budgets

This expresses configuration intent, not a complete board prj.conf. Board, region, radio, and boot setup remain required.

```conf
CONFIG_RZI=y
CONFIG_RZI_LORAWAN=y
CONFIG_RZI_LORAWAN_BACKEND_USP=y
# CONFIG_RZI_LORA is not set
# CONFIG_RZI_LORAWAN_FUOTA is not set
# CONFIG_RZI_STORAGE is not set
# CONFIG_RZI_POWER is not set
# CONFIG_LORA_BASICS_MODEM_CLASS_B is not set
# CONFIG_LORA_BASICS_MODEM_CLASS_C is not set
# CONFIG_LORA_BASICS_MODEM_MULTICAST is not set
# CONFIG_LORA_BASICS_MODEM_CSMA is not set
# CONFIG_LORA_BASICS_MODEM_CERTIFICATION is not set
# CONFIG_LORA_BASICS_MODEM_TEST_MODE is not set
```

- `CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE` limits repeated results and internal
  notifications beyond the per-type slots.
  LoRaWAN payloads stay in the USP FIFO until dispatch.
  `CONFIG_RZI_LORA_USP_RX_QUEUE_SIZE` controls P2P receive buffering.
- `CONFIG_RZI_LORAWAN_MAX_CALLBACKS` and
  `CONFIG_RZI_LORAWAN_DISPATCHER_STACK_SIZE` control the subscriber limit and shared radio dispatcher stack.
  P2P-only builds use `CONFIG_RZI_LORA_DISPATCHER_STACK_SIZE`.
  `CONFIG_USP_MAIN_THREAD_STACK_SIZE` separately controls the engine stack.
- `CONFIG_RZI_STORAGE_RECORD_MAX_SIZE` affects caller-stack scratch buffers, not a flash quota.

Compare final configs, source lists, ELF/map data, and stacks with a fixed board/toolchain. No measured size savings are claimed here.

Sources: [ops](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/lorawan_backend.h), [USP](https://github.com/RAKWireless/RZI/blob/main/src/lorawan/backend/usp/lorawan_backend_usp.c), [Raw LoRa](https://github.com/RAKWireless/RZI/blob/main/src/lora/backend/lora_backend_usp.c), [CMake](https://github.com/RAKWireless/RZI/blob/main/zephyr/CMakeLists.txt), [LoRaWAN Kconfig](https://github.com/RAKWireless/RZI/blob/main/zephyr/Kconfig.lorawan), [Raw LoRa Kconfig](https://github.com/RAKWireless/RZI/blob/main/zephyr/Kconfig.lora).

See also: [API design index](index.md).
