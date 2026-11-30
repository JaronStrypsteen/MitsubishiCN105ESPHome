#include "cn105.h"
#include <algorithm>  // for std::max
#include <cmath>
#include <cstring>

using namespace esphome;

uint8_t CN105Climate::checkSum(uint8_t bytes[], int len) {
    return cn105_protocol::checksum(bytes, len);
}


void CN105Climate::sendFirstConnectionPacket() {
    if (this->isUARTReady_()) {
        this->lastReconnectTimeMs = CUSTOM_MILLIS;          // marker to prevent to many reconnections
        this->setHeatpumpConnected(false);
        uint8_t packet[CONNECT_LEN];
        memcpy(packet, CONNECT, CONNECT_LEN);
        packet[3] = this->profile_->id();

        // Choix du mode de handshake: standard (0x5A) ou installateur (0x5B)
        packet[1] = (this->installer_mode_effective_) ? 0x5B : 0x5A;
        // CONNECT a un checksum pré-calculé dans la constante; si on modifie l'octet commande, on doit le recalculer.
        packet[CONNECT_LEN - 1] = checkSum(packet, CONNECT_LEN - 1);

        ESP_LOGI(LOG_CONN_TAG, "Envoi du paquet de connexion en mode %s (0x%02X), profile 0x%02X...",
            packet[1] == 0x5B ? "Installateur" : "Standard", packet[1], packet[3]);

        // Détails des octets en DEBUG sur le tag de connexion
        this->hpPacketDebug(packet, CONNECT_LEN, LOG_CONN_TAG);

        this->writePacket(packet, CONNECT_LEN, false);      // checkIsActive=false because it's the first packet and we don't have any reply yet

        this->lastSend = CUSTOM_MILLIS;
        this->lastConnectRqTimeMs = CUSTOM_MILLIS;
        this->nbHeatpumpConnections_++;

        // we wait for a 10s timeout to check if the hp has replied to connection packet
        this->set_timeout("checkFirstConnection", 10000, [this]() {
            if (!this->isHeatpumpConnected()) {
                ESP_LOGE(LOG_CONN_TAG, "--> Heatpump did not reply: NOT CONNECTED <--");
                // Fallback automatique: si le mode installateur est demandé mais que la PAC ignore 0x5B,
                // on retente une fois en mode standard (0x5A) pour préserver la connectivité.
                if (this->installer_mode_ && this->installer_mode_effective_ && !this->installer_mode_fallback_done_) {
                    this->installer_mode_effective_ = false;
                    this->installer_mode_fallback_done_ = true;
                    ESP_LOGW(LOG_CONN_TAG, "No reply to installer handshake (0x5B). Falling back to standard handshake (0x5A).");
                }
                ESP_LOGI(LOG_CONN_TAG, "Reinitializing UART and trying to connect again...");
                this->reconnectUART();
            }});

    } else {
        ESP_LOGE(LOG_CONN_TAG, "UART doesn't seem to be connected...");
        this->setupUART();
        // No blocking delay: the connection FSM retries on a 2s cadence.
    }
}

// void CN105Climate::statusChanged() {
//     ESP_LOGD(TAG, "hpStatusChanged ->");
//     this->current_temperature = currentStatus.roomTemperature;

//     ESP_LOGD(TAG, "t°: %f", currentStatus.roomTemperature);
//     ESP_LOGD(TAG, "operating: %d", currentStatus.operating);
//     ESP_LOGD(TAG, "compressor freq: %f", currentStatus.compressorFrequency);

//     this->updateAction();
//     this->publish_state();
// }

void CN105Climate::prepareInfoPacket(uint8_t* packet, int length) {
    ESP_LOGV(TAG, "preparing info packet...");

    memset(packet, 0, length * sizeof(uint8_t));

    for (int i = 0; i < INFOHEADER_LEN && i < length; i++) {
        packet[i] = INFOHEADER[i];
    }
    if (length > 3) {
        packet[3] = this->profile_->id();
    }
}

