# FUOTA design and implementation summary (156-169)

Date: 2026-12-01
Applies to: `fuota` (`2663070` plus local uncommitted fixes)
Audience: colleagues who need to understand or merge this change
Organization: chapters follow the **runtime order**, each tagged with the ticket numbers, and each uses the same four parts: **why / interface and data flow / code location / pitfalls and trade-offs**.

---

## Current implementation status (2026-12-01)

Applies to fuota@2663070 plus local uncommitted fixes. The new design allows equal and lower target versions through business validation; deltas must match the running base_version.

- Both package types enter FULL_WINDOW_CLOSING under the lock on session end, freezing the round against new Setup, late writes and duplicate completion.
- finish_window() verifies successful reconstruction/storage, then calls verify_stored(slot, bytes, install) before branching. bytes excludes fragment padding; expected kinds are 0 for full and 1 for delta.
- Validation failures record a reason and clear the receive area: slot1 for full, the patch area for delta. Rejected deltas do not erase/write slot1. Failure to read the running version rejects a delta with an IO error. The failure is stored in the same durable result record as a successful upgrade, then the device waits for the same status window and reboots without requesting a slot swap. FPort 101 is sent as a confirmed uplink after the next boot.
- Valid deltas restore, write and flush slot1. Failure clears slot1 and records DELTA_APPLY_FAIL. image_ready is set only after the image is in place.
- Both types use finish_try_apply() → apply_image(true) → MCUboot TEST → reboot hook. Delta has an immediate deadline because its session ended, but waits for control transmissions to become idle. Full retains the status-answer or 30-second deadline policy.

### Remaining new-design work

Delta validation/restoration still starts at session end; an earlier status answer cannot release it. pending_target_version persistence, product reboot permission and random delay remain unimplemented. device_code=0 skips model matching. Full skips the zero base-version check if the running version cannot be read. Delta workspace checks have not moved into the Verifier. MCUboot signature, confirm/revert and final FPort 101 reporting still require end-to-end acceptance.

## 0. One-page overview

### 0.1 Where the data comes from and goes

```text
[host]   167 sign  --> 165 full package
                      169 delta package (two signed images)
                                 |
                                 v
[air]    LNS delivers fragments (TS004/TS005)
                                 |
                                 v
[device] reception (161/157) --> header checks (161)
                                 |
                     reject --> erase target + reason (158/161)
                                 |
                     accept --> install (157, using the 156 decoder)
                                 |
                              boot_request_upgrade(TEST) --> reboot
                                 |
                         MCUboot verifies --> new image runs (confirm not implemented, ticket 160)
```

### 0.2 Ticket vs module vs code

| Ticket | Module | Main code |
|---|---|---|
| 167 | signing | build configuration (`CONFIG_BOOT_SIGNATURE_KEY_FILE`) + MCUboot `imgtool` |
| 165 | full package + vectors | `tools/builds/pack_image.py`, `fuota_package.py` |
| 169 | delta package | `pack_image.py diff`, `build/hpatch-host` |
| 161 | header checks + state machine | `fuota_header.c`, `lorawan_fuota.c` |
| 157 | installation | `fuota_install.c`, `lorawan_fuota.c` |
| 156 | delta decoding | `fuota_diff.c` + HPatchLite/tinyuz |
| 158 | failure handling | `lorawan_fuota.c` (`finish_window`) |

> Suggested reading order: this chapter, then chapter 1 (package), 2 (checks), 3 (install), 4 (failure), 5 (state), 6 (storage).
> **Diff applicability (short version)**: incremental changes suit diffing (patch ~ code change); large feature branches and configuration/partition changes approach the full image and should ship full. Measurements in section 1.1.

---

## 1. Package and toolchain (167 / 165 / 169)

### Why

The device and the Server agree on exactly one package: **payload + 32-byte business header**. The payload is either a complete signed image or a patch. The signature proves authenticity, the CRC proves the content is intact, and the MD5 is used by the Server for whole-package verification; the three never overlap.

### Interface and data flow

```text
zephyr.bin --167 sign--> zephyr.signed.bin
             --165 pack--> firmware.bin (header + full image)
             --169 diff--> firmware.bin (header + patch)
```

- Header magic `@RAK`; the CRC covers the payload only.
- Both sides of a delta must be **signed images** signed with the **same key**, otherwise host verification fails.
- Tool order: hdiffi produces the patch, hpatchi restores it, imgtool verifies the signature, the result is compared byte-for-byte with the target image, and only then is the package written.
- Signing: done by the build system (sysbuild invokes imgtool); when the build machine cannot hold the private key, sign with imgtool in the controlled signing environment. Both versions of a diff must share the key.

### Code location

