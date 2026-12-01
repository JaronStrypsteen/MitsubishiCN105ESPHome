# MSZ-AY35VGK verification guide

This guide is for an `MSZ-AY35VGK` used as a conservative example. Treat every optional feature as unverified until raw logs confirm it on your own unit; evidence from `MSZ-AY35VGKP` is **not** proof that a feature exists on the non-P model.

The tuned example is [`examples/msz-ay35vgk/msz-ay35vgk.yaml`](../examples/msz-ay35vgk/msz-ay35vgk.yaml). Copy it into your ESPHome config directory, provide `secrets.yaml` keys `wifi_ssid`, `wifi_password`, `ota_pwd`, and `encryption_key`, and adjust the UART pins if your board uses different GPIOs.

## What is enabled by default

- Standard modes, fan speeds, vertical swing, and the `FULL` custom fan mode.
- `NONE`, `BOOST`, `SLEEP`, and `ECO` presets via `supports.preset`. `AWAY` is deliberately omitted from this example. `SLEEP` drives the Mitsubishi NIGHT MODE bit; `BOOST` restores the saved mode, fan, and setpoint after `boost_duration` (15 minutes by default). If BOOST is entered while the unit is `OFF`, the unit returns to `OFF` when the timer expires or BOOST is exited; a manual temperature change during BOOST restores the pre-BOOST fan (keeping the new setpoint), a manual fan change restores the pre-BOOST setpoint (keeping the new fan), and selecting `OFF` cancels BOOST and stays `OFF`. The included `boost_duration_select` changes the duration from Home Assistant; changing it while BOOST is active restarts the countdown.
- `night_mode_switch`, disabled by default in Home Assistant. Enable it after you confirm the `0x42` packet changes when you toggle it.
- Diagnostic entities, disabled by default: defrost, error code, runtime hours, input power, kWh, stage, sub-mode, auto sub-mode, outside air temperature, and compressor frequency. The example also enables the communication health entities (`communication_connected`, `last_status_age`, `invalid_frame_count`, `response_timeout_count`, `queue_rejection_count`) so raw-log verification can be correlated with missed responses. `connection_state_sensor` reports the full connection FSM state (`BOOT`, `WAIT_WIFI`, `WAIT_GRACE`, `CONNECTING`, `CONNECTED`, `DISCONNECTED`) alongside the handshake binary sensor; `disabled_requests_sensor`, `request_diagnostics_sensor`, and `unacked_write_count` are included but disabled by default. `request_diagnostics_sensor` shows each INFO code's last response/timeout age and timeout count. `unacked_write_count` increments when a SET is not ACKed within `write_ack_timeout` (3s by default) or is superseded by a newer SET. The `boost_remaining_sensor` / `boost_remaining_time_sensor` pair shows the active BOOST countdown. `supports.restore_presets` is left off, and the rolling raw capture entities and `temperature_table_select` are not enabled by default.

`dual_setpoint` is deliberately `false`. The AY units generally use one hardware setpoint; the dual setpoint option creates a synthetic HEAT_COOL band and is not needed for normal AY operation. If you enable it for an experiment, `HEAT_COOL` must also be present in `supports.mode`; validation rejects it otherwise.

There are no built-in model manifests or strict-capability switches. The example enables only the features verified for this setup through `supports.*` and explicit optional entities. If you copy it for another unit, add or remove entries after checking the raw frames on that unit.

`uart_port: 2` is explicit because GPIO16/GPIO17 are UART2 on the ESP32 dev board used by the example. Leaving it out infers the port from UART declaration order and can reinitialize the wrong controller.

## What is deliberately omitted

Do not enable these on `MSZ-AY35VGK` without model-specific evidence:

- `air_purifier_switch` — purifier support has only been observed on VGKP models.
- `isee_sensor` and `airflow_control_select` — 3D i-See is not evidenced on this model. The airflow select also requires `isee_sensor`, so it is rejected without one.
- `lossnay: true`, `msz_a24na_setpoint_table: true`, `target_humidity_sensor`, `supports.vane_type: split_vertical` (now rejected by config validation), and `supports.horizontal_vane_mode` with non-standard options.
- `temperature_table_select` — the A24NA/Fahrenheit conversion tables are not relevant to this AY setup, so the select is not exposed.
- `raw_capture_sensor`, `raw_capture_clear_button`, and non-default `capture_max_entries` — enable only while investigating raw `0x62` payloads; see below.
- `supports.restore_presets` — opt-in preset persistence is left off until the restore behaviour has been verified on this unit.
- `hardware_settings` writes. Read-only investigation is fine; writing unknown function codes can switch some units off.