void CN105Climate::prepareSetPacket(uint8_t* packet, int length) {
    ESP_LOGV(TAG, "preparing Set packet...");
    memset(packet, 0, length * sizeof(uint8_t));

    for (int i = 0; i < HEADER_LEN && i < length; i++) {
        packet[i] = HEADER[i];
    }
    if (length > 3) {
        packet[3] = this->profile_->id();
    }
}

static uint8_t pending_write_priority_(PendingWriteKind kind) {
    switch (kind) {
    case PendingWriteKind::SETTINGS: return 3;
    case PendingWriteKind::RUN_STATES: return 2;
    case PendingWriteKind::REMOTE_TEMP: return 1;
    case PendingWriteKind::GENERAL:
    default: return 0;
    }
}

bool CN105Climate::enqueue_pending_write_(const uint8_t* packet, int length, bool checkIsActive,
                                          PendingWriteKind kind, float value) {
    if (length <= 0 || length > PACKET_LEN) {
        ESP_LOGE(TAG, "Packet length %d is invalid (PACKET_LEN %d), dropping.", length, PACKET_LEN);
        this->increment_queue_rejections();
        return false;
    }

    uint32_t generation = 0;
    switch (kind) {
    case PendingWriteKind::SETTINGS:
        generation = this->wantedSettings.generation;
        break;
    case PendingWriteKind::RUN_STATES:
        generation = this->wantedRunStates.generation;
        break;
    case PendingWriteKind::GENERAL:
    case PendingWriteKind::REMOTE_TEMP:
    default:
        break;
    }

    // Newest generation coalesces older queued writes for the same kind.
    for (uint8_t i = 0; i < this->pending_write_count_; ) {
        PendingWrite& queued = this->pending_writes_[i];
        bool same_kind = queued.kind == kind;
        bool older_generation =
            (kind == PendingWriteKind::SETTINGS || kind == PendingWriteKind::RUN_STATES) &&
            same_kind && queued.generation != generation;
        bool coalesce_remote_temp = (kind == PendingWriteKind::REMOTE_TEMP) && same_kind;
        bool exact_duplicate = same_kind && queued.generation == generation &&
            queued.length == length && queued.check_is_active == checkIsActive &&
            std::fabs(queued.value - value) < 0.001f &&
            std::memcmp(queued.bytes, packet, static_cast<size_t>(length)) == 0;
        if (exact_duplicate) {
            ESP_LOGD(TAG, "Duplicate deferred %s write already queued; not adding another",
                     kind == PendingWriteKind::SETTINGS ? "settings" :
                     kind == PendingWriteKind::RUN_STATES ? "run-state" : "packet");
            return true;
        }
        if (older_generation || coalesce_remote_temp) {
            for (uint8_t j = i + 1; j < this->pending_write_count_; ++j) {
                this->pending_writes_[j - 1] = this->pending_writes_[j];
            }
            --this->pending_write_count_;
            this->pending_writes_[this->pending_write_count_] = PendingWrite{};
            continue;
        }
        ++i;
    }

    if (this->pending_write_count_ >= MAX_PENDING_WRITES) {
        // Drop lowest-priority oldest entry to make room for higher-priority new write.
        int drop_idx = -1;
        uint8_t new_prio = pending_write_priority_(kind);
        for (uint8_t i = 0; i < this->pending_write_count_; ++i) {
            uint8_t prio = pending_write_priority_(this->pending_writes_[i].kind);
            if (prio < new_prio) {
                if (drop_idx < 0 || prio < pending_write_priority_(this->pending_writes_[drop_idx].kind)) {
                    drop_idx = i;
                }
            }
        }
        if (drop_idx < 0) {
            ESP_LOGE(TAG, "Pending write queue full (%u entries), dropping new packet",
                     static_cast<unsigned>(this->pending_write_count_));
            this->increment_queue_rejections();
            return false;
        }
        this->expire_pending_write_(this->pending_writes_[drop_idx]);
        for (uint8_t j = static_cast<uint8_t>(drop_idx) + 1; j < this->pending_write_count_; ++j) {
            this->pending_writes_[j - 1] = this->pending_writes_[j];
        }
        --this->pending_write_count_;
        this->pending_writes_[this->pending_write_count_] = PendingWrite{};
    }

    PendingWrite& entry = this->pending_writes_[this->pending_write_count_++];
    entry = PendingWrite{};
    std::memcpy(entry.bytes, packet, static_cast<size_t>(length));
    entry.length = static_cast<uint8_t>(length);
    entry.check_is_active = checkIsActive;
    entry.kind = kind;
    entry.value = value;
    entry.generation = generation;
    entry.created_ms = CUSTOM_MILLIS;
    return true;
}