- Signing: `zephyr.signed.bin` is produced by sysbuild's imgtool; the repository provides no signing script.
- `pack_image.py pack/vectors/verify`: all go through `fuota_package.build_firmware()`.
- `pack_image.py diff`: inserts the patch before `build_firmware()` and the host acceptance after it.

### Pitfalls and trade-offs

| Item | Note |
|---|---|
| Key | sysbuild defaults to `root-rsa-2048.pem`; the test signature must use the same key or you get `No signature found` |
| Capacity | incremental changes produce patches close to 1:1; large changes approach the full image. See section 1.1 |
| Old format | `FUOT` vectors are obsolete; use `@RAK` |

### 1.1 Measured diff capacity (A/B/C)

| Scenario | Baseline | Change | Patch | Conclusion |
|---|---|---|---|---|
| A | same build | +32 B probe | 6,427 B | minimal increment, diff works |
| B | 11-17 build (last byte changed) | 11-26 build (5 upstream commits + this wiring) | **103,500 B** | too large, **use the full image** |
| C-L1 | `76cb6ce` | +44 B (one function) | 3,942 B | increment ~1:1 |
| C-L2 | `76cb6ce` | +260 B (four functions) | 4,342 B | increment ~1:1 |
| C-L3 | `76cb6ce` | +4.8 KB (4 KB table + 8 functions) | 5,124 B | still far below 32 KB |

Conclusions:

1. **Incremental changes on the same product line suit diffing**; the patch tracks the code change roughly 1:1, with about 3.9 KB of fixed overhead.
2. **The 32 KB `fuota_delta` covers roughly 25-30 KB of code change.**
3. **Large feature branches and configuration/partition changes do not suit diffing**: the image is relaid out and the patch approaches the full image (scenario B, 103.5 KB), so ship the full image.
4. Rule: patch <= 32 KB uses diff, otherwise fall back to full.

> Full conditions and reproduction commands for A/B/C are in `notes/C1-测量记录.md` (not committed).
---

## 2. Reception and header checks (161)

### Why

Fragments arrive as a stream, so they must be stored while receiving. But "is this package for me, is the kind right, is the content intact, is the base correct" can only be decided once everything has arrived and the CRC can be computed. Hence **storage and verification are separate**: store by logical offset first, verify once before installation.

### Interface and data flow

32-byte header rules (field offsets exist only in `fuota_header.c`):

| Field | Rule | Reason |
|---|---|---|
| magic | `@RAK` | 0x11 |
| header_version | 1 | 0x11 |
| header_length | 32 | 0x11 |
| product_id | byte0 == `device_code`; 1-3 == 0 | 0x12 |
| target_version | **not checked** (same and lower versions allowed) | - |
| base_version | diff == running; full == 0 | 0x14 |
| package_kind | matches the Descriptor | 0x11 |
| diff_algo | 0 full, 1 diff | 0x11 |
| flags | 0 | 0x11 |
| image_length | == payload length | 0x15 |
| crc32 | payload only | 0x16 |

### Code location

- `verify_stored()`: reads 32 B from the header cache, fills `expect`, calls `fuota_hdr_verify()`.
- The payload read callback maps logical offset `-32` to the target area.
- Failure: erase target -> record `last_reason` -> the same status wait as success -> persist the result -> reboot without `boot_request_upgrade`. If the record cannot be stored or the reboot call fails, the device stays in `FAILED` and sends the confirmed uplink immediately.

### Pitfalls and trade-offs

| Item | Note |
|---|---|
| Same version | The new design explicitly allows it; the old AC says "reject same version" and needs a PM wording update |
| Header location | The design says `storage.header_slot`; the implementation uses the second scratch sector because storage is occupied by NVS |
| Check timing | The design wants Class C kept during VERIFYING; the current code restores Class A before checking (upstream structure) |
| Non-RAK | `RAK1` still has no partition. A received image with no `@RAK` trailer skips the business-header checks |

---

## 3. Installation (157 / 156)

### Why

The install layer only turns a payload into a bootable image in slot1; it does not care where the package came from or whether it is valid. The header is handled by 161, so the install interface only looks at `header_length` and does not re-check magic/CRC.

### Interface and data flow

```c
int rzi_fuota_install(uint32_t descriptor, uint16_t header_length,
                      const struct rzi_fuota_install_io *io);
```

- `read_pkg` points at the **payload** (offset 0 = first payload byte); `pkg_size` is the whole package length.
- Full: copy into slot1 in 256-byte chunks, then flush.
- Delta: `read_slot0` (running image) + `read_pkg` (patch) -> `write_slot1` (flash_img).
- On failure it returns a negative error and neither sets pending nor calls Boot.

Decoder (156): HPatchLite + tinyuz, dictionary <= 512, restore cache 256 B, patch cache 192 B, decompression input 64 B; no heap; the `CONFIG_RZI_LORAWAN_FUOTA_DIFF` switch defaults to `n`.

### Code location

