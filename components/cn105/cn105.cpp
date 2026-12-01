
#include "cn105.h"
#include <algorithm>
#include <cstdio>
#include <utility>
#ifdef USE_ESP32
#include <driver/uart.h>
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

using namespace esphome;

const char* esphome::driver_state_to_str(DriverState s) {
    switch (s) {
        case DriverState::BOOT:         return "BOOT";
        case DriverState::WAIT_WIFI:    return "WAIT_WIFI";
        case DriverState::WAIT_GRACE:   return "WAIT_GRACE";
        case DriverState::CONNECTING:   return "CONNECTING";
        case DriverState::CONNECTED:    return "CONNECTED";
        case DriverState::DISCONNECTED: return "DISCONNECTED";
        default:                        return "UNKNOWN";
    }
}

void CN105Climate::transition_to_(DriverState next) {
    if (state_ == next) return;
    ESP_LOGI("FSM", "State: %s -> %s", driver_state_to_str(state_), driver_state_to_str(next));
    state_ = next;
    this->publish_connection_state_();
}


CN105Climate::CN105Climate(uart::UARTComponent* uart, bool lossnay) :
    UARTDevice(uart),
    profile_(cn105::make_protocol_profile(*this, lossnay)),
    scheduler_(
        // send callback: send a packet via buildAndSendInfoPacket
        [this](uint8_t code) { this->buildAndSendInfoPacket(code); },
        // timeout_callback: uses set_timeout from component
        [this](const std::string& name, uint32_t timeout_ms, std::function<void()> callback) {
            this->set_timeout(name.c_str(), timeout_ms, std::move(callback));
        },
        // terminate_callback: completes the cycle
        [this]() { this->terminateCycle(); },
        // context_callback: Returns 'this' for the 'canSend' and 'onResponse' callbacks.
        [this]() -> CN105Climate* { return this; }
    ) {

    // Current temperature + action via version-shimmed ClimateTraits API (#733).
    cn105_traits_add_current_temp_and_action(this->traits_);
    // supports_two_point_target_temperature will be defined in setup() depending on the supported modes
    this->traits_.set_visual_min_temperature(ESPMHP_MIN_TEMPERATURE);
    this->traits_.set_visual_max_temperature(ESPMHP_MAX_TEMPERATURE);
    this->traits_.set_visual_temperature_step(ESPMHP_TEMPERATURE_STEP);

    if (!lossnay) {
        cn105_set_supported_custom_fan_modes(*this, this->config_traits(), std::vector<const char*>{"FULL"});
        this->traits_.add_supported_preset(climate::CLIMATE_PRESET_NONE);
        this->traits_.add_supported_preset(climate::CLIMATE_PRESET_BOOST);
        this->traits_.add_supported_preset(climate::CLIMATE_PRESET_SLEEP);
        this->traits_.add_supported_preset(climate::CLIMATE_PRESET_ECO);
        this->traits_.add_supported_preset(climate::CLIMATE_PRESET_AWAY);
    }


    // state_ is initialized to BOOT in the header
    this->functions = heatpumpFunctions();
    this->lastSend = 0;
    this->lastConnectRqTimeMs = 0;
    // currentStatus fields are now default-initialized via heatpumpStatus struct defaults
    this->tx_pin_ = -1;
    this->rx_pin_ = -1;

    this->horizontal_vane_select_ = nullptr;
    this->vertical_vane_select_ = nullptr;
    this->airflow_control_select_ = nullptr;
    this->compressor_frequency_sensor_ = nullptr;
    this->target_humidity_sensor_ = nullptr;
    this->input_power_sensor_ = nullptr;
    this->kwh_sensor_ = nullptr;
    this->runtime_hours_sensor_ = nullptr;

    this->air_purifier_switch_ = nullptr;
    this->night_mode_switch_ = nullptr;
    this->circulator_switch_ = nullptr;
    this->power_saving_switch_ = nullptr;
    this->coil_drying_switch_ = nullptr;
    this->coil_drying_sensor_ = nullptr;

    this->remote_temp_timeout_ = 4294967295;    // uint32_t max
    this->loopCycle.init();
    this->wantedSettings.resetSettings();
    this->wantedRunStates.resetSettings();
#ifndef USE_ESP32
    this->wantedSettingsLockDepth = 0;
#endif

    // Register info requests moved to setup() to ensure hardware_settings_ are populated
}

