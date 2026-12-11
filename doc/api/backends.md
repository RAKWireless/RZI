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
and select the LoRaWAN region with `rzi_lorawan_init()`.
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

- `rzi_usp_init()` validates the radio and modem and runs platform, RAC, and
  modem initialization once; failed initialization remains retryable;
- stopping or deinitializing a service releases only its own resources. The
  initialized engine continues to wait for events and deadlines, even when
  neither service is active; a later service start needs no resume operation;
- `rzi_usp_lock()` / `rzi_usp_unlock()` take the recursive `rac_api_mutex`;
  unlock wakes the USP thread so queued requests run promptly;
- `rzi_usp_set_event_handler()` routes LBM events to the LoRaWAN backend. An
  undelivered RESET is replayed once with its original payload. Reattaching
  after that event was delivered configures the service without replaying
  RESET again;
- `rzi_usp_result()` is the single LBM-to-`RZI_ERR_*` mapping.

The LoRaWAN-only LBM internals stay with the LoRaWAN backend.
`src/lorawan/backend/usp/lorawan_backend_usp_lbm.h` declares the few
LBM-internal functions it calls. `lbm_checks.cmake` in that directory checks
their prototypes against the LBM sources and fails the build if LBM changes
them. It also stops the build when the `usp/0003` patch
(`smtc_modem_set_channel_mask()`) is missing.

## Boot configuration

- Enabling `CONFIG_RZI_MCUBOOT` without `--sysbuild`: configuration
  fails.
- Flashing `zephyr.hex` as the whole-device image: no MCUBoot at 0x0.
