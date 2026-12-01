"""Schema validation tests for components/cn105/climate.py.

These tests run inside the ESPHome 2025.11.0 container in CI: we load the real
``climate.CONFIG_SCHEMA`` with importlib and feed it a minimal YAML-equivalent
config dict via ``esphome.config_validation``. This exercises the same schema
that ``esphome config`` uses, without needing a full YAML platform setup or a
serial port. If a future ESPHome release makes importing the module standalone
impractical, replace ``validate`` with calls to the module's standalone
validator functions (``validate_config_dependencies``, ``validate_lossnay_config``)
and keep the same assertions.
"""

from __future__ import annotations

import copy
import importlib.util
import re
import sys
from pathlib import Path
from typing import Any

import esphome.config_validation as cv
import pytest
from esphome.core import CORE

REPO_ROOT = Path(__file__).resolve().parents[2]
CLIMATE_PY = REPO_ROOT / "components" / "cn105" / "climate.py"


def _load_climate_module():
    """Load the component module under a private name to avoid shadowing esphome.components.climate."""
    module_name = "_cn105_climate_schema_under_test"
    spec = importlib.util.spec_from_file_location(module_name, CLIMATE_PY)
    assert spec is not None and spec.loader is not None, f"Cannot load {CLIMATE_PY}"
    module = importlib.util.module_from_spec(spec)
    sys.modules[module_name] = module
    spec.loader.exec_module(module)
    return module


climate = _load_climate_module()

BASE_CONFIG: dict[str, Any] = {
    "id": "test_cn105_climate",
    "uart_id": "test_uart",
    "update_interval": "2s",
}


@pytest.fixture(autouse=True)
def isolated_esphome_core():
    """Avoid cross-test entity-ID collisions and use of a real ESPHome config."""
    old_testing_mode = CORE.testing_mode
    old_unique_ids = CORE.unique_ids
    old_config = CORE.config
    CORE.testing_mode = True
    CORE.unique_ids = {}
    CORE.config = None
    yield
    CORE.testing_mode = old_testing_mode
    CORE.unique_ids = old_unique_ids
    CORE.config = old_config


def validate(**overrides: Any) -> dict[str, Any]:
    """Validate a minimal climate config, merged with per-test overrides."""
    config = copy.deepcopy(BASE_CONFIG)
    config.update(copy.deepcopy(overrides))
    return climate.CONFIG_SCHEMA(config)


HELPFUL_MESSAGE = re.compile(
    r"removed|deprecated|unsupported|not supported|no longer|instead|please use|use ",
    re.IGNORECASE,
)


def assert_invalid(config: dict[str, Any], *needles: str) -> str:
    # Keep the minimal base (id/uart_id/update_interval) so the component's
    # dependency validators run instead of failing on a missing entity id first.
    merged = copy.deepcopy(BASE_CONFIG)
    merged.update(copy.deepcopy(config))
    with pytest.raises(cv.Invalid) as excinfo:
        climate.CONFIG_SCHEMA(merged)
    message = str(excinfo.value)
    for needle in needles:
        assert needle.lower() in message.lower(), f"{needle!r} missing from: {message}"
    return message


# ── Legacy keys must fail with actionable errors ───────────────────────────

@pytest.mark.parametrize("legacy_key", ["model", "capabilities", "strict_capabilities"])
def test_legacy_keys_are_rejected_with_helpful_message(legacy_key: str) -> None:
    config = copy.deepcopy(BASE_CONFIG)
    config[legacy_key] = "LEGACY_VALUE"
    message = assert_invalid(config, legacy_key)
    assert HELPFUL_MESSAGE.search(message), f"Not actionable: {message}"


# ── supports.custom_fan_mode / preset coupling ─────────────────────────────

def test_empty_custom_fan_modes_with_default_presets_is_invalid() -> None:
    # Default presets include BOOST, which needs FULL to actually be available.
    assert_invalid({"supports": {"custom_fan_mode": []}}, "BOOST", "FULL")


def test_empty_custom_fan_modes_without_boost_is_valid() -> None:
    validated = validate(supports={"custom_fan_mode": [], "preset": ["NONE", "SLEEP"]})
    assert "SLEEP" in validated["supports"]["preset"]


def test_boost_without_full_is_invalid() -> None:
    assert_invalid(
        {"supports": {"preset": ["BOOST"], "custom_fan_mode": []}}, "BOOST", "FULL"
    )


# ── Unsupported vane type ──────────────────────────────────────────────────

def test_split_vertical_vane_type_is_invalid() -> None:
    assert_invalid({"supports": {"vane_type": "split_vertical"}}, "split_vertical")


# ── Dual setpoint mode coupling ────────────────────────────────────────────

def test_dual_setpoint_without_heat_cool_is_invalid() -> None:
    assert_invalid(
        {"supports": {"mode": ["COOL", "HEAT"], "dual_setpoint": True}}, "HEAT_COOL"
    )


# ── Lossnay constraints ────────────────────────────────────────────────────

def test_lossnay_with_presets_is_invalid() -> None:
    assert_invalid(
        {"lossnay": True, "supports": {"preset": ["NONE", "SLEEP"]}},
        "lossnay",
        "preset",
    )


# ── Write ACK timeout ──────────────────────────────────────────────────────

def test_write_ack_timeout_accepts_positive_duration() -> None:
    validated = validate(write_ack_timeout="5s")
    assert validated["write_ack_timeout"].total_milliseconds == 5000


def test_write_ack_timeout_rejects_zero() -> None:
    assert_invalid({"write_ack_timeout": "0s"}, "greater than zero")


# ── Raw capture sizing ─────────────────────────────────────────────────────

@pytest.mark.parametrize("entries", [1, 16, 64])
def test_capture_max_entries_accepts_valid_range(entries: int) -> None:
    assert validate(capture_max_entries=entries)["capture_max_entries"] == entries


@pytest.mark.parametrize("entries", [0, 65])
def test_capture_max_entries_rejects_out_of_range(entries: int) -> None:
    with pytest.raises(cv.Invalid):
        validate(capture_max_entries=entries)


# ── New optional entities / opt-in flags ───────────────────────────────────

def test_temperature_table_select_is_accepted() -> None:
    validated = validate(temperature_table_select={"name": "Temperature table"})
    assert "temperature_table_select" in validated


def test_request_diagnostics_sensor_is_accepted() -> None:
    validated = validate(request_diagnostics_sensor={"name": "Request diagnostics"})
    assert "request_diagnostics_sensor" in validated


def test_restore_presets_is_accepted_under_supports() -> None:
    validated = validate(supports={"restore_presets": True})
    assert validated["supports"]["restore_presets"] is True


def test_restore_presets_requires_a_non_none_preset() -> None:
    assert_invalid(
        {"supports": {"restore_presets": True, "preset": ["NONE"]}},
        "restore_presets",
    )


# ── Lossnay rejects the new options ────────────────────────────────────────

@pytest.mark.parametrize(
    "overrides",
    [
        {"temperature_table_select": {"name": "Temperature table"}},
        {"raw_capture_sensor": {"name": "Raw 0x62 capture"}},
        {"raw_capture_clear_button": {"name": "Clear raw capture"}},
        {"capture_max_entries": 32},
        {"write_ack_timeout": "5s"},
    ],
)
def test_lossnay_rejects_new_options(overrides: dict[str, Any]) -> None:
    config = {"lossnay": True, **overrides}
    assert_invalid(config, "lossnay")


def test_lossnay_rejects_restore_presets() -> None:
    assert_invalid(
        {"lossnay": True, "supports": {"restore_presets": True}},
        "lossnay",
        "preset",
    )