bool CN105Climate::dequeue_pending_write_(PendingWrite& out) {
    if (this->pending_write_count_ == 0) return false;
    out = this->pending_writes_[0];
    for (uint8_t i = 1; i < this->pending_write_count_; ++i) {
        this->pending_writes_[i - 1] = this->pending_writes_[i];
    }
    --this->pending_write_count_;
    this->pending_writes_[this->pending_write_count_] = PendingWrite{};
    return true;
}

bool CN105Climate::requeue_pending_write_(const PendingWrite& entry) {
    if (this->pending_write_count_ >= MAX_PENDING_WRITES) {
        ESP_LOGE(TAG, "Pending write queue full while restoring a deferred packet");
        this->increment_queue_rejections();
        return false;
    }
    for (uint8_t i = this->pending_write_count_; i > 0; --i) {
        this->pending_writes_[i] = this->pending_writes_[i - 1];
    }
    this->pending_writes_[0] = entry;
    ++this->pending_write_count_;
    return true;
}

void CN105Climate::expire_pending_write_(const PendingWrite& entry) {
    ESP_LOGW(TAG, "Deferred %s write expired after %" PRIu32 " ms; restoring reported state (no blind retry)",
             entry.kind == PendingWriteKind::SETTINGS ? "settings" :
             entry.kind == PendingWriteKind::RUN_STATES ? "run-state" : "packet",
             PENDING_WRITE_TTL_MS);

    switch (entry.kind) {
    case PendingWriteKind::SETTINGS:
        this->wantedSettings.hasBeenSent = false;
        if (entry.generation == this->wantedSettings.generation) {
            this->wantedSettings.resetSettings();
            this->profile_->apply_received_settings(this->currentSettings);
            this->publish_state();
            this->loopCycle.deferCycle();
        }
        break;
    case PendingWriteKind::RUN_STATES:
        this->wantedRunStates.hasBeenSent = false;
        if (entry.generation == this->wantedRunStates.generation) {
            this->wantedRunStates.resetSettings();
            this->publishWantedRunStatesStateToHA();
            this->loopCycle.deferCycle();
        }
        break;
    case PendingWriteKind::REMOTE_TEMP:
    case PendingWriteKind::GENERAL:
    default:
        break;
    }
}

bool CN105Climate::write_packet_now_(uint8_t* packet, int length) {
    ESP_LOGD(TAG, "writing packet...");
    this->hpPacketDebug(packet, length, "WRITE");

    for (int i = 0; i < length; i++) {
        this->get_hw_serial_()->write_byte((uint8_t)packet[i]);
    }

    // Track set-packet ACKs (0x41). Info requests and connect handshakes have
    // their own response/timeout semantics.
    if (length > 1 && packet[1] == 0x41) {
        if (this->awaiting_write_ack_) {
            this->increment_unacked_writes();
        }
        this->awaiting_write_ack_ = true;
        this->awaiting_write_ack_ms_ = CUSTOM_MILLIS;
    }

    // Prevent sending wantedSettings too soon after writing for example the remote temperature update packet
    this->lastSend = CUSTOM_MILLIS;
    return true;
}

bool CN105Climate::writePacket(uint8_t* packet, int length, bool checkIsActive,
                               PendingWriteKind kind, float value) {
    if (length <= 0 || length > PACKET_LEN) {
        ESP_LOGE(TAG, "Packet length %d is invalid (PACKET_LEN %d), dropping.", length, PACKET_LEN);
        this->increment_queue_rejections();
        return false;
    }

    if ((this->isUARTReady_()) &&
        (this->isHeatpumpConnectionActive() || (!checkIsActive))) {
        return this->write_packet_now_(packet, length);
    }

    ESP_LOGW(TAG, "could not write as asked, because UART is not connected");
    this->increment_retransmissions();
    if (this->state_ != DriverState::CONNECTING &&
        (CUSTOM_MILLIS - this->lastReconnectTimeMs) >= this->reconnect_interval_ms_) {
        this->reconnectUART();
    } else {
        ESP_LOGD(TAG, "Connection/handshake already in progress; keeping handshake intact");
    }
    ESP_LOGW(TAG, "delaying packet writing because we need to reconnect first...");
    if (!this->enqueue_pending_write_(packet, length, checkIsActive, kind, value)) {
        return false;
    }
    this->cancel_timeout("write");
    this->set_timeout("write", PENDING_WRITE_RETRY_MS, [this]() { this->try_write_pending_packet(); });
    return false;
}