void CN105Climate::registerInfoRequests() {
    scheduler_.clear_requests();

    // 0x02 Settings
    InfoRequest r_settings("settings", "Settings", 0x02, 3, 0);
    r_settings.onResponse = [this](CN105Climate& self) { (void)self; this->getSettingsFromResponsePacket(); };
    scheduler_.register_request(r_settings);

    // 0x03 Room temperature
    InfoRequest r_room("room_temp", "Room temperature", 0x03, 3, 0);
    r_room.onResponse = [this](CN105Climate& self) { (void)self; this->getRoomTemperatureFromResponsePacket(); };
    scheduler_.register_request(r_room);

    // 0x06 Status. Late/unsolicited frames still decode their payload, but must
    // not refresh the status watchdog or complete an unrelated cycle step.
    InfoRequest r_status("status", "Status", 0x06, 3, 0);
    r_status.onResponse = [this](CN105Climate& self) { (void)self; this->getOperatingAndCompressorFreqFromResponsePacket(true); };
    r_status.onLateResponse = [this](CN105Climate& self) { (void)self; this->getOperatingAndCompressorFreqFromResponsePacket(false); };
    scheduler_.register_request(r_status);

    // 0x09 Standby/Power
    InfoRequest r_power("standby", "Power/Standby", 0x09, 3, 500);
    r_power.onResponse = [this](CN105Climate& self) { (void)self; this->getPowerFromResponsePacket(); };
    scheduler_.register_request(r_power);

    // 0x42 HVAC options
    InfoRequest r_hvac_opts("hvac_options", "HVAC options", 0x42, 3, 500);
    r_hvac_opts.canSend = [this](const CN105Climate& self) {
        (void)self;
        return this->profile_->supports(cn105::ProfileFeature::AUXILIARY_CONTROLS) && (this->air_purifier_switch_ != nullptr || this->night_mode_switch_ != nullptr || this->circulator_switch_ != nullptr);
        };
    r_hvac_opts.onResponse = [this](CN105Climate& self) { (void)self; this->getHVACOptionsFromResponsePacket(); };
    scheduler_.register_request(r_hvac_opts);

    // 0x04 Error info (only poll when error_code_sensor is configured)
    InfoRequest r_error_info("error_info", "Error Info", 0x04, 3, 500);
    r_error_info.canSend = [this](const CN105Climate& self) {
        (void)self;
        return this->error_code_sensor_ != nullptr;
    };
    r_error_info.onResponse = [this](CN105Climate& self) { (void)self; this->getErrorInfoFromResponsePacket(); };
    scheduler_.register_request(r_error_info);

    // 0x05 Timers (only poll when a timer sensor is configured)
    InfoRequest r_timers("timers", "Timers", 0x05, 3, 500);
    r_timers.canSend = [this](const CN105Climate& self) {
        (void)self;
        return this->profile_->supports(cn105::ProfileFeature::AUXILIARY_CONTROLS) &&
               (this->timer_mode_sensor_ != nullptr || this->on_timer_sensor_ != nullptr || this->off_timer_sensor_ != nullptr);
    };
    r_timers.onResponse = [this](CN105Climate& self) { (void)self; this->getTimersFromResponsePacket(); };
    scheduler_.register_request(r_timers);

    // 0x10 Maintenance / Filter status (heat pump only; Lossnay reads filter status from 0x06)
    InfoRequest r_maintenance("maintenance", "Maintenance/Filter", 0x10, 3, 500);
    r_maintenance.canSend = [this](const CN105Climate& self) {
        (void)self;
        return this->profile_->supports(cn105::ProfileFeature::AUXILIARY_CONTROLS) &&
               this->filter_dirty_sensor_ != nullptr;
    };
    r_maintenance.onResponse = [this](CN105Climate& self) { (void)self; this->getMaintenanceFromResponsePacket(); };
    scheduler_.register_request(r_maintenance);

    // Call to the new dedicated method.
    this->registerHardwareSettingsRequests();
}

