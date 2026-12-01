#include "request_scheduler.h"
#include "Globals.h"
#include "cn105.h"
#include <esphome.h>

using namespace esphome;

RequestScheduler::RequestScheduler(
    SendCallback send_callback,
    TimeoutCallback timeout_callback,
    TerminateCallback terminate_callback,
    ContextCallback context_callback
) : send_callback_(send_callback),
timeout_callback_(timeout_callback),
terminate_callback_(terminate_callback),
context_callback_(context_callback) {}

void RequestScheduler::register_request(InfoRequest& req) {
    requests_.push_back(req);
}

void RequestScheduler::clear_requests() {
    requests_.clear();
}

void RequestScheduler::disable_request(uint8_t code) {
    for (auto& req : requests_) {
        if (req.code == code) {
            req.disabled = true;
            req.failure_kind = InfoRequest::FAILURE_PERMANENT;
            break;
        }
    }
}

void RequestScheduler::enable_request(uint8_t code) {
    for (auto& req : requests_) {
        if (req.code == code) {
            req.disabled = false;
            req.failures = 0;
            req.failure_kind = InfoRequest::FAILURE_NONE;
            break;
        }
    }
}

void RequestScheduler::reenable_temporary_failures() {
    for (auto& req : requests_) {
        if (req.disabled && req.failure_kind == InfoRequest::FAILURE_TEMPORARY) {
            req.disabled = false;
            req.failures = 0;
            req.failure_kind = InfoRequest::FAILURE_NONE;
            req.awaiting = false;
            ESP_LOGI(LOG_CYCLE_TAG, "Re-enabling temporarily disabled %s (0x%02X)",
                     req.description, req.code);
        }
    }
}

void RequestScheduler::reset_cycle() {
    for (auto& req : requests_) {
        req.awaiting = false;
    }
}

std::string RequestScheduler::disabled_requests() const {
    std::string out;
    for (const auto& req : requests_) {
        if (req.disabled && req.failure_kind == InfoRequest::FAILURE_TEMPORARY) {
            if (!out.empty()) out += ",";
            char buf[8];
            std::snprintf(buf, sizeof(buf), "0x%02X", req.code);
            out += buf;
        }
    }
    return out.empty() ? std::string("none") : out;
}

std::string RequestScheduler::diagnostics(uint32_t now_ms) const {
    std::string out;
    for (const auto& req : this->requests_) {
        if (!out.empty()) out += ' ';
        char buf[48];
        const bool timed_out = req.last_event_timeout;
        if (req.disabled) {
            std::snprintf(buf, sizeof(buf), "0x%02X:off/%lu",
                          req.code, static_cast<unsigned long>(req.timeout_count));
        } else if (req.awaiting) {
            std::snprintf(buf, sizeof(buf), "0x%02X:wait",
                          req.code);
        } else if (timed_out) {
            const unsigned long age_s =
                static_cast<unsigned long>((now_ms - req.last_timeout_time) / 1000U);
            std::snprintf(buf, sizeof(buf), "0x%02X:to%lus/%lu",
                          req.code, age_s, static_cast<unsigned long>(req.timeout_count));
        } else if (req.response_count != 0) {
            const unsigned long age_s =
                static_cast<unsigned long>((now_ms - req.last_response_time) / 1000U);
            std::snprintf(buf, sizeof(buf), "0x%02X:ok%lus/%lu",
                          req.code, age_s, static_cast<unsigned long>(req.timeout_count));
        } else {
            std::snprintf(buf, sizeof(buf), "0x%02X:new",
                          req.code);
        }
        out += buf;
    }
    return out.empty() ? std::string("none") : out;
}

void RequestScheduler::timer_bypass(uint8_t code) {
    for (auto& req : requests_) {
        if (req.code == code) {
            req.last_request_time = 0;
            break;
        }
    }
}

bool RequestScheduler::is_empty() const {
    return requests_.empty();
}

void RequestScheduler::send_request(uint8_t code, CN105Climate* context) {
    // Get context if not provided but callback is available
    if (!context && context_callback_) {
        context = context_callback_();
    }

    for (size_t i = 0; i < requests_.size(); ++i) {
        auto& req = requests_[i];
        if (req.code != code) continue;
        if (req.disabled) { return; }

        // Check canSend if present and if context is available
        if (req.canSend && context) {
            if (!req.canSend(*context)) {
                return;
            }
        }

        const char* tag = req.log_tag ? req.log_tag : LOG_CYCLE_TAG;
        ESP_LOGD(tag, "Sending %s (0x%02X)", req.description, req.code);

        req.awaiting = true;
        req.last_request_time = CUSTOM_MILLIS;

        // Send the packet via callback
        if (send_callback_) {
            send_callback_(req.code);
        }

        // Manage the timeout if configured and if the callback is available
        if (req.soft_timeout_ms > 0 && timeout_callback_) {
            uint8_t code_copy = req.code;
            // set_timeout keeps the name pointer, so pass the stored string, not a temporary
            timeout_callback_(req.timeout_name, req.soft_timeout_ms, [this, code_copy]() {
                // Get context for send_next_after
                CN105Climate* ctx = nullptr;
                if (this->context_callback_) {
                    ctx = this->context_callback_();
                }

                // If the response is still expected, consider it a soft failure and continue
                for (auto& r : this->requests_) {
                    if (r.code == code_copy && r.awaiting) {
                        r.awaiting = false;
                        r.failures++;
                        r.timeout_count++;
                        r.last_timeout_time = CUSTOM_MILLIS;
                        r.last_event_timeout = true;
                        if (ctx != nullptr) {
                            ctx->increment_response_timeouts();
                        }
                        ESP_LOGW(LOG_CYCLE_TAG, "Soft timeout for %s (0x%02X), failures: %d",
                            r.description, r.code, r.failures);
                        if (r.failures >= r.maxFailures) {
                            r.disabled = true;
                            r.failure_kind = InfoRequest::FAILURE_TEMPORARY;
                            ESP_LOGW(LOG_CYCLE_TAG, "%s (0x%02X) temporarily disabled after soft timeouts",
                                r.description, r.code);
                        }
                        this->send_next_after(code_copy, ctx);
                        break;
                    }
                }
                });
        }

        return;
    }
}

