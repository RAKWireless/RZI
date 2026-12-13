# Coding standards

Status: normative

New code in this repository must follow this document. When touching older
code, bring it into compliance in the same change when that does not break
the public API or mix unrelated edits into one commit.

See also: [api-docs.md](api-docs.md), [architecture.md](../architecture/overview.md).

The keywords **must**, **must not**, **should**, and **should not** have the
RFC 2119 meanings of MUST / MUST NOT / SHOULD / SHOULD NOT.

Naming, directories, public symbols, AT, and Kconfig follow this document.
Doxygen and compiler-annotation details for public APIs are in
[api-docs.md](api-docs.md). Architecture and ownership are in
[architecture.md](../architecture/overview.md).

## 1. Relationship to Zephyr

RZI is a Zephyr module and does not invent a second formatting style:

- Indentation, wrapping, and braces follow the repository-root
  `.clang-format` (a Zephyr copy).
- `tools/ci/check-style.sh` runs clang-format, production-library
  `@file` / `@brief` checks, and Zephyr `checkpatch.pl` (100-column width).
- `tools/ci/check-compliance.sh` runs Zephyr's `check_compliance.py` on a
  commit range. CI uses that script. CI does not gate commit messages or DCO.
- `.githooks/commit-msg` runs the same gitlint rules on the message before
  the commit is created. Body lines are at most 75 characters.
  `Signed-off-by`, `Co-authored-by`, and lines that contain a URL are exempt.
- Public headers use Zephyr-style Doxygen. Do not invent a private tag set.
- USP, LBM, loramac-node, or board symbols must not leak into the public ABI.

Local checks:

```bash
tools/ci/check-style.sh
tools/ci/check-style.sh --fix
ZEPHYR_BASE=<zephyr-checkout> tools/ci/check-compliance.sh origin/main..HEAD
tools/docs/generate-doxygen.sh
reuse lint
tools/sbom/generate-sbom.sh --allow-dirty
```

## 2. Repository layering

| Location | What belongs there |
|---|---|
| `include/rzi/` | Public C ABI. Applications may only `#include <rzi/...>` |
| `src/<service>/` | Implementation and private headers for that service |
| `src/common/` | Implementations of module-level public headers (`err.h`, `version.h`, `network_mode.h`) only. Not a product service and not a place for shared helpers |
| `samples/`, `tests/` | Samples and tests; mirror the service under test |
| `doc/` | Standards and architecture. Lowercase kebab-case names; do not repeat `rzi` |

Public headers use one subdirectory per service, matching Zephyr
`include/zephyr/<subsystem>/` and USP `include/zephyr/usp/`:

```text
include/rzi/
├── err.h
├── version.h
├── network_mode.h
├── lorawan/lorawan.h
├── lorawan/fuota.h
├── lorawan/multicast.h
├── lorawan/certification.h
├── lora/lora.h
├── power/power.h
├── storage/storage.h
├── at/at.h
└── at/uart.h
```

LoRaWAN implementation is split by responsibility:

```text
src/lorawan/
├── lorawan*.c      Public API, event dispatch, LinkCheck / DeviceTime / thin facades
├── backend/        Private contract and USP implementation
└── services/fuota/ Optional FUOTA coordinator
```

Private headers must sit next to the implementation. They must not enter
`include/rzi/` before a callable public contract exists.

### 2.1 Dependency direction

Dependencies MUST point inward through the public service boundary:

```text
application / inbound adapter
  -> public RZI API
  -> service implementation
  -> private backend contract
  -> platform or vendor API
```

Code MUST NOT skip a layer to reach a private implementation below it.
Specifically, AT is an inbound adapter rather than a core business service:

| Location | MAY depend on | MUST NOT depend on |
|---|---|---|
| `src/at/at*.c`, `src/at/at_priv.h` | AT public/private contracts and Zephyr kernel primitives | Service backends or vendor protocol APIs |
| `src/at/commands/` | AT private contracts and public `<rzi/...>` service headers | Private service/backend headers, Zephyr Settings, protocol stacks, or radio drivers |
| `src/at/adapters/` | Public AT headers and the selected transport API | Business-service backends |