void CN105Climate::registerHardwareSettingsRequests() {
    uint32_t interval = 0;
    bool is_enabled = false;


    if (this->profile_->supports(cn105::ProfileFeature::AUXILIARY_CONTROLS) && !this->hardware_settings_.empty()) {
        ESP_LOGI(LOG_FUNCTIONS_TAG, "Registering function settings requests (0x20/0x22) with interval %" PRIu32 " ms", this->hardware_settings_interval_ms_);
        interval = this->hardware_settings_interval_ms_;
        is_enabled = true;
    }
    else {
        ESP_LOGI(LOG_FUNCTIONS_TAG, "Registering function settings requests (0x20/0x22), disabled");
    }

    // Payload acceptance belongs to the profile; request lifetime belongs to the driver.
    auto check_and_disable = [](CN105Climate& self, uint8_t code) -> bool {
        if (!self.profile_->decode_functions(code, self.data, self.parser_.data_length())) {
            ESP_LOGW(LOG_FUNCTIONS_TAG, "Profile declined functions response 0x%02X. Disabling.", code);
            self.scheduler_.disable_request(code);
            for (auto* setting : self.hardware_settings_) setting->set_enabled(false);
            return false;
        }
        // A manual request without configured selectors runs only once.
        if (self.hardware_settings_.empty()) self.scheduler_.disable_request(code);
        return true;
    };

    // --- Part 1 (0x20) ---
    InfoRequest r_funcs1("functions1", "Functions Part 1", 0x20, 3, 0, interval, LOG_FUNCTIONS_TAG);
    r_funcs1.onResponse = [this, check_and_disable](CN105Climate& self) {
        // Log the raw packet and decoded pairs even if the unit returns all zeros
        self.hpPacketDebug(self.parser_.raw(), self.parser_.frame_size(), "RX 0x20");
        if (check_and_disable(self, 0x20)) {
            ESP_LOGD(LOG_FUNCTIONS_TAG, "Got functions packet 1 (via InfoRequest)");
        }
    };
    scheduler_.register_request(r_funcs1);
    if (!is_enabled) {
        scheduler_.disable_request(0x20);
    }

    // --- Part 2 (0x22) ---
    InfoRequest r_funcs2("functions2", "Functions Part 2", 0x22, 3, 0, interval, LOG_FUNCTIONS_TAG);
    r_funcs2.onResponse = [this, check_and_disable](CN105Climate& self) {
        // Log the raw packet and decoded pairs even if the unit returns all zeros
        self.hpPacketDebug(self.parser_.raw(), self.parser_.frame_size(), "RX 0x22");
        if (check_and_disable(self, 0x22)) {
            ESP_LOGD(LOG_FUNCTIONS_TAG, "Got functions packet 2 (via InfoRequest)");
            self.functionsArrived();
        }
    };
    scheduler_.register_request(r_funcs2);
    if (!is_enabled) {
        scheduler_.disable_request(0x22);
    }

}

// The sendInfoRequest, markResponseSeenFor, sendNextAfter, and processInfoResponse methods
// have been placed in RequestScheduler to comply with the Single Responsibility Principle (SRP).



void CN105Climate::set_baud_rate(int baud) {
    ESP_LOGW(TAG, "set_baud_rate(%d) is deprecated; configure baud_rate on the uart component instead", baud);
}

void CN105Climate::set_tx_rx_pins(int tx_pin, int rx_pin) {
    this->tx_pin_ = tx_pin;
    this->rx_pin_ = rx_pin;
    ESP_LOGI(TAG, "setting tx_pin: %d rx_pin: %d", tx_pin, rx_pin);

}

void CN105Climate::pingExternalTemperature() {
    this->cancel_timeout(SCHEDULER_REMOTE_TEMP_TIMEOUT);
    this->set_timeout(SCHEDULER_REMOTE_TEMP_TIMEOUT, this->remote_temp_timeout_, [this]() {
        ESP_LOGW(LOG_REMOTE_TEMP, "Remote temperature timeout occured, fall back to internal temperature!");
        this->cancel_timeout(SCHEDULER_REMOTE_TEMP_TIMEOUT);
        this->stopRemoteTempKeepAlive();
        // Do not call set_remote_temperature(0) here: it would ping the watchdog
        // again and re-arm this timeout forever.
        this->remoteTemperature_ = 0;
        this->shouldSendExternalTemperature_ = true;
        });
}

