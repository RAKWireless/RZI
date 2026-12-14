# Changelog

## V0.1.0 - Unreleased

<!-- Replace Unreleased with the actual release date when publishing. -->

### Added

### Changed

### Fixed

- Retry a transient FUOTA fragment Flash write once when readback confirms
  that reprogramming is safe.
- Reboot without swapping after an incomplete FUOTA transfer finishes its
  status exchange or times out, then rejoin and report the stored failure.

### Known issues

### Upgrade notes