An AT command that needs Storage, Power, LoRaWAN, raw LoRa, FUOTA, or another
business capability MUST call that service's public RZI API. It MUST NOT call
`settings_*`, `smtc_*`, `LoRaMac*`, Zephyr `lorawan_*`, or Zephyr `lora_*`
directly.

Shared configuration keys MUST be owned by a typed public config or service
API. Inbound adapters MUST NOT define their storage namespace, key,
representation, or migration. Adapter-private settings that have no meaning
outside that adapter MAY remain adapter-owned.

Transport and platform mechanics are narrow exceptions: an AT UART or BLE
adapter MAY use its matching Zephyr transport API, and system commands MAY use
Zephyr reboot, hardware-identity, UART-configuration, or Bluetooth-identity
APIs when no RZI business service owns that capability. Such calls MUST remain
inside the corresponding adapter or system-command implementation.

### 2.2 Service lifecycle ownership

Each service with a public lifecycle MUST have exactly one authoritative state
owned by its service core. Public state queries and lifecycle events MUST read
or originate from that same state. A backend MAY keep private flags required by
its implementation, but those flags MUST NOT become a second public source of
truth.

Backend callbacks request facts or transitions; the service core validates and
applies them. Every actual public lifecycle transition MUST emit its documented
state-change event, and the state MUST be updated before that event is
delivered. Transient operation details such as receive activity, retry counts,
and queued work SHOULD remain separate from the lifecycle enum unless they
change which public operations are valid.

Lifecycle teardown MUST serialize with callbacks and in-flight backend work.
If `stop` or `deinit` fails, ownership and the last usable lifecycle state MUST
remain retryable. An API that waits for its own dispatcher MUST reject calls
from that dispatcher's callbacks rather than deadlock.

### 2.3 Build-time configuration and runtime state

RZI SHOULD resolve fixed choices at build time and keep immutable data in
read-only storage. Reserve RAM for changing state, working buffers and data
that hardware or timing constraints require in RAM.

- Select features and backends with Kconfig. Describe fixed hardware wiring
  in Devicetree. Read physical inputs such as the RAK3172 band strap at
  startup and validate user settings against the detected hardware.
- Use `static const` for file-local command descriptors, operation tables and
  lookup tables. Build version strings from the selected dependency's version
  macros. Reuse a backend's existing validation when it covers the same
  constraint.
- Prefer static tables for fixed extensions. When an application supplies
  its own immutable table at initialization, retain a pointer and count if
  the lifetime permits. Document who owns the table and how long it must
  remain valid.
- Initialize resident services once. Keep service readiness separate from
  transient operations such as joining a network or receiving a frame.
  Ending an operation SHOULD leave the service available for the next one.
- Protect shared mutable state and operations that must run together.
  Reading an immutable table alone needs no lock. Calling a function from
  that table may still require exclusive access to a device.

When reporting RAM savings, compare the linked images for the same board
and configuration. The linker map shows where the target places each table.

## 3. Naming

### 3.1 General rules

- Source identifiers and file names must be English ASCII.
- Names describe responsibility, not implementation history. Do not keep an
  old protocol name or a one-off migration codename in a new file name.
- Do not invent abbreviations. Established domain words may stay: `AT`,
  `EUI`, `FUOTA`, `NVM`, `UART`, `USB`, `USP`, `LoRaWAN`.
- Public names must stay stable within one RZI major version.
- Unless that dependency is part of the API contract, public APIs must not
  carry a backend, board, vendor, or protocol-stack name.

### 3.2 Files and directories

