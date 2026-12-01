#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <cstdio>

namespace esphome {

    class CN105Climate; // forward declaration

    struct InfoRequest {
        static constexpr uint8_t FAILURE_NONE = 0;
        static constexpr uint8_t FAILURE_TEMPORARY = 1;
        static constexpr uint8_t FAILURE_PERMANENT = 2;

        const char* id;
        const char* description;
        uint8_t code;                 // e.g. 0x02, 0x03, 0x06, 0x09, 0x42
        uint8_t maxFailures;          // disable after this many soft failures
        uint8_t failures;             // current failure count
        uint8_t failure_kind;         // FAILURE_NONE/TEMPORARY/PERMANENT
        bool disabled;                // disabled when not supported or temporarily failing
        bool awaiting;                // awaiting a matching response
        uint32_t soft_timeout_ms;     // optional: skip forward on timeout without blocking cycle
        uint32_t interval_ms;         // Minimum time between requests for this specific code
        uint32_t last_request_time;   // Last time this request was sent (millis)
        uint32_t last_response_time{ 0 };  // Last awaited response (millis)
        uint32_t last_timeout_time{ 0 };   // Last soft/cycle timeout (millis)
        uint32_t response_count{ 0 };
        uint32_t timeout_count{ 0 };
        bool last_event_timeout{ false };
        std::string timeout_name;     // unique scheduler name for soft-timeout
        const char* log_tag;          // Custom log tag (optional), defaults to LOG_CYCLE_TAG logic

        // Optional condition to decide whether this request should be sent in this device/config
        std::function<bool(const CN105Climate&)> canSend;

        // Optional response handler invoked when the awaited response (code) is received
        std::function<void(CN105Climate&)> onResponse;

        // Optional handler for late/unsolicited frames with the same code.
        // It decodes payload data but must not advance the cycle or refresh
        // connection watchdogs. Falls back to onResponse when unset.
        std::function<void(CN105Climate&)> onLateResponse;

        InfoRequest(
            const char* id,
            const char* description,
            uint8_t code,
            uint8_t maxFailures = 3,
            uint32_t soft_timeout_ms = 0,
            uint32_t interval_ms = 0,
            const char* log_tag = nullptr
        ) : id(id), description(description), code(code), maxFailures(maxFailures), failures(0), failure_kind(FAILURE_NONE), disabled(false), awaiting(false), soft_timeout_ms(soft_timeout_ms), interval_ms(interval_ms), last_request_time(0), timeout_name(""), log_tag(log_tag), canSend(nullptr), onResponse(nullptr), onLateResponse(nullptr) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "info_timeout_0x%02X", code);
            timeout_name = buf;
        }
    };
}