void CN105Climate::finish_write_(PendingWriteKind kind, float value, uint32_t generation) {
    switch (kind) {
    case PendingWriteKind::SETTINGS:
        this->wantedSettings.last_sent_ms = CUSTOM_MILLIS;
        if (generation != this->wantedSettings.generation) {
            // A newer command arrived while the packet was queued. Keep it
            // pending; publishing the old packet would overwrite HA state.
            this->wantedSettings.hasBeenSent = false;
            ESP_LOGD(TAG, "Skipping stale settings completion (packet gen %u, current gen %u)",
                     static_cast<unsigned>(generation), static_cast<unsigned>(this->wantedSettings.generation));
            return;
        }
        this->wantedSettings.hasBeenSent = true;
        this->publishWantedSettingsStateToHA();
        this->wantedSettings.resetSettings();
        this->loopCycle.deferCycle();
        break;
    case PendingWriteKind::RUN_STATES:
        this->wantedRunStates.last_sent_ms = CUSTOM_MILLIS;
        if (generation != this->wantedRunStates.generation) {
            this->wantedRunStates.hasBeenSent = false;
            ESP_LOGD(TAG, "Skipping stale run-state completion (packet gen %u, current gen %u)",
                     static_cast<unsigned>(generation), static_cast<unsigned>(this->wantedRunStates.generation));
            return;
        }
        this->wantedRunStates.hasBeenSent = true;
        this->publishWantedRunStatesStateToHA();
        this->wantedRunStates.resetSettings();
        this->loopCycle.deferCycle();
        break;
    case PendingWriteKind::REMOTE_TEMP:
        this->last_remote_temp_send_ms_ = CUSTOM_MILLIS;
        this->last_remote_temp_sent_ = value;
        break;
    case PendingWriteKind::GENERAL:
    default:
        break;
    }
}

void CN105Climate::try_write_pending_packet() {
    const uint32_t now = CUSTOM_MILLIS;

    // Expire stale entries first.
    for (uint8_t i = 0; i < this->pending_write_count_; ) {
        if ((now - this->pending_writes_[i].created_ms) >= PENDING_WRITE_TTL_MS) {
            PendingWrite expired = this->pending_writes_[i];
            for (uint8_t j = i + 1; j < this->pending_write_count_; ++j) {
                this->pending_writes_[j - 1] = this->pending_writes_[j];
            }
            --this->pending_write_count_;
            this->pending_writes_[this->pending_write_count_] = PendingWrite{};
            this->expire_pending_write_(expired);
            continue;
        }
        ++i;
    }

    if (this->pending_write_count_ == 0) return;

    const bool uart_ready = this->isUARTReady_();
    const bool hp_active = this->isHeatpumpConnectionActive();

    int best_idx = -1;
    uint8_t best_prio = 0;
    for (uint8_t i = 0; i < this->pending_write_count_; ++i) {
        const PendingWrite& e = this->pending_writes_[i];
        const bool writable = uart_ready && (!e.check_is_active || hp_active);
        if (!writable) {
            // Un-writable noncritical entries must not block the head of queue.
            // Critical entries (SETTINGS/RUN_STATES) remain pending.
            if (e.kind == PendingWriteKind::SETTINGS || e.kind == PendingWriteKind::RUN_STATES) {
                continue;
            }
            // Skip noncritical unwritable for now; try others.
            continue;
        }
        const uint8_t prio = pending_write_priority_(e.kind);
        if (best_idx < 0 || prio > best_prio) {
            best_idx = i;
            best_prio = prio;
        }
    }

    if (best_idx < 0) {
        // Nothing writable now. If connection is down, kick reconnect.
        if (!uart_ready || !hp_active) {
            if (this->state_ != DriverState::CONNECTING &&
                (CUSTOM_MILLIS - this->lastReconnectTimeMs) >= this->reconnect_interval_ms_) {
                this->reconnectUART();
            }
        }
    } else {
        PendingWrite entry = this->pending_writes_[best_idx];
        for (uint8_t j = static_cast<uint8_t>(best_idx) + 1; j < this->pending_write_count_; ++j) {
            this->pending_writes_[j - 1] = this->pending_writes_[j];
        }
        --this->pending_write_count_;
        this->pending_writes_[this->pending_write_count_] = PendingWrite{};

        if (this->write_packet_now_(entry.bytes, entry.length)) {
            this->finish_write_(entry.kind, entry.value, entry.generation);
        } else {
            // A failed bus write must not create an endless retry chain.
            this->expire_pending_write_(entry);
        }
    }

    if (this->pending_write_count_ > 0) {
        this->cancel_timeout("write");
        this->set_timeout("write", PENDING_WRITE_RETRY_MS,
                          [this]() { this->try_write_pending_packet(); });
    }
}