- C sources, headers, and directories: lowercase `snake_case`.
- Implementations use `.c`. Public and private headers use `.h`.
- A production-library basename must remain recognizable without its path.
  Start it with the nearest stable service or package name, for example
  `at_parser.c`, `at_lorawan_join_send.c`, and `lorawan_backend.h`. Do not
  mechanically repeat structural directories such as `commands` in every
  nested file. Private file names must not repeat the repository name `rzi`.
- Backend operation-table headers end in `_ops.h`, matching their
  `struct ..._ops` type.
- Documentation: lowercase kebab-case, for example `coding-standards.md`.
- Public service headers: `include/rzi/<service>/<name>.h`.
- Dependent public APIs hang under their owning service:
  `include/rzi/at/uart.h`.
- Module-level headers may stay at `include/rzi/`: `err.h`, `init.h`,
  `version.h`, `network_mode.h`.
- Backend implementations:
  `src/<service>/backend/<service>_backend_<backend>.c`.
- Tests and samples start with the service name and then describe the behavior,
  component, or scenario under test. Do not use generic `core` directories.
  Use `api` only for a test that exclusively verifies a public API contract.

```text
include/rzi/lorawan/lorawan.h
include/rzi/lora/lora.h
include/rzi/at/uart.h
src/lorawan/lorawan.c
src/lorawan/backend/lorawan_backend.h
src/lorawan/backend/usp/lorawan_backend_usp.c
src/lora/lora.c
src/lora/backend/lora_backend.h
src/at/at.c
src/at/at_priv.h
src/at/commands/lorawan/at_lorawan.c
tests/lorawan/service/src/main.c
```

Production-library files must not use unprefixed generic names: `core.c`,
`parser.c`, `registry.c`, `internal.h`, `util.c`. Add the service name.
Reserve `main.c` for application, sample, and test entry points. Keep Zephyr
prescribed names: `CMakeLists.txt`, `Kconfig`, `module.yml`.

Board compatibility files must name the board and the purpose, for example
`rak4631_legacy_regout.c`, and must document the deletion condition.

### 3.3 Public C API

Every public RZI symbol must start with `rzi_` or `RZI_`.

Functions:

```text
rzi_<service>_<operation>()
```

Module-level operations without an owning service use `rzi_<operation>()`,
for example `rzi_init()` and `rzi_get_network_mode()`. Do not invent a service
prefix just to fit the service-specific form.

```c
rzi_init()
rzi_lorawan_join()
rzi_lorawan_send()
rzi_lorawan_register_callbacks()
rzi_power_set_pm_enabled()
rzi_at_uart_init()
```

- Use `init` to bring up a service. Do not expose a separate `start`
  operation unless initialization and processing are distinct lifecycle
  phases. `rzi_init()` prepares shared infrastructure and attaches the
  enabled LoRaWAN and raw LoRa services once. Keep radio transactions
  explicit. Initialize AT separately with the application transport.
- Use `stop` to end active processing while retaining configuration,
  subscribers, and resources intended for restart. Use `deinit` only when it
  additionally releases backend resources or callback references. A successful
  `stop` must permit a later `init`; both operations should be idempotent when
  the service is already stopped.
- Use `get_<noun>` when copying into an output parameter.
- Use `is_<state>` for boolean queries.
- Use `set_<noun>` only when changing an existing setting.
- Do not expose per-setting persistence operations such as load, save, or
  clear when get/set express the public contract. Factory reset belongs to
  the owning reset flow. Keep transport and storage operations that are the
  actual service contract, such as `rzi_storage_read()` and
  `rzi_storage_write()`.
- Do not keep two spellings of the same operation (no `get_status` and
  `status_get` together).
- Public functions must not carry a backend name.

Types:

| Kind | Form |
|---|---|
| Struct tag | `struct rzi_<service>_<noun>` |
| Enum tag | `enum rzi_<service>_<noun>` |
| Callback / handler typedef | `rzi_<service>_<purpose>_handler_t` |

Typedefs must end in `_t`. Struct and enum tags must not end in `_t`.

