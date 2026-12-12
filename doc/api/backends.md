# LoRaWAN backend

Status: implemented

RZI applications use `rzi_lorawan_*`. Production firmware runs Semtech
USP and LoRa Basics Modem. Unit tests can select
`CONFIG_RZI_LORAWAN_BACKEND_TEST` to supply their own operations.

## Migrating an existing Zephyr backend build

Remove `CONFIG_RZI_LORAWAN_BACKEND_ZEPHYR`, its worker settings, and
`CONFIG_RZI_LORA_BACKEND_ZEPHYR` from application configuration. Remove any old
`CONFIG_LORA_MODULE_BACKEND_LORAMAC_NODE` selection and
`CONFIG_LORAWAN_REGION_*` settings. Keep `CONFIG_LORA=n` and
`CONFIG_LORAWAN=n`. Use the product board's USP transceiver binding
and call `rzi_init()` before selecting the LoRaWAN region with
`rzi_lorawan_init()`.
Reconfigure in a fresh build directory. Explicit USP selections remain valid.

USP manages OTAA DevNonce in its own modem context. RZI has no importer
for sessions or nonce state from the retired stack. After initialization,
the DevNonce getter and setter return `-RZI_ERR_NOT_SUPPORTED`. For raw LoRa
and FSK, service the completion callbacks by calling `rzi_lora_poll()`
after an accepted request. See the [raw LoRa API](raw-lora.md).

## Building with USP

Existing `samples/lorawan/periodical_uplink`, `samples/at`, and
`samples/lorawan/fuota` use this path.

Required configuration:

```conf
CONFIG_RZI=y
CONFIG_RZI_LORAWAN=y
CONFIG_LORA=n
CONFIG_LORAWAN=n
```

Enabling the RZI LoRaWAN service selects USP in production. Enabling
`CONFIG_RZI_LORA` selects USP RAC for raw LoRa and FSK, including
applications that leave `CONFIG_RZI_LORAWAN` off.

The product board supplies the USP radio through the
`zephyr,lorawan-transceiver` chosen node. Samples carry overlays only for application choices such
as console selection and credentials. Boot is in [boot.md](../architecture/boot.md).

From the west workspace root:

```bash
west build -p always --sysbuild \
  -b rak4631/nrf52840/rzi \
  -d build/rzi-fuota-usp \
  rzi/samples/lorawan/fuota
```

For Class A or AT, replace the last path with
`rzi/samples/lorawan/periodical_uplink` or `rzi/samples/at`.

Flash the configured sysbuild with a suitable SWD runner:

```bash
west flash -d build/rzi-fuota-usp
```

For manual programming use
`build/rzi-fuota-usp/merged_rak4631_nrf52840_rzi.hex`.
External application wrappers are not required.

Confirm USP is selected:

```bash
grep CONFIG_RZI_LORAWAN_BACKEND build/rzi-fuota-usp/fuota/zephyr/.config
```

Expect `CONFIG_RZI_LORAWAN_BACKEND_USP=y`.

## Backend contract

USP / LoRa Basics Modem is the reference. The private contract in
`src/lorawan/backend/lorawan_backend.h` uses LBM semantics. The backend has the following responsibilities.

- schedules OTAA Join-Requests after `join()` and reports each failed
  attempt with `JOINFAIL`. LBM manages regional backoff and stops
  the sequence on successful activation or leave;
- owns the protocol state: joined state, current data rate, busy state
  (`is_busy` is mandatory) and the enabled uplink data rates for the region
  (`get_enabled_data_rates`). The service keeps no shadow copies;