const char* CN105Climate::getModeSetting() {
    if (this->wantedSettings.mode) {
        return this->wantedSettings.mode;
    } else {
        return this->currentSettings.mode;
    }
}

const char* CN105Climate::getPowerSetting() {
    if (this->wantedSettings.power) {
        return this->wantedSettings.power;
    } else {
        return this->currentSettings.power;
    }
}

const char* CN105Climate::getVaneSetting() {
    if (this->wantedSettings.vane) {
        return this->wantedSettings.vane;
    } else {
        return this->currentSettings.vane;
    }
}

const char* CN105Climate::getWideVaneSetting() {
    return this->profile_->wide_vane_setting();
}

const char* CN105Climate::getFanSpeedSetting() {
    if (this->wantedSettings.fan) {
        return this->wantedSettings.fan;
    } else {
        return this->currentSettings.fan;
    }
}

float CN105Climate::getTemperatureSetting() {
    if (this->wantedSettings.temperature != -1.0) {
        return this->wantedSettings.temperature;
    } else {
        return this->currentSettings.temperature;
    }
}
const char* CN105Climate::getAirflowControlSetting() {
    if (this->wantedRunStates.airflow_control) {
        return this->wantedRunStates.airflow_control;
    } else {
        return this->currentRunStates.airflow_control;
    }
}
bool CN105Climate::getAirPurifierRunState() {
    const int8_t val = (this->wantedRunStates.air_purifier > -1)
        ? this->wantedRunStates.air_purifier
        : this->currentRunStates.air_purifier;
    return val > 0;
}
bool CN105Climate::getNightModeRunState() {
    const int8_t val = (this->wantedRunStates.night_mode > -1)
        ? this->wantedRunStates.night_mode
        : this->currentRunStates.night_mode;
    return val > 0;
}
bool CN105Climate::getCirculatorRunState() {
    const int8_t val = (this->wantedRunStates.circulator > -1)
        ? this->wantedRunStates.circulator
        : this->currentRunStates.circulator;
    return val > 0;
}


void CN105Climate::createPacket(uint8_t* packet) {
    prepareSetPacket(packet, PACKET_LEN);

    this->profile_->encode_control(packet);
    packet[21] = checkSum(packet, 21);
}

void CN105Climate::publishWantedSettingsStateToHA() {
    this->profile_->apply_wanted_settings();
    this->publish_state();
}

void CN105Climate::publishWantedRunStatesStateToHA() {
    this->profile_->apply_wanted_run_states();
}