Constants and enumerators: uppercase `RZI_<SERVICE>_<NAME>`.

```c
RZI_LORAWAN_MAX_PAYLOAD
RZI_LORAWAN_REGION_EU_868
RZI_POWER_LOCK_FLASH
```

Header guards must be derived from the public include path:

```text
include/rzi/lorawan/lorawan.h  -> RZI_LORAWAN_LORAWAN_H
include/rzi/at/uart.h          -> RZI_AT_UART_H
include/rzi/power/power.h      -> RZI_POWER_POWER_H
```

### 3.4 Private implementation

- File-local functions and variables must be `static`.
- Private functions use lowercase `snake_case`. Actions should start with a
  verb and identify their responsibility: `publish_error()`, `map_region()`,
  `handle_join()`. Avoid vague names such as `ensure_ready()` when the
  operation can be named explicitly, for example `init_locked()`.
- File-local names need not add `rzi_` when the file context is enough.
- Private symbols that cross translation units must use the
  `rzi_<service>_` prefix.
- Backend operation implementations should use `<backend>_<operation>()`,
  for example `usp_init()` and `usp_send()`.
- Booleans use predicates: `is_initialized`, `has_event`, `enabled`.
- Name collections and bit masks explicitly: `power_lock_refs` for an array
  of counts and `lock_mask` for a set of PM lock identities.
- Include units in time values: `_ms`, `_us`, or `_ticks`. Distinguish an
  absolute deadline (`deadline_ticks`) from a relative duration
  (`time_to_deadline_ms`).
- Output parameters use `out` or an explicit result name. Do not mutate
  input objects unless the API says so.

Choose helper verbs according to their behavior:

- `get_<noun>()` retrieves or derives a value, for example
  `get_lock_mask_locked()`. Private helpers may return the value directly.
- Use PM lock terminology for power-state constraints: `rzi_power_lock_get()`
  and `rzi_power_lock_put()` acquire and release paired references. These
  references are not mutex ownership.
- `is_<state>()` checks a state or capability; `has_<noun>()` checks for
  presence, for example `is_joined()` and `has_event()`.
- `select_<noun>()` chooses a value from inputs or policy, for example
  `select_channel()`. Keep selection separate from applying
  the result when they are separate operations.
- `update_<noun>()` synchronizes or changes existing state, for example
  `update_class_b_readiness()`.
- `acquire_<noun>()` and `release_<noun>()` name paired resource or
  constraint operations.
- `init_<noun>()` initializes state. The noun may be omitted when the file
  context is enough. Document lazy or idempotent initialization and any
  additional effects, such as registering callbacks.

The `_locked` suffix means the caller must already hold the required lock;
the helper does not acquire that lock itself. Identify the lock in a nearby
comment or the function contract. Do not add `_locked` merely because a
function acquires a lock internally. For example:

```c
/* Helpers ending in _locked require the caller to hold power_policy_lock. */
static uint32_t get_lock_mask_locked(void);
```

These helper verbs and lock suffixes are RZI conventions; Zephyr's general
`snake_case` style does not prescribe these exact names.

### 3.5 AT commands

- Registered names must not include a leading `AT+`.
- Command names must be uppercase ASCII with no spaces: `DEVEUI`, `APPKEY`,
  `JOIN`.
- Handlers should be named `handle_<lowercase_command>()`.
- Command-package registration functions must be
  `rzi_at_<package>_register()`.
- Multi-domain packages should use subdirectories (`commands/lorawan/`) and
  split files by stable domain. Do not create one file per command.
- Descriptors, help, allowed operations, and handlers must stay in one
  `struct rzi_at_command` array. Do not invent a `_def.h` copy of the
  metadata.
- Responses and unsolicited events must follow the documented RUI3 syntax.
  Implementation-private names must not leak into command names.

### 3.6 Kconfig, Devicetree, and build