- `fuota_install.c`: full-copy / delta-restore branches.
- `fuota_diff.c`: callback `rzi_fuota_diff_patch_io()` plus the memory version.
- `lorawan_fuota.c`: `finish_window()` -> `install_delta_pkg()`.

### Pitfalls and trade-offs

| Item | Note |
|---|---|
| Header stripping | The header is split into scratch while fragments are written, so slot1 already starts with the image at offset 0; no 172 KB move is needed |
| Flash footprint | Enabling diff links hpatch_lite + tuz; with it off the symbols are absent |
| RAM | The delta path uses fixed caches and stack only; bss is about 57 KB of 64 KB, so the margin is small |

---

## 4. Failure handling (158)

### Why

A bad package must never boot, and a failure must leave a trace. The rule: **erase the target, do not set pending, record the reason, hand it to reporting**.

### Interface and data flow

| Scenario | Action | Internal reason |
|---|---|---|
| header check failure | erase the receive area, persist the reason, wait, then reboot without a swap | 0x11-0x16 |
| delta install failure | erase slot1 (delta is left for the next Setup) -> `FAILED` | 0x05 |
| erase/write failure | record | 0x07 |
| reception incomplete | report | 0x08 |

### Code location

- `finish_window()`: the check-failure branch and the `install_delta_pkg()` failure branch.
- `status.reason`: `enum rzi_fuota_reason`, an internal reason. The application maps it to an FPort 101 event code and reason byte.

### Pitfalls and trade-offs

| Item | Note |
|---|---|
| Header rejection | reboot without a slot swap. The FPort 101 event is stored first and sent after the next boot, on the same confirmed-uplink path as a successful upgrade |
| Other failures | a delta apply failure or an incomplete transfer stays up, stores the result, and sends it immediately |

---

## 5. State machine (161)

### Why

Separating configuration, reception, verification and installation makes the process observable and failures locatable.

### Data flow

```text
IDLE --joined--> PRECONFIG --first fragment--> RECEIVING --complete--> VERIFYING
                                                                        |
                                    reject --> erase --> INSTALLING --> reboot (no swap)
                                                                        |
                                    accept --> INSTALLING --> TEST reboot
```

Eight values: `IDLE/PRECONFIG/RECEIVING/VERIFYING/INSTALLING/RUNNING_NEW/REPORTING/FAILED`.

### Code location

- `set_state_locked()`; the first fragment sets `RECEIVING` in `fuota_store()`; `finish_window()` sets `VERIFYING`/`INSTALLING`/`FAILED`.

### Pitfalls and trade-offs

| Item | Note |
|---|---|
| `RUNNING_NEW`/`REPORTING` | declared but not driven (they depend on confirm and full reporting) |
| `MCUBOOT` | present in the design, absent here: the bootloader phase is not observable from the application |

---

## 6. Storage and partitions (cross-cutting)

| Partition | Address/size | Purpose |
|---|---|---|
| slot1 | external `0x00000` / 208 KB | full image, delta output |
| scratch | `0x34000` / 8 KB | first sector stages one NOR sector while fragments are written |
| `fuota_delta` | `0x36000` / 32 KB | delta payload |
| storage | `0x3e000` / 8 KB | NVS (AT configuration) |
| `lora_context` | `0x40000` / 8 KB | LBM context |

Logical mapping:

```text
full bytes  -> slot1[off]
diff bytes  -> fuota_delta[off]
```

Pitfall: the header should go to storage, but storage is occupied by NVS; using the second scratch sector is a board-level deviation that must be noted in the design.

---

## 7. Gaps versus the `_new` design

| Item | Current state | Owner |
|---|---|---|
| confirm / rollback | not implemented | ticket 160 |
| reboot jitter after pending | not implemented | ticket 160 |
| `T_status_hold` | not implemented | ticket 163 |
| full reporting | reason code only | task 17 (no ticket) |
| Host MCU | RAK1 rejected | design pending |
| `cap_delta` | not set | task 18 |
| `cap_rollback` | set via `IS_ENABLED(CONFIG_MCUBOOT_BOOTLOADER_MODE_SWAP_SCRATCH)` | upstream 8819106 |
| FEC rows in storage | not implemented | optional |

---

## 8. Code index and tests

| Function | File |
|---|---|
| Header parse/check | `src/lorawan/services/fuota/fuota_header.c/.h` |
| Delta decoding | `fuota_diff.c/.h` |
| Installation | `fuota_install.c/.h` |
| Service/state/routing | `lorawan_fuota.c` |
| Configuration | `zephyr/Kconfig.lorawan` |
| Tests | `tests/lorawan/fuota_header|fuota_diff|fuota_install` |
| Tools | `tools/builds/*.py` |

Verification entry points: `usage_en.md` section 5 (host tests) and section 9 (board checks without an LNS).