- reports stack-side event loss as `ERROR` with `-RZI_ERR_OVERFLOW`;
- sets `RZI_LORAWAN_CAP_CLASS_B`, `RZI_LORAWAN_CAP_MULTICAST`, and
  `RZI_LORAWAN_CAP_FUOTA` exactly when the matching ops table is non-NULL.
  `rzi_lorawan_init()` asserts this. Class C has a capability bit and no ops
  table. USP derives those bits from `CONFIG_LORA_BASICS_MODEM_CLASS_B`,
  `_CLASS_C`, `_MULTICAST`, and `CONFIG_RZI_LORAWAN_FUOTA`. Network, session,
  MAC, and certification tables have no capability bit; a NULL table makes
  the public call return `-RZI_ERR_NOT_SUPPORTED`. USP ABP join calls
  `smtc_modem_debug_connect_with_abp()` and does not send a Join-Request.
  An OTAA join after ABP sets the modem activation mode back to OTAA,
  because `smtc_modem_leave_network()` leaves that mode unchanged;
- applies `join_config.channel_mask` at `join()` and restores every channel
  when `channel_mask_set` is false. The core owns and persists the mask. USP
  calls
  `smtc_modem_set_channel_mask()` from the `usp/0003` patch; LBM ANDs it into
  every default channel mask, and the ADR back-off re-enables every channel.

The network ops table only carries controls LBM has (ADR profile, NbTrans,
ADR ACK, join data rates, duty-cycle status, LBT, CSMA, lost-connection
counter, no-downlink threshold, crystal error, empty uplink). RUI3 parameters
LBM has no setter for are answered `-RZI_ERR_NOT_SUPPORTED` by the service
without a backend call.

### USP platform layer

`src/usp/` (`CONFIG_RZI_USP`, selected by both USP backends) is shared by the
LoRaWAN backend and the raw LoRa backend. It is backend support, not a feature
module: it has no public header under `include/rzi/`, and `src/usp/` is on the
library include path so backends write `#include "usp_platform.h"`.

- the application's `rzi_init()` call prepares the shared engine before
  starting either radio service. Its USP initializer validates the modem
  and consumes the startup RESET under the USP lock. Failed starts can be
  retried by calling `rzi_init()` again;
- stopping or deinitializing a service releases only its own resources. The
  initialized engine continues to wait for events and deadlines, even when
  neither service is active; a later service start needs no resume operation;
- `rzi_usp_lock()` / `rzi_usp_unlock()` take the recursive `rac_api_mutex`;
  unlock wakes the USP thread so queued requests run promptly;
- the build selects the LoRaWAN event path before modem startup. Raw LoRa
  uses RAC and needs no LBM event handler. LoRaWAN configures the selected
  region and join backoff before enabling event delivery. Resets while
  LoRaWAN is inactive are not replayed;
- `rzi_usp_result()` is the single LBM-to-`RZI_ERR_*` mapping.

### LoRaWAN backend source layout

The files in `src/lorawan/backend/usp/` share the `lorawan_backend_usp` prefix.

| File | Responsibility |
| --- | --- |
| `lorawan_backend_usp.c` | Configure the region, start and stop the service, manage activation, submit uplinks and assemble the operation tables. |
| `_event.c` | Route modem events, track pending uplinks and drain downlinks when the dispatcher requests them. |
| `_class.c` | Select Class A/B/C and track Class B readiness and ping slots. |
| `_network.c` | Configure ADR, data rates and channel access, monitor link state and check transmit limits. |
| `_mac.c` | Submit MAC requests and translate their results. |
| `_session.c` | Read the active device address and session keys. |
| `_multicast.c`, `_certification.c`, `_fuota.c` | Implement the corresponding optional operations and package callbacks. |
| `_priv.h` | Declare shared backend helpers and operation tables. |
| `_lbm.c`, `_lbm.h` | Access modem internals for region capabilities, activation and duty cycle. The header also declares the internal LBM functions used directly by the backend. |

`lbm_checks.cmake` compiles `lorawan_backend_usp_lbm.c` with the modem target
so it sees the same private headers and region definitions as LBM. It checks
the selected LBM prototypes and requires the `usp/0003` channel mask patch.

## Boot configuration

- Enabling `CONFIG_RZI_MCUBOOT` without `--sysbuild`: configuration
  fails.
- Flashing `zephyr.hex` as the whole-device image: no MCUBoot at 0x0.