- Kconfig: `RZI_<SERVICE>_<OPTION>`. One `zephyr/Kconfig.<service>` file
  per service (`storage`, `lorawan`, `lora`, `at`, `power`). The
  MCUboot contract lives in `zephyr/Kconfig.boot`. Child options keep
  the full parent prefix, for example `RZI_LORAWAN_FUOTA_*` under
  `RZI_LORAWAN_FUOTA`.
- Internal CMake variables should be uppercase `RZI_<NAME>`.
- RZI-owned DTS properties use lowercase kebab-case. Bindings should carry
  an appropriate vendor prefix.
- Sample aliases: `rzi-<service>-<role>`; in C that is
  `DT_ALIAS(rzi_at_uart)`.
- Sample and test names handed to Zephyr tools should start with `rzi_`.

## 4. Headers and includes

Applications and samples include only public headers:

```c
#include <rzi/lorawan/lorawan.h>
#include <rzi/power/power.h>
#include <rzi/at/at.h>
```

- Public headers must have `#ifndef` guards and C++ `extern "C"` guards.
- Public headers may contain RZI types, standard C types, and only the
  unavoidable stable Zephyr types at I/O boundaries (for example
  `struct device`).
- Implementations include each other with relative paths or the current
  service's private headers. Do not put private contracts in `include/rzi/`.
- Include order: matching module header, C standard / POSIX, Zephyr, RZI
  public headers, this service's private headers. Keep blank-line grouping
  consistent with the existing file; clang-format finishes the rest.

## 5. Errors, return values, and asynchrony

Public functions:

- Return `0` on success and a negative `enum rzi_err` on failure.
  See [error-codes.md](../api/error-codes.md). Do not return POSIX errno.
- Validate arguments before entering a backend.
- If `0` only means "request accepted", the header and `@retval` must say
  so. Completion uses a typed event callback; applications must not guess.
- Asynchronous request data must be copied before return, or the lifetime
  must be fixed in the contract.
- Avoid heap allocation in the base configuration.
- Remain source-compatible within one major version.

USP / LBM / loramac-node types, enums, or thread models must not appear in
public headers or public types.

## 6. Concurrency and context

- Default: public functions are thread-context only. ISR callers return
  `-RZI_ERR_ISR`.
- Callbacks run serially on the documented thread (LoRaWAN uses the
  dispatcher thread). Do not assume they may block or re-enter arbitrarily.
- Pointers passed to a callback are valid only for that invocation. Data
  that must outlive the call must be copied.
- Cross-thread queues have a fixed length. Overflow must be observable.
  Silent loss without a query path is not allowed.
- Lock scope belongs in implementation comments. Do not call a public API
  that can re-enter the same service while holding a lock, unless that API
  explicitly allows it.

## 7. Comments and Doxygen

Every file starts with REUSE copyright and license tags, which `west spdx`
copies into firmware SBOMs (see [sbom.md](sbom.md)):

```c
/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
```

Use `#` comments in CMake, Kconfig, YAML, and scripts. Files that cannot
carry a comment (Markdown, JSON, binaries, patches) are covered by
`REUSE.toml`. `reuse lint` must pass.

Every production-library `.c` / `.h` must have:

```c
/**
 * @file
 * @brief One-line file purpose.
 */
```

Public headers also need `@defgroup`, `@since`, `@version`, and a closing
`/** @} */` at the end of the file. Private `.c` files must not define a
public group.

Public functions must document `@brief`, `@param`, `@retval` / `@return`,
thread context, and asynchronous semantics. Details and `__must_check` /
`__printf_like` / `__deprecated` are in [api-docs.md](api-docs.md).

Private `static` functions do not need mechanical Doxygen. Explain *why*,
not a restatement of the name.

Comments and public documentation strings are English, matching the existing
headers and Zephyr. All maintained documentation under `doc/` is English.

## 8. Tests and samples

- Test directories name the subject or scenario: `tests/lorawan/service`,
  `tests/at/framework`, and `tests/power/api`.
