#include "cn105.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <esphome/core/helpers.h>

using namespace esphome;

namespace {

uint32_t parse_boost_duration_option(const std::string& value) {
    unsigned long amount = 0;
    char unit[16] = {0};
    if (std::sscanf(value.c_str(), "%lu %15s", &amount, unit) != 2 || amount == 0) {
        return 0;
    }

    uint64_t duration_ms = 0;
    if (std::strcmp(unit, "min") == 0) {
        duration_ms = static_cast<uint64_t>(amount) * 60000ULL;
    } else if (std::strcmp(unit, "s") == 0) {
        duration_ms = static_cast<uint64_t>(amount) * 1000ULL;
    } else if (std::strcmp(unit, "ms") == 0) {
        duration_ms = static_cast<uint64_t>(amount);
    } else {
        return 0;
    }

    if (duration_ms == 0 || duration_ms > std::numeric_limits<uint32_t>::max()) {
        return 0;
    }
    return static_cast<uint32_t>(duration_ms);
}

}  // namespace


void CN105Climate::generateExtraComponents() {
    /*this->iSee_sensor = new binary_sensor::BinarySensor();
    this->iSee_sensor->set_name("iSee sensor");
    this->iSee_sensor->publish_initial_state(false);
    App.register_binary_sensor(this->iSee_sensor);*/

}

void CN105Climate::set_vertical_vane_select(
    VaneOrientationSelect* vertical_vane_select) {

    this->vertical_vane_select_ = vertical_vane_select;

    // builds option list from SwiCago vaneMap
    this->vertical_vane_select_->traits.set_options({
        VANE_MAP[0], VANE_MAP[1], VANE_MAP[2], VANE_MAP[3], VANE_MAP[4], VANE_MAP[5], VANE_MAP[6]
        });

    this->vertical_vane_select_->setCallbackFunction([this](const char* setting) {

        ESP_LOGD("EVT", "vane.control() -> Demande un chgt de réglage de la vane: %s", setting);

        this->setVaneSetting(setting);
        this->markWantedSettingsPending();
        });

}

void CN105Climate::set_horizontal_vane_select(
    VaneOrientationSelect* horizontal_vane_select, const std::vector<std::string>& options) {
    this->horizontal_vane_select_ = horizontal_vane_select;

    // Use provided options if not empty, and filter out any options that are not in WIDEVANE_MAP to ensure validity,
    // otherwise use all options from WIDEVANE_MAP
    if (!options.empty()) {
        this->horizontal_vane_options_strings_.clear();
        for (const auto& option : options) {
            std::string resolved = option;
            if (resolved == "SPLIT" || resolved == "LEFT_RIGHT" || resolved == "SPLIT_AIRFLOW") {
                resolved = "←→";
            }
            if (std::find(std::begin(WIDEVANE_MAP), std::end(WIDEVANE_MAP), resolved) != std::end(WIDEVANE_MAP)) {
                if (std::find(this->horizontal_vane_options_strings_.begin(), this->horizontal_vane_options_strings_.end(), resolved) == this->horizontal_vane_options_strings_.end()) {
                    this->horizontal_vane_options_strings_.push_back(resolved);
                }
            }
        }
    } else {
        this->horizontal_vane_options_strings_.assign(std::begin(WIDEVANE_MAP), std::end(WIDEVANE_MAP));
    }

    // SelectTraits::set_options takes FixedVector on ESPHome 2025.11+ and
    // std::vector<std::string> on older releases (#733).
    cn105_set_select_options(this->horizontal_vane_select_->traits,
                             this->horizontal_vane_options_strings_);

    this->horizontal_vane_select_->setCallbackFunction([this](const char* setting) {
        ESP_LOGD("EVT", "wideVane.control() -> Demande un chgt de réglage de la wideVane: %s", setting);

        this->setWideVaneSetting(setting);
        this->markWantedSettingsPending();
        });

}