void CN105Climate::set_remote_temp_timeout(uint32_t timeout) {
    this->remote_temp_timeout_ = timeout;
    if (timeout == 4294967295) {
        this->cancel_timeout(SCHEDULER_REMOTE_TEMP_TIMEOUT);
        ESP_LOGI(LOG_REMOTE_TEMP, "set_remote_temp_timeout is set to never.");
    } else {
        //ESP_LOGI(LOG_ACTION_EVT_TAG, "set_remote_temp_timeout is set to %lu", timeout);
        log_info_uint32(LOG_REMOTE_TEMP, "set_remote_temp_timeout is set to ", timeout);

        this->pingExternalTemperature();
    }
}

void CN105Climate::set_remote_temp_keepalive_interval(uint32_t interval_ms) {
    this->remote_temp_keepalive_interval_ms_ = interval_ms;
    if (interval_ms == 0) {
        this->stopRemoteTempKeepAlive();
        ESP_LOGI(LOG_REMOTE_TEMP, "Remote temperature keep-alive disabled.");
    } else {
        log_info_uint32(LOG_REMOTE_TEMP, "Remote temperature keep-alive interval set to ", interval_ms);
        if (this->remote_temp_keepalive_active_) {
            // Restart with the new interval instead of leaving the old schedule in place.
            this->remote_temp_keepalive_active_ = false;
            this->cancel_interval(SCHEDULER_REMOTE_TEMP_KEEPALIVE);
            this->startRemoteTempKeepAlive();
        }
    }
}

void CN105Climate::set_remote_temperature_control_sensor(esphome::binary_sensor::BinarySensor* sensor) {
    this->remote_temp_sensor_ = sensor;
    ESP_LOGI(LOG_REMOTE_TEMP, "Remote temperature control sensor configured.");
}

void CN105Climate::set_remote_temperature_margin(float margin) {
    this->remote_temp_margin_ = margin;
    ESP_LOGI(LOG_REMOTE_TEMP, "Remote temperature margin set to %.1f", margin);
}

void CN105Climate::startRemoteTempKeepAlive() {
    // Don't start if keep-alive is disabled or already active
    if (this->remote_temp_keepalive_interval_ms_ == 0) {
        ESP_LOGD(LOG_REMOTE_TEMP, "Keep-alive disabled, not starting.");
        return;
    }
    if (this->remote_temp_keepalive_active_) {
        ESP_LOGV(LOG_REMOTE_TEMP, "Keep-alive already active.");
        return;
    }

    this->remote_temp_keepalive_active_ = true;
    log_info_uint32(LOG_REMOTE_TEMP, "Starting remote temperature keep-alive with interval ", this->remote_temp_keepalive_interval_ms_);

    this->set_interval(SCHEDULER_REMOTE_TEMP_KEEPALIVE, this->remote_temp_keepalive_interval_ms_, [this]() {
        if (this->remoteTemperature_ > 0 && this->isHeatpumpConnected()) {
            ESP_LOGD(LOG_REMOTE_TEMP, "Keep-alive: re-sending remote temperature %.1f", this->remoteTemperature_);
            // Send the temperature packet without resetting the watchdog timeout
            // (watchdog is only reset when HA sends a new value via set_remote_temperature)
            this->shouldSendExternalTemperature_ = true;
        } else {
            if (!this->isHeatpumpConnected()) {
                ESP_LOGW(LOG_REMOTE_TEMP, "Keep-alive skipped: Heatpump not connected!");
            } else {
                ESP_LOGD(LOG_REMOTE_TEMP, "Keep-alive skipped: remoteTemp %.1f <= 0", this->remoteTemperature_);
            }
        }
        });
}

void CN105Climate::stopRemoteTempKeepAlive() {
    if (!this->remote_temp_keepalive_active_) {
        return;
    }
    this->remote_temp_keepalive_active_ = false;
    this->cancel_interval(SCHEDULER_REMOTE_TEMP_KEEPALIVE);
    ESP_LOGI(LOG_REMOTE_TEMP, "Stopped remote temperature keep-alive.");
}

