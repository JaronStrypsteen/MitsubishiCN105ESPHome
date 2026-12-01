#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "cn105_types.h"

namespace esphome {

    // Deferred writes keep their completion action, so a queued SET can still
    // publish optimistic state and clear its pending flags after it succeeds.
    enum class PendingWriteKind : uint8_t {
        GENERAL,
        SETTINGS,
        RUN_STATES,
        REMOTE_TEMP,
    };

    struct PendingWrite {
        uint8_t bytes[PACKET_LEN]{};
        uint8_t length = 0;
        bool check_is_active = true;
        PendingWriteKind kind = PendingWriteKind::GENERAL;
        float value = 0.0f;  // remote temperature payload, when applicable
        uint32_t generation = 0;  // wantedSettings/wantedRunStates change token
        uint32_t created_ms = 0;  // bounded lifetime: no indefinite blind retry
    };

    static constexpr uint8_t MAX_PENDING_WRITES = 4;
    static constexpr uint32_t PENDING_WRITE_TTL_MS = 5000;
    static constexpr uint32_t PENDING_WRITE_RETRY_MS = 1000;

    /// Higher numbers are sent first. Settings and run-states outlive
    /// remote-temperature refreshes and one-shot auxiliary packets.
    inline uint8_t pending_write_priority(PendingWriteKind kind) {
        switch (kind) {
        case PendingWriteKind::SETTINGS:
            return 3;
        case PendingWriteKind::RUN_STATES:
            return 2;
        case PendingWriteKind::REMOTE_TEMP:
            return 1;
        case PendingWriteKind::GENERAL:
        default:
            return 0;
        }
    }

    inline bool pending_write_is_duplicate(const PendingWrite& queued,
                                           PendingWriteKind kind,
                                           uint32_t generation,
                                           const uint8_t* packet,
                                           int length,
                                           bool check_is_active,
                                           float value) {
        return queued.kind == kind &&
               queued.generation == generation &&
               queued.length == length &&
               queued.check_is_active == check_is_active &&
               std::fabs(queued.value - value) < 0.001f &&
               std::memcmp(queued.bytes, packet, static_cast<size_t>(length)) == 0;
    }

    /// Newest generation wins for settings/run-states; remote-temperature
    /// refreshes coalesce unconditionally (the latest sample is the only useful one).
    inline bool pending_write_should_coalesce(const PendingWrite& queued,
                                              PendingWriteKind kind,
                                              uint32_t generation) {
        if (queued.kind != kind) {
            return false;
        }
        switch (kind) {
        case PendingWriteKind::SETTINGS:
        case PendingWriteKind::RUN_STATES:
            return queued.generation != generation;
        case PendingWriteKind::REMOTE_TEMP:
            return true;
        case PendingWriteKind::GENERAL:
        default:
            return false;
        }
    }

    /// Pick the highest-priority writable entry. -1 means nothing can be sent now.
    inline int pending_write_select_writable(const PendingWrite* entries,
                                             uint8_t count,
                                             bool uart_ready,
                                             bool hp_active) {
        int best_idx = -1;
        uint8_t best_prio = 0;
        for (uint8_t i = 0; i < count; ++i) {
            const PendingWrite& entry = entries[i];
            if (!uart_ready || (entry.check_is_active && !hp_active)) {
                continue;
            }
            const uint8_t prio = pending_write_priority(entry.kind);
            if (best_idx < 0 || prio > best_prio) {
                best_idx = i;
                best_prio = prio;
            }
        }
        return best_idx;
    }

}  // namespace esphome