void CN105Climate::sendWantedSettingsDelegate() {
    ESP_LOGI(TAG, "sending wantedSettings..");
    this->debugSettings("wantedSettings", wantedSettings);
    // and then we send the update packet
    uint8_t packet[PACKET_LEN] = {};
    this->createPacket(packet);
    const uint32_t generation = this->wantedSettings.generation;
    const bool written = this->writePacket(packet, PACKET_LEN, true,
                                           PendingWriteKind::SETTINGS);
    this->hpPacketDebug(packet, 22, "WRITE_SETTINGS");

    if (!written) {
        // The packet was queued for a later retry. Keep the wanted settings
        // pending so the completion path can publish/reset exactly once.
        this->wantedSettings.hasBeenSent = false;
        ESP_LOGW(TAG, "wantedSettings write deferred; keeping pending state");
        return;
    }

    this->wantedSettings.hasBeenSent = true;
    this->finish_write_(PendingWriteKind::SETTINGS, 0.0f, generation);
}

/**
 * builds and send all an update packet to the heatpump
 *
 *
*/
void CN105Climate::sendWantedSettings() {
    if (this->isHeatpumpConnectionActive() && this->isUARTReady_()) {
        if (CUSTOM_MILLIS - this->lastSend > 300) {        // we don't want to send too many packets

            //this->cycleEnded();   // only if we let the cycle be interrupted to send wented settings

#ifdef USE_ESP32
            std::lock_guard<std::mutex> guard(wantedSettingsMutex);
            this->sendWantedSettingsDelegate();
#else
            if (!this->emulate_mutex_pending_) {
                this->emulateMutex("WRITE_SETTINGS", std::bind(&CN105Climate::sendWantedSettingsDelegate, this));
            }
#endif

        } else {
            ESP_LOGD(TAG, "will sendWantedSettings later because we've sent one too recently...");
        }
    } else {
        this->reconnectIfConnectionLost();
    }
}

void CN105Climate::buildAndSendRequestPacket(int packetType) {
    // Legacy path kept temporarily if some callsites still pass packetType indices.
    // Map legacy indices to real codes and delegate to buildAndSendInfoPacket.
    uint8_t code = 0x02; // default to settings
    switch (packetType) {
    case 0: code = 0x02; break; // Settings
    case 1: code = 0x03; break; // Room temp
    case 2: code = 0x04; break; // Error info
    case 3: code = 0x05; break; // Timers
    case 4: code = 0x06; break; // Status
    case 5: code = 0x09; break; // Standby / Sub-mode
    case 6: code = 0x42; break; // HVAC options
    default: code = 0x02; break;
    }
    this->buildAndSendInfoPacket(code);
}

void CN105Climate::buildAndSendInfoPacket(uint8_t code) {
    uint8_t packet[PACKET_LEN] = {};
    createInfoPacket(packet, code);
    this->writePacket(packet, PACKET_LEN);
}

void CN105Climate::buildAndSendRequestsInfoPackets() {
    if (this->isHeatpumpConnected()) {
        ESP_LOGV(LOG_UPD_INT_TAG, "triggering infopacket because of update interval tick");
        ESP_LOGV("CONTROL_WANTED_SETTINGS", "hasChanged is %s", wantedSettings.hasChanged ? "true" : "false");
        this->loopCycle.cycleStarted();
        this->nbCycles_++;
        // Envoie la première requête activable (la liste est enregistrée une fois au constructeur)
        this->scheduler_.send_next_after(0x00); // 0x00 -> start, pick first eligible
    } else {
        this->reconnectIfConnectionLost();
    }
}

void CN105Climate::createInfoPacket(uint8_t* packet, uint8_t code) {
    ESP_LOGD(TAG, "creating Info packet");
    prepareInfoPacket(packet, PACKET_LEN);

    // directly set requested info code (0x02, 0x03, 0x06, 0x09, 0x42, ...)
    packet[5] = code;

    // add the checksum
    uint8_t chkSum = checkSum(packet, 21);
    packet[21] = chkSum;
}