void CN105Climate::set_airflow_control_select(
    VaneOrientationSelect* airflow_control_select) {
    this->airflow_control_select_ = airflow_control_select;

    this->airflow_control_select_->traits.set_options({
        AIRFLOW_CONTROL_MAP[0], AIRFLOW_CONTROL_MAP[1], AIRFLOW_CONTROL_MAP[2]
        });

    this->airflow_control_select_->setCallbackFunction([this](const char* setting) {
        if (this->profile_->can_control_airflow()) {
            ESP_LOGD("EVT", "airFlow -> Request for change of airflow control setting: %s", setting);

            this->setAirflowControlSetting(setting);
            this->markWantedRunStatesPending();
        } else {
            // Re-publish current state; guard against null (not yet received from heat pump)
            if (this->currentRunStates.airflow_control != nullptr) {
                this->airflow_control_select_->publish_state(this->currentRunStates.airflow_control);
            }
        }
        });
}

void CN105Climate::set_boost_duration_select(
    BoostDurationSelect* boost_duration_select,
    const std::vector<std::string>& options,
    const std::string& initial_option) {

    this->boost_duration_select_ = boost_duration_select;

    // Keep the backing strings alive: SelectTraits stores const char* pointers.
    this->boost_duration_options_ = options;
    cn105_set_select_options(this->boost_duration_select_->traits,
                             this->boost_duration_options_);

    this->boost_duration_select_->setCallbackFunction([this](const std::string& value) {
        const uint32_t duration_ms = parse_boost_duration_option(value);
        if (duration_ms == 0) {
            ESP_LOGW("preset", "Ignoring invalid BOOST duration option: %s", value.c_str());
            return;
        }
        this->set_boost_duration_runtime(duration_ms);
        });

    this->boost_duration_select_->publish_state(initial_option);
}

void CN105Climate::set_boost_duration_runtime(uint32_t duration_ms) {
    if (duration_ms == 0 || duration_ms == this->boost_duration_ms_) {
        return;
    }

    this->boost_duration_ms_ = duration_ms;
    if (duration_ms >= 60000) {
        ESP_LOGI("preset", "BOOST duration set to %u min",
                 static_cast<unsigned>(duration_ms / 60000));
    } else {
        ESP_LOGI("preset", "BOOST duration set to %u s",
                 static_cast<unsigned>(duration_ms / 1000));
    }

    // A duration change during an active BOOST must restart the countdown and
    // replace the already scheduled timeout, otherwise the old timeout wins.
    if (this->boost_active_) {
        ESP_LOGI("preset", "BOOST is active; restarting countdown with new duration");
        this->restart_boost_countdown_();
    }
}

void CN105Climate::set_compressor_frequency_sensor(
    sensor::Sensor* compressor_frequency_sensor) {
    this->compressor_frequency_sensor_ = compressor_frequency_sensor;
}

void CN105Climate::set_compressor_frequency_report_when_idle(bool value) {
    this->compressor_frequency_report_when_idle_ = value;
    // Prevent warning since property in YAML.
    this->compressor_frequency_report_when_idle_warning_shown_ = true;
}

void CN105Climate::set_target_humidity_sensor(
    sensor::Sensor* target_humidity_sensor) {
    this->target_humidity_sensor_ = target_humidity_sensor;
}

void CN105Climate::set_input_power_sensor(
    sensor::Sensor* input_power_sensor) {
    this->input_power_sensor_ = input_power_sensor;
}

void CN105Climate::set_kwh_sensor(
    sensor::Sensor* kwh_sensor) {
    this->kwh_sensor_ = kwh_sensor;
}

void CN105Climate::set_runtime_hours_sensor(
    sensor::Sensor* runtime_hours_sensor) {
    this->runtime_hours_sensor_ = runtime_hours_sensor;
}

void CN105Climate::set_outside_air_temperature_sensor(
    sensor::Sensor* outside_air_temperature_sensor) {
    this->outside_air_temperature_sensor_ = outside_air_temperature_sensor;
}

void CN105Climate::set_isee_sensor(esphome::binary_sensor::BinarySensor* iSee_sensor) {
    this->iSee_sensor_ = iSee_sensor;
}

