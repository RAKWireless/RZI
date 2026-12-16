# Device boot

Status: implemented

RZI does not implement a bootloader. MCUBoot source remains a west-fetched
module. RZI owns how customers enable it, how each board is partitioned,
how to flash, and how FUOTA lands in a slot.

See also: [fuota.md](../api/fuota.md).

## Contract (every product board)

1. Target an RZI board or variant. For upstream RAK4631 and RAK3172,
   select `rak4631/nrf52840/rzi` or `rak3172/stm32wle5xx/rzi` so the
   RZI radio and partition configuration is included.
2. Keep the [boot configuration](#boot-settings) in your
   application. The official samples include all three files.
3. Build with **sysbuild**. When `CONFIG_RZI_MCUBOOT=y`, RZI checks that
   sysbuild is active and that the application is configured for MCUboot.
4. First flash and recovery: flash the **merged image**
   (`merged_<board>.hex`) from the build directory, not `zephyr.hex`.
5. With USP FUOTA on dual-slot boards, descriptor 0 writes the signed
   MCUboot image into **slot1** (`image-1`). After the multicast window and
   the local StatusAns wait, RZI requests a test upgrade and reboots.
   Descriptor `0x304B4152` (ASCII `RAK0`) writes to `fuota_delta` when that
   partition is present. With delta support enabled the installer restores
   the signed image to slot1 before requesting TEST. See the [device-side FUOTA flow](../api/fuota.md#device-side-flow).
   Single-slot boards such as RAK3172 have no `image-1`, so they do not support
   FUOTA. Use serial recovery for a signed primary image or reflash the merged image.

When adding a board, define its flash partitions in the board DTSI and
its default upgrade mode in the board's `Kconfig.sysbuild`. All samples
that support the board inherit that default.

| Board | Full name | west target | Status |
|---|---|---|---|
| `rak4631/nrf52840/rzi` | RZI RAK4631 | `rak4631/nrf52840/rzi` | MCUBoot and LoRaWAN samples wired |
| `rak3172/stm32wle5xx/rzi` | RZI RAK3372 | `rak3172/stm32wle5xx/rzi` | Single-slot MCUBoot; on-chip SUBGHZ (USP patch); no FUOTA |
| `rak3372_f` | RAK3372-F | `rak3372_f/stm32wle5xx` | MCUboot scratch swap; secondary slot on MX25L400 |
| `rak3362` | RAK3362 | `rak3362/nrf54l15/cpuapp` | Overwrite-only MCUBoot; SX1262 on SPI22; console and AT on uart20 |

nRF52840 (RAK4631) keeps the upstream Zephyr boot and slot
addresses. Native Zephyr and ArduinoCore-zephyr share this map. The
upstream 192 KB storage region holds the sketch, settings, and the
LoRa Basics Modem context:

| Partition | Address | Size | Use |
|---|---|---|---|
| `mcuboot` | `0x00000` | 64 KB | Sole bootloader |
| `image-0` | `0x10000` | 384 KB | RZI app or Arduino loader |
| `image-1` | `0x70000` | 384 KB | FUOTA / slot swap |
| `user` | `0xd0000` | 160 KB | Arduino LLEXT sketch |
| `storage` | `0xf8000` | 24 KB | Zephyr settings / NVS |
| `lora_context` | `0xfe000` | 8 KB | LoRa Basics Modem context |

The Arduino loader uses the same map on `rak4631/nrf52840`;
ArduinoCore-zephyr's `rui-api` snippet carves `lora_context` out of the
loader's storage partition. Changing
mode only replaces the signed image in slot0. MCUBoot, the sketch,
settings, and the modem context stay in place. Native applications
ignore the `user` partition. An image or sketch built for the previous
48 KB boot, 304 KB slots, and 336 KB sketch at `0xa4000` must be
flashed as a merged hex after a full erase. Its slot trailer now sits
inside the new application image.

STM32WLE5 (RAK3372, 256 KB) is single-slot and has no `image-1` / `user`.
Settings and the LoRa Basics Modem context do not share a partition:

| Partition | Address | Size | Use |
|---|---|---|---|
| `mcuboot` | `0x00000` | 32 KB | Sole bootloader |
| `image-0` | `0x08000` | 208 KB | RZI application |
| `storage` | `0x3c000` | 8 KB | Zephyr settings / NVS |
| `lora_context` | `0x3e000` | 8 KB | LoRa Basics Modem context |

The previous layout used a 216 KB `image-0` and one 8 KB area at `0x3e000`.
That area was documented as settings, and the modem context also fell back
to it. A current image must be flashed as a merged hex after a full erase.
The old context bytes are not a valid session, and the device has to rejoin.
Do not boot a current application with a bootloader that still expects the
216 KB slot: its trailer address now sits in `storage`.

nRF54L15 (RAK3362, 1524 KB RRAM) uses the same dual-slot layout as the
upstream nRF54L15 boards without FLPR:

| Partition | Address | Size | Use |
|---|---|---|---|
| `mcuboot` | `0x000000` | 64 KB | Sole bootloader |
| `image-0` | `0x010000` | 712 KB | RZI application |
| `image-1` | `0x0c2000` | 712 KB | FUOTA / overwrite |
| `storage` | `0x174000` | 28 KB | Zephyr settings / NVS |
| `lora_context` | `0x17b000` | 8 KB | LoRa Basics Modem context |

### RAK3372-F flash layout

The STM32WLE5 internal flash holds MCUboot and the primary image. MCUboot
uses the on-module MX25L400 SPI NOR for the secondary image and scratch.
Offsets below are relative to the start of each flash device.

| Partition | Device | Offset | Size | Use |
|---|---|---|---|---|
| `mcuboot` | Internal flash | `0x00000` | 48 KiB | Bootloader with SPI NOR support |
| `image-0` | Internal flash | `0x0c000` | 208 KiB | Primary image |
| `image-1` | MX25L400 | `0x00000` | 208 KiB | Secondary image |
| `image-scratch` | MX25L400 | `0x34000` | 8 KiB | Swap scratch, two 4 KiB erase sectors |
| `fuota_delta` | MX25L400 | `0x36000` | 32 KiB | Reassembly for descriptor `RAK0` |
| `storage` | MX25L400 | `0x3e000` | 8 KiB | Zephyr settings / NVS |
| `lora_context` | MX25L400 | `0x40000` | 8 KiB | LoRa Basics Modem context |

For development, build with sysbuild and flash
`merged_rak3372_f_stm32wle5xx.hex` so the bootloader and application use
the same partition layout.

<a id="boot-settings"></a>

## Application boot configuration

An application that imports RZI through west uses the same files as the
official samples. The board defines the flash partitions and default
upgrade mode. The application selects the bootloader and output files.

**`app/prj.conf`** enables RZI boot support. For STM32WL applications that
manage images, including RAK3372-F applications that confirm a test image
in `rzi_init()`, enable the flash and image manager options too.

```ini
CONFIG_RZI=y
CONFIG_RZI_MCUBOOT=y

CONFIG_SPI=y
CONFIG_FLASH=y
CONFIG_FLASH_MAP=y
CONFIG_STREAM_FLASH=y
CONFIG_IMG_MANAGER=y
```

**`app/sysbuild.conf`** selects both build outputs. The `--sysbuild` flag
starts sysbuild. It does not select a bootloader by itself.

```ini
SB_CONFIG_BOOTLOADER_MCUBOOT=y
SB_CONFIG_MERGED_HEX_FILES=y
```

These two settings work across the supported boards. Leave the mode
unset in a multi-board application to use the selected board's default.

| Target | Board default | Required flash layout |
| --- | --- | --- |
| RAK3172 RZI | `SINGLE_APP` | One internal application slot |
| RAK3372-F | `SWAP_SCRATCH` | Internal primary slot, external secondary slot and scratch |
| RAK4631 RZI and RAK3362 | `OVERWRITE_ONLY` | Primary and secondary slots |

To override the board default, set one compatible mode directly in
`sysbuild.conf`. For example, a RAK3372-F product that intentionally
forgoes rollback can set `SB_CONFIG_MCUBOOT_MODE_OVERWRITE_ONLY=y`.
This changes the upgrade behavior without repartitioning flash. Update
MCUboot and the application together when changing modes. Keep signing
and encryption settings in the application.

**`app/sysbuild/mcuboot.conf`** configures MCUboot independently of the
application console. All official samples use the same quiet defaults.

```ini
CONFIG_MCUBOOT_LOG_LEVEL_OFF=y
CONFIG_BOOT_BANNER=n
CONFIG_CONSOLE=n
CONFIG_UART_CONSOLE=n
CONFIG_SIZE_OPTIMIZATIONS=y
```

If you copied a sample's `Kconfig.sysbuild` just to select the upgrade
mode, remove that file. Preserve any custom settings in your own project.
Rebuild in a clean directory to clear cached `mcuboot_EXTRA_CONF_FILE`
overrides. Before flashing, check `SB_CONFIG_MCUBOOT_MODE_*` in
`zephyr/.config` at the top of the build directory.

For boot diagnostics on RAK3372-F, use a separate build directory and override
only the MCUboot settings from the workspace root.

```bash
west build -p always --sysbuild -b rak3372_f/stm32wle5xx \
  -d build/boot-debug rzi/samples/lorawan/periodical_uplink -- \
  -Dmcuboot_CONFIG_MCUBOOT_LOG_LEVEL_OFF=n -Dmcuboot_CONFIG_MCUBOOT_LOG_LEVEL_INF=y \
  -Dmcuboot_CONFIG_CONSOLE=y -Dmcuboot_CONFIG_UART_CONSOLE=y -Dmcuboot_CONFIG_BOOT_BANNER=y
```

### RAK3372-F upgrade and confirmation

The [board defaults](../../boards/rakwireless/rak3372_f/Kconfig.sysbuild)
enable MCUboot serial recovery and reserve the first 32 bytes of SRAM for
the boot mode (bytes 0–7), FUOTA trial result (8–15) and reset cause
(16–31) across all samples. The running application requests
[serial recovery](../../samples/lorawan/fuota/README.rst#mcuboot-smp-serial-recovery-on-rak3372-f).
Setting `SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU=n` disables serial recovery while
keeping the same SRAM layout.

After installing the shared bootloader, use the target application's
`zephyr.signed.bin` to switch samples over serial. Keep the same partition
layout, swap mode and trusted signing key. An application update cannot
add serial recovery to a bootloader that lacks it. To receive another
update over LoRaWAN, the running application must itself support FUOTA.

When switching a RAK3372-F device from an earlier overwrite-only FUOTA build
to scratch swap, update MCUboot and the application together with the matching
merged HEX. An application update alone leaves the installed bootloader and
its trailer format unchanged. Preserve settings and modem context on the
external NOR. Do not switch modes during a pending upgrade.

With scratch swap and the MCUboot image manager enabled, `rzi_init()` calls
`rzi_boot_confirm()` after all enabled services initialize and before it
reports success by default. The FUOTA sample sets
`CONFIG_RZI_MCUBOOT_DEFER_CONFIRM=y` and confirms the image itself after
checking the update journal and joining LoRaWAN.
If initialization or confirmation fails, the caller can retry `rzi_init()`.
Resetting with an unconfirmed test image allows MCUboot to restore the
previous image. Once confirmed, later failures such as a LoRaWAN join timeout
do not trigger rollback. See [FUOTA](../api/fuota.md).

On RAK3372-F, the STM32WLE5 on-chip SUBGHZ radio
(`st,stm32wl-subghz-radio`) uses the USP driver patch
`zephyr/patches/usp_zephyr/0005-stm32wl-subghz-radio.patch`.

### Serial recovery from a running application

With MCUboot enabled, sysbuild enables the 1200-baud trigger on RAK3372,
RAK3372-F and RAK4631. The application and MCUboot share a retained boot-mode
record. The application writes it when its board trigger fires and requests a
warm reset. MCUboot consumes the request on the next boot. Set
`SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU=n` to build without serial recovery.

On RAK3372-F, the AT and FUOTA samples also accept `AT+BOOT` at the
current AT baud rate. Both the command and the 1200-baud trigger use
the same retained request. Use `ATZ` for a normal reboot.

RAK4631 enters recovery when the host changes its native USB CDC port from
another baud rate to 1200. This requires no payload or DTR change.
The recovery inactivity timer includes USB enumeration and the wait for
the host to open the port. Each SMP command restarts the 30-second timer.
Without a bootable application MCUboot stays available for recovery.

RAK3372 and RAK3372-F use LPUART1 and require the seven ASCII bytes
`RZI-DFU` at 1200 baud. The detector observes RX without changing the
application baud rate.

On RAK3372 and RAK3372-F the detector permits STOP1 and STOP2 between
requests with the default board power settings. The AT sample selects
STOP1 at startup. A falling edge after idle prevents sleep until the frame
completes, fails validation or times out after 100 ms. Only when the RX
interrupt is pending on return from STOP does the decoder relax the lower
limit for the first low pulse. The allowance is 450 microseconds on RAK3372
and 250 microseconds on RAK3372-F. All later edges use the normal limits.

When the AT adapter owns LPUART1 it keeps HSI16 available in STOP to
receive the first byte at 115200 baud. This can increase idle current.
The 1200-baud detector alone does not force HSI16 on.

RAK3372-F uses runtime power management for the external NOR and system
power management for its SPI bus. Without those settings the detector
keeps the sleep lock to preserve timing. See the
[AT sample instructions](../../samples/at/README.rst#mcuboot-serial-dfu)
for the wire format, ports, and single-slot upload behavior.

Moving from the factory Arduino or RUI3 bootloader to MCUboot requires an
initial SWD installation of the merged HEX.

Development builds use the MCUBoot default key. Production must switch to
your own signing key (this repository does not yet wire CI signing).

## Build and flash: RAK4631

```bash
west build -p always --sysbuild \
  -b rak4631/nrf52840/rzi \
  -d build/rzi-periodical-uplink \
  rzi/samples/lorawan/periodical_uplink
```

Artifact: `build/rzi-periodical-uplink/merged_rak4631_nrf52840_rzi.hex` (boot + signed
application).

Flash this sysbuild with a configured SWD runner:

```bash
west flash -d build/rzi-periodical-uplink
```

For manual programming, use the merged HEX named above. A customer
application supplies its own build wrappers; no external app scripts are
required by the SDK workflow.

Keys go in the application overlay (`app.overlay` or
`boards/rak4631_nrf52840_rzi.overlay`). Do not edit board DTS. Radio,
partitions, and USP SX1262 compatibility are already on `rak4631/nrf52840/rzi`.

## RZI RAK3372 (single slot)

```bash
west build -p always --sysbuild \
  -b rak3172/stm32wle5xx/rzi \
  -d build/rzi-periodical-uplink-3372 \
  rzi/samples/lorawan/periodical_uplink
```

The artifact is `build/rzi-periodical-uplink-3372/merged_rak3172_stm32wle5xx_rzi.hex`.
There is no slot1, so FUOTA is not available.

## RAK3372-F (external secondary slot)

The AT sample can also use [MCUboot serial DFU](../../samples/at/README.rst#mcuboot-serial-dfu)
to upload a signed image to the external secondary slot over LPUART1.

With serial DFU enabled, MCUboot saves the Zephyr hwinfo reset flags in SRAM
before clearing the hardware flags. Applications can read the saved bitmask
with `rzi_boot_get_reset_cause()` from `<rzi/boot.h>`.
Hardware RESET follows the normal MCUboot startup path. For serial recovery,
send the 1200-baud request to the running application.

```bash
west build -p always --sysbuild \
  -b rak3372_f/stm32wle5xx \
  -d build/rzi-fuota-3372f \
  rzi/samples/lorawan/fuota
```

The artifact is `build/rzi-fuota-3372f/merged_rak3372_f_stm32wle5xx.hex`.
FUOTA writes the signed image to `image-1` on the MX25L400. MCUboot copies
it over `image-0` on the next boot.
