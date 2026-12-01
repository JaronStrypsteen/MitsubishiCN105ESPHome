# Changelog

All notable changes to this project are documented here. The release workflow
requires a `## [version]` section matching the `vX.Y.Z` tag and the version in
`custom_components/mitsubishi_climate_proxy/manifest.json`.

## [Unreleased]

### Added

- `request_diagnostics_sensor`: compact per-request state, last response/timeout
  age, and timeout counters.
- Raw `0x62` capture entries now include a millisecond timestamp.
- Release workflow, changelog, and release-note extraction helper.

### Fixed

- Restored `BOOST`/`AWAY` preset state is now marked dirty and sent to the unit;
  it no longer leaves `wantedSettings` blocking reported setpoints.
- BOOST expiry and turning OFF during AWAY now clear the persisted preset
  snapshot, so an expired preset cannot return after reboot.
- Cycle timeouts and reconnects clear scheduler `awaiting` flags, preventing a
  late response from advancing a new cycle.
- Lossnay `0x09` frames now require the `data[8]` byte used for the actual AUTO
  mode instead of accepting a truncated 6-byte payload.
- Immediate UART write failures are queued for retry instead of silently
  dropping function packets.
- SET ACK tracking now uses a FIFO, so a late ACK cannot acknowledge a newer SET.
- Invalid low nonzero encoding-B bytes fall back to encoding A instead of
  producing a large negative temperature.
- The Home Assistant proxy now respects the source entity's temperature unit
  and the coordinator helper's documented °F unit; missing min/max bounds no
  longer get double-converted.
- Python schema tests now merge the base entity config before checking
  dependency errors, so CI tests the intended validators.

### Changed

- Low-level UART reinit uses the configured port index and only reconfigures
  pins that are explicitly known; it no longer casts the UART parent to a
  concrete IDF implementation or invents fallback pins.
- Added a 2400-baud warning at UART setup.
- Removed unused deferred-write helpers, mutex scaffolding, and the empty
  component generator.

## [2026.11.1] - 2026-11-30

### Added

- Runtime `temperature_table_select`.
- Rolling raw `0x62` capture and clear button.
- Opt-in `supports.restore_presets` for BOOST/AWAY persistence.
- `write_ack_timeout` and unacked-write diagnostics.
- Late/unsolicited response decoding that does not refresh the status watchdog.

### Fixed

- Preserved `HEAT_COOL` bands and stale-setpoint grace behavior.
- Per-byte UART timestamps for partial-frame timeout detection.
- Bounded deferred-write queue with priority and generation coalescing.