void CN105Climate::set_stage_sensor(esphome::text_sensor::TextSensor* stage_sensor) {
    this->stage_sensor_ = stage_sensor;
}
void CN105Climate::set_use_stage_for_operating_status(bool value) {
    this->use_stage_for_operating_status_ = value;
    ESP_LOGI(TAG, "Using stage sensor as operating fallback: %s", value ? "true" : "false");
}

void CN105Climate::set_functions_sensor(esphome::text_sensor::TextSensor* Functions_sensor) {
    this->Functions_sensor_ = Functions_sensor;
}

void CN105Climate::set_functions_get_button(FunctionsButton* Button) {
    this->Functions_get_button_ = Button;
    this->Functions_get_button_->setCallbackFunction([this]() {
        ESP_LOGI(LOG_CYCLE_TAG, "Retrieving functions");

        if (this->Functions_sensor_ != nullptr) {
            this->Functions_sensor_->publish_state("Operation pending, please wait.");
        }

        // Request function settings from the heat pump.
        this->isGetFunctions_ = true;

        // The response is handled in heatpumpFunctions.cpp
        });
}

void CN105Climate::set_functions_set_button(FunctionsButton* Button) {
    this->Functions_set_button_ = Button;
    this->Functions_set_button_->setCallbackFunction([this]() {

        if (!this->functions.isValid()) {
            if (this->Functions_sensor_ != nullptr) {
                this->Functions_sensor_->publish_state("Please get the functions first.");
            }
            return;
        }

        ESP_LOGI(LOG_CYCLE_TAG, "Setting code %i to value %i", this->functions_code_, this->functions_value_);
        if (!this->functions.setValue(this->functions_code_, this->functions_value_)) {
            ESP_LOGW(LOG_FUNCTIONS_TAG, "Invalid or unknown function code %i / value %i", this->functions_code_, this->functions_value_);
            if (this->Functions_sensor_ != nullptr) {
                this->Functions_sensor_->publish_state("Invalid function code or value.");
            }
            return;
        }

        if (this->Functions_sensor_ != nullptr) {
            this->Functions_sensor_->publish_state("Operation pending, please wait.");
        }

        // Now send the codes.
        this->isSetFunctions_ = true;

        });
}

void CN105Climate::set_functions_set_code(FunctionsNumber* Number) {
    this->Functions_set_code_ = Number;
    this->Functions_set_code_->setCallbackFunction([this](float x) {
        // store the code
        this->functions_code_ = (int)x;
        });

}
void CN105Climate::set_functions_set_value(FunctionsNumber* Number) {
    this->Functions_set_value_ = Number;
    this->Functions_set_value_->setCallbackFunction([this](float x) {
        // store the value
        this->functions_value_ = (int)x;
        });
}

void CN105Climate::set_air_purifier_switch(HVACOptionSwitch* Switch) {
    this->air_purifier_switch_ = Switch;
    this->air_purifier_switch_->setCallbackFunction([this](bool state) {
        this->wantedRunStates.air_purifier = state;

        this->markWantedRunStatesPending();
        });
}

void CN105Climate::set_night_mode_switch(HVACOptionSwitch* Switch) {
    this->night_mode_switch_ = Switch;
    this->night_mode_switch_->setCallbackFunction([this](bool state) {
        this->wantedRunStates.night_mode = state;

        this->markWantedRunStatesPending();
        });
}

void CN105Climate::set_circulator_switch(HVACOptionSwitch* Switch) { // only in HEAT mode? Manual says so, but it is possible to set the bit. The remote will not do it.
    this->circulator_switch_ = Switch;
    this->circulator_switch_->setCallbackFunction([this](bool state) {
        this->wantedRunStates.circulator = state;

        this->markWantedRunStatesPending();
        });
}

void CN105Climate::set_sub_mode_sensor(esphome::text_sensor::TextSensor* Sub_mode_sensor) {
    this->Sub_mode_sensor_ = Sub_mode_sensor;
}

void CN105Climate::set_auto_sub_mode_sensor(esphome::text_sensor::TextSensor* Auto_sub_mode_sensor) {
    this->Auto_sub_mode_sensor_ = Auto_sub_mode_sensor;
}