void CN105Climate::sendRemoteTemperaturePacket() {
    if (!this->profile_->allow_operation(cn105::ProfileFeature::REMOTE_TEMPERATURE)) return;

    // Build and send the remote temperature packet (0x07) without affecting watchdog/keep-alive timers

    // Debounce logic: avoid flooding the bus with identical temperature values
    // Only skip if: same temperature AND sent recently (within half of keep-alive interval, min 5s)
    uint32_t now = CUSTOM_MILLIS;
    uint32_t min_interval = this->remote_temp_keepalive_interval_ms_ > 0
        ? std::max(this->remote_temp_keepalive_interval_ms_ / 2, (uint32_t)5000)
        : 5000;  // Default 5s if keep-alive disabled

    bool temp_changed = (this->remoteTemperature_ != this->last_remote_temp_sent_);
    uint32_t elapsed = now - this->last_remote_temp_send_ms_;

    if (!temp_changed && elapsed < min_interval) {
        // Debounce: skip this send
        this->remote_temp_debounce_skip_count_++;

        // Detect conflicting heartbeat pattern: multiple rapid calls with same value
        // After 3 consecutive skips, warn the user (only once)
        // Only show warning if keep-alive is enabled - if disabled, manual heartbeat is intentional
        if (this->remote_temp_debounce_skip_count_ >= 3 &&
            !this->remote_temp_heartbeat_warning_shown_ &&
            this->remote_temp_keepalive_interval_ms_ > 0) {
            this->remote_temp_heartbeat_warning_shown_ = true;
            ESP_LOGW(LOG_REMOTE_TEMP,
                "Detected repeated remote temperature calls with unchanged value (%.1f). "
                "If you have a manual heartbeat/interval in YAML, consider removing it - "
                "the built-in keep-alive (every %lu ms) handles this automatically. "
                "See 'remote_temperature_keepalive_interval' option in documentation.",
                this->remoteTemperature_, (unsigned long)this->remote_temp_keepalive_interval_ms_);
        }

        ESP_LOGD(LOG_REMOTE_TEMP, "Debounce: skipping remote temp send (same value %.1f, %lu ms since last send, min interval %lu ms, skip #%d)",
            this->remoteTemperature_, (unsigned long)elapsed, (unsigned long)min_interval, this->remote_temp_debounce_skip_count_);
        return;
    }

    // Reset debounce skip counter on successful send
    this->remote_temp_debounce_skip_count_ = 0;

    uint8_t packet[PACKET_LEN] = {};

    prepareSetPacket(packet, PACKET_LEN);

    this->profile_->encode_remote_temperature(packet);
    // add the checksum
    uint8_t chkSum = checkSum(packet, 21);
    packet[21] = chkSum;

    ESP_LOGD(LOG_REMOTE_TEMP, "Sending remote temperature packet... -> %.1f%s",
        this->remoteTemperature_, temp_changed ? " (changed)" : " (keep-alive)");
    const float sent_value = this->remoteTemperature_;
    const bool written = writePacket(packet, PACKET_LEN, true,
                                     PendingWriteKind::REMOTE_TEMP, sent_value);
    if (written) {
        // Debounce tracking reflects an actual bus write (or a successful
        // deferred write, handled by finish_write_).
        this->finish_write_(PendingWriteKind::REMOTE_TEMP, sent_value, 0);
    } else {
        this->remote_temp_debounce_skip_count_ = 0;
    }
}

void CN105Climate::sendRemoteTemperature() {
    this->shouldSendExternalTemperature_ = false;

    // Send the packet
    this->sendRemoteTemperaturePacket();
}

void CN105Climate::sendWantedRunStates() {
    if (!this->profile_->allow_operation(cn105::ProfileFeature::AUXILIARY_CONTROLS)) {
        this->wantedRunStates.resetSettings();
        return;
    }

    uint8_t packet[PACKET_LEN] = {};

    prepareSetPacket(packet, PACKET_LEN);

    this->profile_->encode_run_states(packet);
    // Add the checksum
    uint8_t chkSum = checkSum(packet, 21);
    packet[21] = chkSum;
    ESP_LOGD(LOG_SET_RUN_STATE, "Sending set run state package (0x08)");
    const uint32_t generation = this->wantedRunStates.generation;
    const bool written = writePacket(packet, PACKET_LEN, true,
                                     PendingWriteKind::RUN_STATES);
    if (!written) {
        this->wantedRunStates.hasBeenSent = false;
        ESP_LOGW(TAG, "wantedRunStates write deferred; keeping pending state");
        return;
    }

    this->wantedRunStates.hasBeenSent = true;
    this->finish_write_(PendingWriteKind::RUN_STATES, 0.0f, generation);
}