void CN105Climate::set_debounce_delay(uint32_t delay) {
    this->debounce_delay_ = delay;
    //ESP_LOGI(LOG_ACTION_EVT_TAG, "set_debounce_delay is set to %lu", delay);
    log_info_uint32(LOG_ACTION_EVT_TAG, "set_debounce_delay is set to ", delay);
}

float CN105Climate::get_compressor_frequency() {
    return currentStatus.compressorFrequency;
}
float CN105Climate::get_input_power() {
    return currentStatus.inputPower;
}
float CN105Climate::get_kwh() {
    return currentStatus.kWh;
}
float CN105Climate::get_runtime_hours() {
    return currentStatus.runtimeHours;
}
bool CN105Climate::is_operating() {
    return currentStatus.operating;
}
bool CN105Climate::is_air_purifier() {
    return currentRunStates.air_purifier > 0;
}
bool CN105Climate::is_night_mode() {
    return currentRunStates.night_mode > 0;
}
bool CN105Climate::is_circulator() {
    return currentRunStates.circulator > 0;
}
bool CN105Climate::is_power_saving() {
    return currentRunStates.power_saving > 0;
}

// SERIAL_8E1
void CN105Climate::setupUART() {

    log_info_uint32(TAG, "setupUART() with baudrate ", this->parent_->get_baud_rate());
    ESP_LOGI(LOG_CONN_TAG, "setupUART(): baud=%" PRIu32 " tx=%d rx=%d (UART port=%d)", this->parent_->get_baud_rate(), this->tx_pin_, this->rx_pin_, this->uart_port_);
    this->setHeatpumpConnected(false);
    // isUARTConnected_ replaced by state_ (set to CONNECTING after successful config below)

    if (this->parent_->get_baud_rate() != 2400) {
        ESP_LOGW(LOG_CONN_TAG,
                 "CN105 expects 2400 baud, but UART is configured for %" PRIu32 " baud",
                 this->parent_->get_baud_rate());
    }
    if (this->parent_->get_data_bits() == 8 &&
        this->parent_->get_parity() == uart::UART_CONFIG_PARITY_EVEN &&
        this->parent_->get_stop_bits() == 1) {
        ESP_LOGI(LOG_CONN_TAG, "UART configured as SERIAL_8E1");
        if (this->level_shifter_enable_pin_ != nullptr) {
            this->level_shifter_enable_pin_->digital_write(true);
            ESP_LOGI(LOG_CONN_TAG, "Level shifter enabled via OE pin");
        }
        this->transition_to_(DriverState::CONNECTING);
        this->parser_.reset();
    } else {
        ESP_LOGW(LOG_CONN_TAG, "UART is not configured as SERIAL_8E1");
    }

}

void CN105Climate::publish_connection_state_() {
    publish_text_if_changed(this->connection_state_sensor_, driver_state_to_str(this->state_));
}

void CN105Climate::setHeatpumpConnected(bool state) {
    if (state) {
        this->transition_to_(DriverState::CONNECTED);
    } else if (state_ == DriverState::CONNECTED) {
        this->transition_to_(DriverState::DISCONNECTED);
    }
    publish_binary_if_changed(this->connection_sensor_, state);
    this->publish_connection_state_();
    if (this->hp_uptime_connection_sensor_ != nullptr) {
        if (state) {
            this->hp_uptime_connection_sensor_->start();
            ESP_LOGD(TAG, "starting hp_uptime_connection_sensor_ uptime chrono");
        } else {
            this->hp_uptime_connection_sensor_->stop();
            ESP_LOGD(TAG, "stopping hp_uptime_connection_sensor_ uptime chrono");
        }
    }
}
void CN105Climate::disconnectUART() {
    ESP_LOGD(TAG, "disconnectUART()");
    if (this->level_shifter_enable_pin_ != nullptr) {
        this->level_shifter_enable_pin_->digital_write(false);
    }
    this->setHeatpumpConnected(false);
    // Legacy booleans removed — state managed by FSM (setHeatpumpConnected / transition_to_)
    this->publish_state();

}

