# Storage API

Status: implemented

`include/rzi/storage/storage.h` is the only persistent key-value interface
used by RZI services. Service and AT code must not call Zephyr settings,
NVS, or flash APIs directly.

See also: [error-codes.md](error-codes.md),
[at-command-compatibility.md](../compatibility/at-commands.md),
[architecture.md](../architecture/overview.md) `10.

The Zephyr adapter is `src/storage/storage_settings.c`.
`CONFIG_RZI_STORAGE` enables the service; the application still selects
the Zephyr settings backend. Write and delete take `RZI_POWER_LOCK_FLASH`
when `CONFIG_RZI_POWER` is enabled.

## Contract

- `rzi_storage_init()` is idempotent and thread-context only. An ISR
  caller returns `-RZI_ERR_ISR`.
- Keys are composed as `<namespace>/<key>`.
- Read requires an exact stored-size match and returns `-RZI_ERR_TOO_LARGE`
  otherwise.
- Write replaces one complete value.
- Delete returns `-RZI_ERR_NOT_FOUND` when no value exists.
- Backend operations are serialized by the service.
- Empty, absolute, trailing-slash, and double-slash paths are rejected.
- Composed names longer than 63 characters return `-RZI_ERR_TOO_LARGE`.
- Settings or flash failures are mapped to `-RZI_ERR_IO`.

Namespaces belong to services. A service must not read, rewrite, or delete
another service's namespace.

Callers must stay in thread context.

## Board partitions

Every product board reserves separate areas for Zephyr settings and the
LoRa Basics Modem context so direct modem flash writes never share sectors
with NVS. On RAK3172, settings uses `storage_partition` at `0x3c000`
(8 KiB) and the modem uses `lora_context_partition` at `0x3e000` (8 KiB),
relative to internal flash at `0x08000000`. On RAK3372-F, the same
partitions reside on the MX25L400 at offsets `0x3e000` and `0x40000`,
respectively, with 8 KiB each.

RAK4631 splits its tail 32 KiB into `storage_partition` at `0xf8000`
(24 KiB) and `lora_context_partition` at `0xfe000` (8 KiB). RAK3362 splits
its tail 36 KiB RRAM into `storage_partition` at `0x174000` (28 KiB) and
`lora_context_partition` at `0x17b000` (8 KiB). The 8 KiB settings areas
span four 2 KiB erase pages on the STM32WLE5 internal flash and two 4 KiB
erase sectors on the MX25L400.

The AT sample enables RZI storage with settings NVS. The periodic-uplink
sample leaves RZI storage disabled and reads credentials from devicetree;
the modem still saves its own protocol context through its native HAL.
These are independent storage paths.

The RAK3172-F AT configuration enables `NVS_INIT_BAD_MEMORY_REGION`.
If NVS finds every sector closed and cannot recover the filesystem, it
erases the settings region and creates a new NVS. The RAK3172 AT
configuration leaves this option disabled and reports an initialization
error instead. This option is destructive recovery, not data migration.

The provided USP modem HAL updates context using read/erase/write of a
whole flash page. It has no redundant transactional copy, and the current
implementation ignores flash-operation return values. Abrupt power loss
during an update can therefore lose context; settings NVS tests do not
validate or repair this separate protocol-context path. The 8 KiB context
area has no room beyond the HAL's 8 KiB store-and-forward offset, so the
current board applications leave store-and-forward disabled.

`tests/storage/api` includes an NVS scenario using the same 8 KiB area,
2 KiB erase pages, and 8-byte write alignment. It checks value replacement,
exact-size reads, missing-key deletion, garbage collection, and retention
when rerun with the same simulator flash file. Hardware reset and power-cut
testing remain separate acceptance checks.

## AT serial number

With `CONFIG_RZI_AT_NVM=y`, the AT service loads `rzi/sn` at initialization.
Use an 18-byte field, padded with zeros for shorter serial numbers. All
18 bytes can hold characters. The reader also accepts legacy 17-byte
records and 19-byte records with a trailing NUL. Both `ATR` and `AT+FACTORY`
preserve `rzi/sn`. The alias remains limited to 16 characters.

## LoRaWAN credentials

The LoRaWAN service uses namespace `lorawan` when `CONFIG_RZI_STORAGE=y`.
A missing credential stays unset until provisioned.

| Key | Content |
|---|---|
| `deveui` | 8-byte DevEUI |
| `joineui` | 8-byte JoinEUI (RUI3 AppEUI) |
| `appkey` | 16-byte AppKey |
| `genappkey` | 16-byte GenAppKey, absent until set |
| `devaddr` | 4-byte ABP device address, host byte order |
| `nwkskey` | 16-byte ABP network session key |
| `appskey` | 16-byte ABP application session key |
| `njm` | `0` ABP, `1` OTAA |

`devaddr`, `nwkskey`, and `appskey` are the ABP values used by the next
ABP join. After an OTAA join, the matching getters read the stack instead
of these stored bytes.

## Shared LoRaWAN configuration

LoRaWAN API and AT commands share namespace `lorawan`. The central schema in
`src/lorawan/lorawan_settings.c` owns expected lengths, defaults, validation,
cache state, and the factory-reset manifest.

| Key | Content |
|---|---|
| `region` | One-byte public region enum |
| `pnm` | One byte, 1 for public or 0 for private sync word |
| `lbt` | One byte, 1 for enabled or 0 for disabled |
| `lbtrssi` | Signed 16-bit threshold in dBm, host byte order |
| `lbtscan` | Positive 32-bit duration in ms, host byte order |
| `csma` | One byte, 1 for enabled or 0 for disabled |
| `csmap` | Three bytes in order, max channel changes (1–6), backoff enabled (0 or 1), max backoffs (1–6) |
| `cfm` | One-byte confirmed-uplink default |
| `rety` | One-byte retry policy, 0–7 |
| `netid` | Four-byte configured NetID fallback, host byte order |
| `chmask` | Channel-mask words; explicit zero means no restriction |

The backend controls join retries. The AT parser accepts the RUI3 policy
fields for syntax compatibility and does not store them.

On upgrade, missing network, LBT and CSMA keys preserve the modem defaults.
CSMA parameters are restored before the switch. A build without CSMA skips
both records. Clearing LoRaWAN settings deletes them in either build.
Startup restores explicit settings without writing them back. After startup,
USP reads the current region, configured EUIs, public/private sync word, LBT and supported CSMA values
from the modem. The RZI cache tracks committed settings for startup and
recovery. Use the LoRaWAN APIs for service-owned keys.

## Versioned customer records

The original raw read/write API remains unchanged. For evolving application
configuration, use `rzi_storage_write_record()` / `rzi_storage_read_record()`.
Records have a fixed 12-byte little-endian header: magic (4 bytes), application
schema version (2), payload length (2), CRC32 (4). CRC covers the first eight
header bytes followed by payload. Payload contents and migration rules belong
to the customer. This is corruption detection, not encryption or authentication.

A record is one settings value, so related fields are replaced together through
NVS. This does not make writes to several keys transactional. Reads validate
length and CRC before copying any outputs. Unsupported customer versions are
returned to the caller as version metadata; the caller decides whether to
migrate.

For example, v1 stored a four-byte interval; v2 adds a four-byte threshold:

```c
#include <rzi/storage/storage.h>
#include <zephyr/sys/byteorder.h>