- When testing a private contract, add `src/<service>` to the include path
  and include private headers such as `backend/lorawan_backend.h`. Do not
  copy the contract for the test.
- Samples demonstrate the public API. They do not bypass the service to call
  a backend.
- `samples/` and `tests/` do not require file-level Doxygen.
- Low-power samples must not `sleep(fixed duration)` during an in-flight
  Class A exchange to race the RX windows. Join and send from callbacks,
  schedule later uplinks with delayed work, and leave the main thread blocked.

## 9. Commits

Commit messages follow Conventional Commits:

```text
<type>(<scope>): <subject>
```

Common types: `feat`, `fix`, `docs`, `refactor`, `test`, `build`. Scope is
the service name (`lorawan`, `power`, `at`). The subject is
imperative, lowercase, and has no trailing period.

One commit does one thing. Format with `tools/ci/check-style.sh --fix`. Do
not mix clang-format and logic changes in the same "while we are here"
commit unless the surface area is tiny.

The subject uses a `type:` or `type(scope):` prefix. The body is required.
Titles are at most 75 characters. The local commit-msg hook accepts `feat`,
`fix`, `docs`, `style`, `refactor`, `perf`, `test`, `build`, `ci`, `chore`,
and `revert` types, with an optional scope and breaking-change `!` marker.
Wrap body lines at 75 characters. `.githooks/commit-msg` rejects a longer
line. Each commit ends with `Signed-off-by: Name <email>`. `git commit -s`
adds that line from the configured committer. The local hook rejects a
commit whose author line does not match that trailer. CI does not.

PR branches are updated with rebase rather than merge. Merge through
**Create a merge commit**, **Rebase and merge**, or **Squash and merge** after
the applicable review requirements and a passing `CI required` gate. The designated maintainer has a PR-only review exception;
CI still applies. See [CONTRIBUTING.md](https://github.com/RAKWireless/RZI/blob/main/CONTRIBUTING.md) for commands and
[maintainer-workflow.md](maintainer-workflow.md) for repository protections.

## 10. Review checklist

- [ ] Files and directories are lowercase `snake_case`. Production-library
      files carry a service prefix.
- [ ] Service headers live under `include/rzi/<service>/`; module-level
      headers may live directly under `include/rzi/`. Applications only
      `#include <rzi/...>`.
- [ ] Public symbols are `rzi_` / `RZI_`. Functions are
      `rzi_<service>_<operation>()`, or `rzi_<operation>()` for module-level APIs.
- [ ] Header guards match the include path.
- [ ] Private helper verbs describe their behavior; boolean names and time
      units are explicit. `_locked` helpers document the required lock.
- [ ] Backend / board / protocol-stack names did not enter the public API.
- [ ] AT business commands use public RZI service APIs and do not include
      private service/backend headers or call protocol stacks, Settings, or
      radio drivers directly.
- [ ] AT transport and system-platform exceptions remain in their owning
      adapter or system-command implementation.
- [ ] [Build-time configuration and runtime state](#23-build-time-configuration-and-runtime-state)
      are separated. Each RAM copy, runtime registration step and lock has a
      specific purpose.
- [ ] Each service lifecycle has one authoritative service-core state; backend
      flags do not become a second public state source.
- [ ] AT command names have no `AT+` and are uppercase ASCII.
- [ ] Return values and asynchronous completion are not mixed. Errors are
      negative `RZI_ERR_*` values.
- [ ] Thread / ISR / callback context is documented.
- [ ] Production-library `.c` / `.h` files have `@file` and `@brief`.
- [ ] New files carry `SPDX-FileCopyrightText` and `SPDX-License-Identifier`;
      `reuse lint` passes.
- [ ] `tools/ci/check-style.sh` passes.
- [ ] `tools/ci/check-compliance.sh` passes for the commit range.
- [ ] Commits contain `Signed-off-by`.

Naming and layering are code-review items even when tools cannot detect
them.