void CN105Climate::set_error_code_sensor(esphome::text_sensor::TextSensor* error_code_sensor) {
    this->error_code_sensor_ = error_code_sensor;
}

void CN105Climate::set_remote_temp_source(esphome::sensor::Sensor* source) {
    this->remote_temp_source_ = source;
    // Subscribe to source sensor state changes and auto-feed remote temperature
    source->add_on_state_callback([this](float value) {
        this->set_remote_temperature(value);
    });
}

void CN105Climate::set_remote_temp_source_info_sensor(esphome::text_sensor::TextSensor* info_sensor) {
    this->remote_temp_source_info_sensor_ = info_sensor;
    // Publish the source sensor name on next loop
    if (this->remote_temp_source_ != nullptr) {
        info_sensor->publish_state(this->remote_temp_source_->get_name());
    }
}

void CN105Climate::set_hp_uptime_connection_sensor(cn105::HpUpTimeConnectionSensor* hp_up_connection_sensor) {
    this->hp_uptime_connection_sensor_ = hp_up_connection_sensor;
}

void CN105Climate::set_use_fahrenheit_support_mode(FahrenheitMode mode) {
    this->fahrenheitSupport_.setUseFahrenheitSupportMode(mode);
    const char* mode_name = (mode == FahrenheitMode::OFF) ? "disabled" :
                           (mode == FahrenheitMode::STANDARD) ? "standard" :
                           (mode == FahrenheitMode::ALT) ? "alt" : "msz_a24na";
    ESP_LOGI(TAG, "Fahrenheit compatibility mode: %s", mode_name);
}

void CN105Climate::set_msz_a24na_setpoint_table(bool value) {
    this->use_msz_a24na_setpoint_table_ = value;
    // Restore the normal range when switching back at runtime; the select can
    // change this after setup(), so the YAML default is no longer authoritative.
    this->traits_.set_visual_min_temperature(value ? 16.0f : ESPMHP_MIN_TEMPERATURE);
    this->traits_.set_visual_max_temperature(value ? 31.0f : ESPMHP_MAX_TEMPERATURE);
    ESP_LOGI(TAG, "MSZ-A24NA setpoint table: %s", value ? "enabled" : "disabled");
}

void CN105Climate::set_temperature_table_select(
    TemperatureTableSelect* select_entity,
    const std::vector<std::string>& options,
    const std::string& initial_option) {

    this->temperature_table_select_ = select_entity;
    if (select_entity == nullptr) return;

    // SelectTraits keeps const char* pointers into this backing storage.
    this->temperature_table_options_ = options;
    cn105_set_select_options(this->temperature_table_select_->traits,
                             this->temperature_table_options_);

    select_entity->setCallbackFunction([this](const std::string& value) {
        this->apply_temperature_table_(value);
    });

    std::string initial = initial_option;
    if (std::find(options.begin(), options.end(), initial) == options.end()) {
        ESP_LOGW(TAG, "Unknown initial temperature table '%s'; using disabled",
                 initial.c_str());
        initial = "disabled";
    }
    this->apply_temperature_table_(initial);
    select_entity->publish_state(initial);
}

void CN105Climate::apply_temperature_table_(const std::string& value) {
    FahrenheitMode mode = FahrenheitMode::OFF;
    bool use_msz_table = false;

    if (value == "standard") {
        mode = FahrenheitMode::STANDARD;
    } else if (value == "alt") {
        mode = FahrenheitMode::ALT;
    } else if (value == "msz_a24na") {
        mode = FahrenheitMode::MSZ_A24NA;
        use_msz_table = true;
    } else if (value != "disabled") {
        ESP_LOGW(TAG, "Ignoring unknown temperature table option: %s", value.c_str());
        return;
    }

    this->set_use_fahrenheit_support_mode(mode);
    this->set_msz_a24na_setpoint_table(use_msz_table);
    ESP_LOGI(TAG, "Temperature table selected: %s", value.c_str());
}