void CN105Climate::reconnectUART() {
    ESP_LOGD(TAG, "reconnectUART()");
    this->lastReconnectTimeMs = CUSTOM_MILLIS;
    this->disconnectUART();
    this->force_low_level_uart_reinit();
    this->setupUART();
    this->sendFirstConnectionPacket();
}


void CN105Climate::reconnectIfConnectionLost() {

    long reconnectTimeMs = CUSTOM_MILLIS - this->lastReconnectTimeMs;
    const uint32_t retry_ms = this->reconnect_interval_ms_ > 0 ? this->reconnect_interval_ms_ : this->update_interval_;

    if (reconnectTimeMs < static_cast<long>(retry_ms)) {
        return;
    }

    if (!this->isHeatpumpConnectionActive()) {
        long connectTimeMs = CUSTOM_MILLIS - this->lastConnectRqTimeMs;
        if (connectTimeMs > static_cast<long>(retry_ms)) {
            long lrTimeMs = CUSTOM_MILLIS - this->lastResponseMs;
            ESP_LOGW(TAG, "Heatpump has not replied for %ld s", lrTimeMs / 1000);
            ESP_LOGI(TAG, "We think Heatpump is not connected anymore..");
            this->reconnectUART();
        }
    }
}


bool CN105Climate::isHeatpumpConnectionActive() {
    long lrTimeMs = CUSTOM_MILLIS - this->lastResponseMs;
    const uint32_t timeout_ms = this->connection_timeout_ms_ > 0 ? this->connection_timeout_ms_ : (MAX_DELAY_RESPONSE_FACTOR * this->update_interval_);
    return (lrTimeMs < static_cast<long>(timeout_ms));
}