static int load_customer_config(uint32_t *interval, uint32_t *threshold)
{
    uint8_t data[8];
    uint16_t version;
    size_t size;
    int rc = rzi_storage_read_record("app", "config", &version,
                                     data, sizeof(data), &size);

    if (rc != 0) {
        return rc; /* Caller supplies defaults only for NOT_FOUND. */
    }
    if (version == 1 && size == 4) {
        sys_put_le32(80, data + 4);
        rc = rzi_storage_write_record("app", "config", 2, data, sizeof(data));
        if (rc != 0) {
            return rc; /* Old record remains authoritative if saving failed. */
        }
    } else if (version != 2 || size != sizeof(data)) {
        return -RZI_ERR_NOT_SUPPORTED; /* Preserve unknown future schemas. */
    }
    *interval = sys_get_le32(data);
    *threshold = sys_get_le32(data + 4);
    return 0;
}
```

Encode fields explicitly rather than writing C struct padding or pointers.
`CONFIG_RZI_STORAGE_RECORD_MAX_SIZE` limits payload and scratch-buffer size
(default 256 bytes). Each read/write uses a scratch buffer of that size plus
12 bytes on the calling thread's stack. Backend per-value limits also apply.
Existing raw values do not become versioned automatically: migrate deliberately
or choose a new key. Record and raw APIs share the same namespace and key space.

## Capacity accounting and budgets

`rzi_storage_get_info()` reports NVS-managed bytes, the backend free-space
estimate, sector size and contiguous space in the current sector. Other settings
backends return NOT_SUPPORTED. The snapshot does not reserve space; concurrent
writers and settings metadata can reduce what a subsequent write can store.
`rzi_storage_get_usage("app", &usage)` counts live keys, relative key-name bytes,
and stored value bytes within the namespace. These logical totals exclude NVS
alignment and metadata. Queries read storage and should be diagnostic operations,
not part of a high-frequency sampling loop.

For the 8 KiB / four-sector STM32WLE5 layout, NVS reserves a sector for garbage
collection. Do not budget all 8192 bytes as customer payload. A conservative
initial engineering budget is at most 2 KiB of live customer values, leaving
room for framework keys, names, records and garbage collection; validate the
actual key count and churn with capacity queries and ENOSPC tests. This budget
is guidance, not an enforced quota or a guaranteed allocation. Writes that run
out of space return `-RZI_ERR_NO_RESOURCE`; callers must handle it.

Namespaces prevent key collisions but share physical capacity. This change
preserves existing board partitions and user data. Products requiring guaranteed
independent customer capacity must reserve a separate partition/backend before
shipping; a namespace alone cannot provide that guarantee. Large telemetry
queues and high-frequency samples should not use this small settings partition.

## Security and reset limits

The storage service does not encrypt secret values. Credentials remain readable
through the documented interfaces. Protocol-stack context storage is managed by
the selected backend and is independent of this settings service.

`rzi_lorawan_clear_settings()` clears credentials in the idle backend first,
then deletes registered `lorawan` settings. Leave before resetting a joining
or joined device. A backend failure prevents deletion.

With storage enabled, RZI writes the one-byte value 1 to `lorawan/clearing`
before deleting the first setting. If writing the marker fails, the saved
settings remain intact. Once the marker is stored, RZI deletes the registered
keys, invalidates the cache and removes the marker last. A storage failure
blocks access to saved settings in this boot until the caller retries the clear.

After a restart, the first settings read or write checks the marker, even
before `rzi_init()`. When the marker is present, RZI finishes the deletion
first. Already absent keys are harmless. If recovery fails, the operation
returns an error and the next access retries recovery. An absent marker
preserves existing installations without a migration.

The AT adapter separately clears its own system keys and reboots. Customer
namespaces and protocol-stack NVM, including DevNonce, are preserved.
