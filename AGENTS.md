# RZI Code Review Guidance

## Code Review Rules

### Public API compatibility

- Flag changes to `include/rzi/` or its implementation that break existing applications through changed signatures, return values, error codes, callback behavior, or object lifetimes. For an intentional breaking change, check that the migration path is documented.
- Keep backend types and headers private. Flag new public declarations or transitive includes that make an application depend on a particular radio or protocol backend.

### LoRaWAN request and callback behavior

- Trace successful, failed, timed-out, canceled, and retried requests against the existing public contract. Flag missing or duplicate completions, callbacks delivered in an incompatible execution context, and late completions that affect a newer request.
- When a change touches persisted LoRaWAN state, check that a failed write or a reboot cannot leave runtime state and restored state inconsistent with the documented behavior.

### Board compatibility and firmware upgrades

- For Devicetree, Kconfig, sysbuild, or Flash layout changes, check the affected supported board variants and build configurations. Flag changes that break a board's build, hardware initialization, or boot path.
- For partition or persistent storage changes, check that an upgrade preserves existing settings and data. When a layout or format change is intentional, check that the migration path accounts for devices already in the field.