void CN105Climate::force_low_level_uart_reinit() {
#ifdef USE_ESP32
    // Low layer reset: reconfigure user control by UARTComponent.
    // Prefer the explicit YAML/index mapping; never cast the generic UARTDevice
    // parent to a concrete IDF implementation (that is undefined behavior if a
    // different UART backend is linked).
    int port_number = this->uart_port_;
    if (port_number < 0) {
        ESP_LOGW(TAG, "UART port index is unknown; low-level reinit will use UART0");
        port_number = 0;
    }
    const uart_port_t port = static_cast<uart_port_t>(port_number);

    ESP_LOGI(TAG, "Forcing low-level UART reinit on port %d (tx=%d, rx=%d)", (int)port, this->tx_pin_, this->rx_pin_);

    // IMPORTANT: do not delete/reinstall the driver here to avoid conflict with UARTComponent
    // We reconfigure in-place and sanitize only pins that are explicitly known.
    const bool tx_known = this->tx_pin_ >= 0;
    const bool rx_known = this->rx_pin_ >= 0;
    if (tx_known) gpio_reset_pin((gpio_num_t)this->tx_pin_);
    if (rx_known) gpio_reset_pin((gpio_num_t)this->rx_pin_);
    CUSTOM_DELAY(2);

    // Settings SERIAL_8E1 @ 2400 bauds (values ​​from the UARTComponent config)
    uart_config_t cfg = {};
    cfg.baud_rate = this->parent_ ? (int)this->parent_->get_baud_rate() : 2400;
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_EVEN;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.rx_flow_ctrl_thresh = 0;

    uart_param_config(port, &cfg);

    if (tx_known || rx_known) {
        const int tx = tx_known ? this->tx_pin_ : UART_PIN_NO_CHANGE;
        const int rx = rx_known ? this->rx_pin_ : UART_PIN_NO_CHANGE;
        esp_err_t pin_err = uart_set_pin(port, (gpio_num_t)tx, (gpio_num_t)rx,
                                         UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        if (pin_err != ESP_OK) {
            ESP_LOGE(TAG, "uart_set_pin failed: %s", esp_err_to_name(pin_err));
        }
    } else {
        ESP_LOGW(TAG, "TX/RX pins are unknown; keeping the existing UART pin assignment");
    }

    // RX idle high: ensure a pull-up (useful at low bitrates/8E1)
    if (rx_known) {
        gpio_set_pull_mode((gpio_num_t)this->rx_pin_, GPIO_PULLUP_ONLY);
    }

    // Ensure classic UART mode
    uart_set_mode(port, UART_MODE_UART);

    // Wait for any TX in progress to finish (if driver already installed)
    uart_wait_tx_done(port, pdMS_TO_TICKS(20));

    // Fix UART clock source (lower bits may be sensitive)
#if defined(UART_SCLK_XTAL)
    uart_set_sclk(port, UART_SCLK_XTAL);
#elif defined(UART_SCLK_DEFAULT)
    uart_set_sclk(port, UART_SCLK_DEFAULT);
#elif defined(UART_SCLK_APB)
    uart_set_sclk(port, UART_SCLK_APB);
#endif
    // Explicitly re-force baud after sclk
    uart_set_baudrate(port, cfg.baud_rate);

    // Disable inversion/flow control
    uart_set_line_inverse(port, UART_SIGNAL_INV_DISABLE);
    uart_set_hw_flow_ctrl(port, UART_HW_FLOWCTRL_DISABLE, 0);

    // Short RX timeout for quick emptying
    uart_set_rx_timeout(port, 2);

    // Purge buffers to avoid residue
    uart_flush_input(port);
    CUSTOM_DELAY(2);

    // Diagnostics
    uint32_t eff_baud = 0;
    uart_get_baudrate(port, &eff_baud);
    ESP_LOGD(TAG, "UART effective baud=%lu tx_pin=%d rx_pin=%d", (unsigned long)eff_baud, this->tx_pin_, this->rx_pin_);
#else
    // No ESP32: nothing to do
#endif
}

void CN105Climate::increment_checksum_errors() {
    this->checksum_error_count_++;
    if (this->checksum_error_sensor_ != nullptr) {
        this->checksum_error_sensor_->publish_state(this->checksum_error_count_);
    }
}

void CN105Climate::increment_packet_drops() {
    this->packet_drop_count_++;
    if (this->packet_drop_sensor_ != nullptr) {
        this->packet_drop_sensor_->publish_state(this->packet_drop_count_);
    }
}

void CN105Climate::increment_retransmissions() {
    this->retransmission_count_++;
    if (this->retransmission_sensor_ != nullptr) {
        this->retransmission_sensor_->publish_state(this->retransmission_count_);
    }
}

void CN105Climate::increment_invalid_frames() {
    this->invalid_frame_count_++;
    if (this->invalid_frame_count_sensor_ != nullptr) {
        this->invalid_frame_count_sensor_->publish_state(this->invalid_frame_count_);
    }
}

void CN105Climate::increment_response_timeouts() {
    this->response_timeout_count_++;
    if (this->response_timeout_count_sensor_ != nullptr) {
        this->response_timeout_count_sensor_->publish_state(this->response_timeout_count_);
    }
}

void CN105Climate::increment_queue_rejections() {
    this->queue_rejection_count_++;
    if (this->queue_rejection_count_sensor_ != nullptr) {
        this->queue_rejection_count_sensor_->publish_state(this->queue_rejection_count_);
    }
}

void CN105Climate::increment_partial_frame_timeouts() {
    this->partial_frame_timeout_count_++;
    if (this->partial_frame_timeout_count_sensor_ != nullptr) {
        this->partial_frame_timeout_count_sensor_->publish_state(this->partial_frame_timeout_count_);
    }
}

void CN105Climate::increment_resyncs() {
    this->resync_count_++;
    if (this->resync_count_sensor_ != nullptr) {
        this->resync_count_sensor_->publish_state(this->resync_count_);
    }
}

void CN105Climate::increment_unacked_writes() {
    this->unacked_write_count_++;
    if (this->unacked_write_count_sensor_ != nullptr) {
        this->unacked_write_count_sensor_->publish_state(this->unacked_write_count_);
    }
}

void CN105Climate::publish_disabled_requests_() {
    if (this->disabled_requests_sensor_ == nullptr) return;
    publish_text_if_changed(this->disabled_requests_sensor_, this->scheduler_.disabled_requests());
}

void CN105Climate::publish_request_diagnostics_() {
    if (this->request_diagnostics_sensor_ == nullptr) return;
    const uint32_t now = CUSTOM_MILLIS;
    if ((now - this->last_request_diagnostics_publish_ms_) < 1000U) return;
    this->last_request_diagnostics_publish_ms_ = now;
    publish_text_if_changed(this->request_diagnostics_sensor_,
                            this->scheduler_.diagnostics(now));
}

void CN105Climate::record_energy_counter_(uint16_t value) {
    if (this->energy_counter_rollover_sensor_ == nullptr) {
        this->last_energy_counter_ = value;
        this->energy_counter_initialized_ = true;
        return;
    }
    if (this->energy_counter_initialized_ && value < this->last_energy_counter_) {
        publish_binary_if_changed(this->energy_counter_rollover_sensor_, true);
    } else {
        publish_binary_if_changed(this->energy_counter_rollover_sensor_, false);
    }
    this->last_energy_counter_ = value;
    this->energy_counter_initialized_ = true;
}

void CN105Climate::publish_raw_payload_(uint8_t code) {
    text_sensor::TextSensor* target = nullptr;
    switch (code) {
    case 0x02: target = this->raw_02_sensor_; break;
    case 0x05: target = this->raw_05_sensor_; break;
    case 0x06: target = this->raw_06_sensor_; break;
    case 0x09: target = this->raw_09_sensor_; break;
    case 0x42: target = this->raw_42_sensor_; break;
    default: return;
    }
    if (target == nullptr) return;
    const uint32_t now = CUSTOM_MILLIS;
    if ((now - this->last_raw_publish_ms_[code]) < 1000U) return;
    this->last_raw_publish_ms_[code] = now;

    const int len = this->parser_.data_length();
    std::string hex;
    hex.reserve(static_cast<size_t>(len) * 3);
    char buf[4];
    for (int i = 0; i < len; ++i) {
        std::snprintf(buf, sizeof(buf), "%02X", this->data[i]);
        if (!hex.empty()) hex += ' ';
        hex += buf;
    }
    publish_text_if_changed(target, hex);
}

void CN105Climate::append_raw_capture_(uint8_t code) {
    if (this->raw_capture_sensor_ == nullptr) return;

    const int len = this->parser_.data_length();
    std::string entry = format_raw_capture_entry(CUSTOM_MILLIS, code, this->data, len);

    this->raw_capture_entries_.push_back(std::move(entry));
    while (this->raw_capture_entries_.size() > this->raw_capture_max_entries_) {
        this->raw_capture_entries_.erase(this->raw_capture_entries_.begin());
    }

    std::string joined;
    for (const auto& captured : this->raw_capture_entries_) {
        if (!joined.empty()) joined += '\n';
        joined += captured;
    }
    publish_text_if_changed(this->raw_capture_sensor_, joined);
}

void CN105Climate::clear_raw_capture_() {
    this->raw_capture_entries_.clear();
    publish_text_if_changed(this->raw_capture_sensor_, "");
}

void CN105Climate::note_status_report() {
    this->has_status_report_ = true;
    this->last_status_ms_ = CUSTOM_MILLIS;
    this->update_communication_diagnostics();
}

void CN105Climate::update_communication_diagnostics() {
    const uint32_t now = CUSTOM_MILLIS;
    const uint8_t expired = this->set_ack_tracker_.expire(now, this->write_ack_timeout_ms_);
    for (uint8_t i = 0; i < expired; ++i) {
        this->increment_unacked_writes();
    }

    uint32_t age_s = 0;
    bool connected = false;

    if (this->has_status_report_) {
        const uint32_t age_ms = now - this->last_status_ms_;
        age_s = age_ms / 1000U;
        // Three polling intervals without a 0x06 report is enough to call the
        // data link stale, independently of the handshake FSM.
        const uint32_t max_age_ms = std::max<uint32_t>(this->update_interval_ * 3U, 1000U);
        connected = age_ms <= max_age_ms;
    }

    publish_binary_if_changed(this->communication_connected_sensor_, connected);

    if (this->last_status_age_sensor_ != nullptr &&
        (now - this->last_status_age_publish_ms_) >= 1000U) {
        publish_sensor_if_changed(this->last_status_age_sensor_, static_cast<float>(age_s));
        this->last_status_age_publish_ms_ = now;
    }
    this->publish_disabled_requests_();
    this->publish_request_diagnostics_();
}