## Raw-log verification

Enable full frame logging temporarily:

```yaml
logger:
  hardware_uart: UART1
  level: DEBUG
  logs:
    CN105: DEBUG
    READ: DEBUG
    WRITE: DEBUG
    WRITE_SETTINGS: DEBUG
    Decoder: DEBUG
```

Flash, then watch the ESPHome logs. Frames look like:

```text
[D][READ]: |FC 62 01 30 10 |->[02 00 00 01 0B 19 00 00 00 00 80 AD 00 00 00 00 ](xx) <RESPONSE:Settings>
```

Use these checks one feature at a time:

| Feature | What to look for | Pass criteria |
| ------- | ---------------- | ------------- |
| `night_mode_switch` | `0x42` responses and `WRITE_SETTINGS` run-state packets | Bytes change in the 0x42 payload when the switch is toggled; the indoor unit responds/acknowledges. |
| `defrost_sensor` | `0x09` responses | Sub-mode byte changes during defrost/preheat. A persistent `0x01` is the filter reminder and should **not** be reported as defrost. |
| `error_code_sensor` | `0x04` responses | Payload bytes 4 and 5 are meaningful; a bare `0x80` bit is only an availability flag. |
| `runtime_hours_sensor` | `0x03` responses | Payload bytes 11–13 are non-zero or change over time. |
| `compressor_frequency_sensor` | `0x06` responses | Payload byte 3 changes while the compressor runs. |
| `input_power_sensor` / `kwh_sensor` | `0x06` and `0x09` responses | Values change with operating state; if they stay empty, disable the entity. |
| `stage_sensor`, `sub_mode_sensor`, `auto_sub_mode_sensor` | `0x09` responses | Values change between operating stages or auto sub-modes. |
| `outside_air_temperature_sensor` | `0x03` responses | Payload byte 5 is a plausible encoded temperature. VGKP evidence does not guarantee this on VGK. |
| Vertical vane | `0x02` settings responses | Vane byte changes after a vane command and matches the physical vane. |

For a focused view of the raw `0x62` payloads, temporarily uncomment the rolling capture block in the tuned example (it is commented out by default):

```yaml
    capture_max_entries: 16
    raw_capture_sensor:
      name: "Raw 0x62 capture"
      entity_category: diagnostic
      disabled_by_default: true
    raw_capture_clear_button:
      name: "Clear raw capture"
      disabled_by_default: true
```

`capture_max_entries` keeps up to 16 (allowed range `1`–`64`) recent payloads, each prefixed with its millisecond timestamp, and the button clears the history between tests. Remove the block after verification so the capture entities are not exposed in normal use.

If an entity never produces a state after several complete cycles, leave it disabled rather than exposing an empty or misleading entity. Return logging to `INFO` after verification; `DEBUG` frame logging adds load to the ESP.

## Preset checks

1. Set a normal setpoint and fan speed.
2. Select `BOOST`. Confirm a `WRITE_SETTINGS` frame with `FULL`/high fan and the boosted setpoint, then an ACK.
3. Wait `boost_duration` (15 minutes by default) or select `SLEEP`/`ECO`/`NONE`. Confirm a second `WRITE_SETTINGS` frame restores the pre-BOOST mode (including `OFF`), fan, and setpoint.
4. Select `SLEEP`. Confirm the run-state packet sets the night-mode bit and the `night_mode_switch` entity follows it.
5. Select `ECO` or `NONE`. Confirm the night-mode bit is cleared and the switch entity follows it.

To verify BOOST from `OFF`, turn the unit off, select `BOOST`, and confirm the unit returns to `OFF` when the timer expires or BOOST is exited. A manual temperature change during BOOST should restore the pre-BOOST fan while keeping the new setpoint; a manual fan change should restore the pre-BOOST setpoint while keeping the new fan. Selecting `OFF` should cancel BOOST and stay `OFF`.

If you later enable `supports.restore_presets`, repeat the BOOST check across a reboot/OTA: the preset state should return, but the countdown restarts with the full `boost_duration` rather than the remaining time. The tuned example leaves this opt-in off.

## Building

From the repository root:

```sh
esphome compile examples/msz-ay35vgk/msz-ay35vgk.yaml
```

The CI build matrix includes this config on ESPHome `2025.11.0` and `stable`.