void CN105Climate::add_hardware_setting(HardwareSettingSelect* setting) {
    this->hardware_settings_.push_back(setting);
    setting->setCallbackFunction([this, setting](const std::string& value, int int_value) {
        ESP_LOGI(LOG_FUNCTIONS_TAG, "Hardware setting change: Code %d -> %d (%s)", setting->get_code(), int_value, value.c_str());

        if (!this->functions.isValid()) {
            ESP_LOGW(LOG_FUNCTIONS_TAG, "Functions not yet loaded from heat pump; ignoring hardware setting write for code %d", setting->get_code());
            return;
        }
        if (!this->functions.setValue(setting->get_code(), int_value)) {
            ESP_LOGW(LOG_FUNCTIONS_TAG, "Failed to update function code %d to %d", setting->get_code(), int_value);
            return;
        }

        // Trigger write to device
        this->isSetFunctions_ = true;
        });
}

void CN105Climate::set_defrost_sensor(binary_sensor::BinarySensor* sensor) {
    this->defrost_sensor_ = sensor;
}

void CN105Climate::set_power_saving_switch(HVACOptionSwitch* Switch) {
    this->power_saving_switch_ = Switch;
    this->power_saving_switch_->setCallbackFunction([this](bool state) {
        this->wantedRunStates.power_saving = state ? 1 : 0;

        this->markWantedRunStatesPending();
    });
}

void CN105Climate::set_coil_drying_switch(HVACOptionSwitch* Switch) {
    this->coil_drying_switch_ = Switch;
    this->coil_drying_switch_->setCallbackFunction([this](bool state) {
        this->coil_drying_enabled_ = state;
        this->coil_drying_enabled_pref_.save(&state);
        this->coil_drying_switch_->publish_state(state);
        if (!state && this->is_drying_cycle_) {
            this->cancel_coil_drying_cycle(false);
            this->mode = climate::CLIMATE_MODE_OFF;
            this->controlMode();
            this->markWantedSettingsPending();
            this->sendWantedSettings();
        }
    });
}

void CN105Climate::start_coil_drying_cycle() {
    if (this->boost_active_) {
        this->boost_active_ = false;
        this->cancel_timeout(SCHEDULER_BOOST_TIMEOUT);
        this->cancel_interval("boost_countdown");
        this->update_boost_remaining_(0);
        this->preset = climate::CLIMATE_PRESET_NONE;
        this->clear_preset_state_();
    }
    if (this->away_active_) {
        this->away_active_ = false;
        this->preset = climate::CLIMATE_PRESET_NONE;
        this->clear_preset_state_();
    }
    this->is_drying_cycle_ = true;
    bool drying_active = true;
    this->coil_drying_pref_.save(&drying_active);
    if (this->coil_drying_sensor_ != nullptr) {
        this->coil_drying_sensor_->publish_state(true);
    }
    this->mode = climate::CLIMATE_MODE_FAN_ONLY;
    this->setModeSetting("FAN");
    this->setPowerSetting("ON");
    this->setFanSpeed(this->coil_drying_fan_speed_.c_str());
    this->setVaneSetting(this->coil_drying_vane_.c_str());
    this->publish_state();

    this->markWantedSettingsPending();
    this->sendWantedSettings();

    this->set_timeout("coil_drying", this->coil_drying_duration_s_ * 1000, [this]() {
        ESP_LOGI("CoilDrying", "Coil drying anti-mold cycle complete. Powering OFF.");
        this->is_drying_cycle_ = false;
        bool drying_active = false;
        this->coil_drying_pref_.save(&drying_active);
        if (this->coil_drying_sensor_ != nullptr) {
            this->coil_drying_sensor_->publish_state(false);
        }
        this->mode = climate::CLIMATE_MODE_OFF;
        this->setPowerSetting("OFF");
        this->publish_state();

        this->markWantedSettingsPending();
        this->sendWantedSettings();
    });
}

void CN105Climate::cancel_coil_drying_cycle(bool update_state) {
    this->cancel_timeout("coil_drying");
    this->is_drying_cycle_ = false;
    bool drying_active = false;
    this->coil_drying_pref_.save(&drying_active);
    if (this->coil_drying_sensor_ != nullptr) {
        this->coil_drying_sensor_->publish_state(false);
    }
    if (update_state) {
        this->publish_state();
    }
}