void RequestScheduler::mark_response_seen(uint8_t code, CN105Climate* context) {
    // Get context if not provided but callback is available
    if (!context && context_callback_) {
        context = context_callback_();
    }

    for (auto& req : requests_) {
        if (req.code == code) {
            if (!req.awaiting) {
                ESP_LOGD(LOG_CYCLE_TAG, "Ignoring duplicate/unsolicited response <0x%02X>", code);
                return;
            }
            req.awaiting = false;
            req.failures = 0;
            req.last_response_time = CUSTOM_MILLIS;
            req.response_count++;
            req.last_event_timeout = false;
            ESP_LOGD(LOG_CYCLE_TAG, "Received %s <0x%02X>", req.description, req.code);

            // Call the onResponse callback if present and if the context is available
            if (req.onResponse && context) {
                req.onResponse(*context);
            }
            return;
        }
    }
}

void RequestScheduler::send_next_after(uint8_t previous_code, CN105Climate* context) {
    // Get context if not provided but callback is available
    if (!context && context_callback_) {
        context = context_callback_();
    }

    // Find the starting index (by code) then try the next activateable entries in order
    int start = -1;
    for (size_t i = 0; i < requests_.size(); ++i) {
        if (requests_[i].code == previous_code) {
            start = static_cast<int>(i);
            break;
        }
    }
    int idx = (start < 0) ? 0 : start + 1;

    for (; idx < static_cast<int>(requests_.size()); ++idx) {
        auto& req = requests_[idx];
        if (req.disabled) {
            if (req.log_tag) {
                ESP_LOGD(req.log_tag, "Skipping %s (0x%02X): disabled", req.description, req.code);
            }
            continue;
        }

        // Check canSend if present and if context is available
        if (req.canSend && context) {
            if (!req.canSend(*context)) {
                if (req.log_tag) {
                    ESP_LOGD(req.log_tag, "Skipping %s (0x%02X): canSend returned false", req.description, req.code);
                }
                continue;
            }
        }

        if (req.interval_ms > 0 && (CUSTOM_MILLIS - req.last_request_time < req.interval_ms) && req.last_request_time > 0) {
            if (req.log_tag) {
                ESP_LOGD(req.log_tag, "Skipping %s (0x%02X) - interval not elapsed (elapsed: %lu, interval: %" PRIu32 ")",
                    req.description, req.code,
                    (unsigned long)(CUSTOM_MILLIS - req.last_request_time), req.interval_ms);
            }
            continue;
        }

        // Send found request
        send_request(req.code, context);
        return;
    }

    // No more requests → end the cycle
    if (terminate_callback_) {
        terminate_callback_();
    }
}

void RequestScheduler::decode_late_response(uint8_t code, CN105Climate* context) {
    if (!context && context_callback_) {
        context = context_callback_();
    }

    for (auto& req : requests_) {
        if (req.code != code) continue;
        // A late/unsolicited frame is still valid payload data. Decode it via
        // the dedicated handler when present, but never clear `awaiting` or
        // move the cycle. onResponse remains the fallback for codes without
        // watchdog-sensitive decoding.
        auto& handler = req.onLateResponse ? req.onLateResponse : req.onResponse;
        if (handler && context) {
            ESP_LOGD(LOG_CYCLE_TAG, "Decoding late/unsolicited response <0x%02X> (%s)", code, req.description);
            handler(*context);
        } else {
            ESP_LOGD(LOG_CYCLE_TAG, "Ignoring late/unsolicited response <0x%02X>", code);
        }
        return;
    }
}

RequestScheduler::ResponseResult RequestScheduler::process_response(uint8_t code, CN105Climate* context) {
    if (!context && context_callback_) {
        context = context_callback_();
    }

    for (auto& req : requests_) {
        if (req.code != code) continue;

        // Only a response that was actually requested may advance the cycle.
        if (!req.awaiting) {
            decode_late_response(code, context);
            return ResponseResult::LATE;
        }

        mark_response_seen(code, context);
        send_next_after(code, context);
        return ResponseResult::AWAITED;
    }

    return ResponseResult::NONE;
}

void RequestScheduler::loop() {
    // Currently, timeouts are managed via callbacks
    // This method is intended for future management if necessary
    // (for example, to check timeouts manually in the main loop)
}

