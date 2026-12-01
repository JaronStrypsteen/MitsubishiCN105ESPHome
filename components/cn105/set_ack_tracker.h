#pragma once

#include <cstdint>

namespace esphome {

/// Tracks SET packets awaiting the protocol's 0x61 ACK.
///
/// The ACK carries no packet identifier, so the tracker keeps a small FIFO.
/// When a newer SET is sent, older entries are marked superseded and counted as
/// unacked immediately, but remain in the FIFO so a late ACK for an older SET
/// cannot clear the newest one. ACKs always consume the oldest entry.
class SetAckTracker {
public:
    static constexpr uint8_t MAX_PENDING = 4;

    void reset() { this->count_ = 0; }

    /// Record a newly written SET. Returns how many older entries became
    /// unacked (timed out, superseded, or evicted from the FIFO).
    uint8_t mark_sent(uint32_t now_ms, uint32_t timeout_ms) {
        uint8_t unacked = this->expire(now_ms, timeout_ms);

        // A newer SET supersedes every currently outstanding SET. Count each
        // one once, but keep it queued so its eventual ACK is consumed by the
        // correct FIFO slot instead of acknowledging the newer SET.
        for (uint8_t i = 0; i < this->count_; ++i) {
            if (!this->entries_[i].superseded) {
                this->entries_[i].superseded = true;
                ++unacked;
            }
        }

        if (this->count_ >= MAX_PENDING) {
            if (!this->entries_[0].superseded) {
                ++unacked;
            }
            this->remove_front();
        }

        this->entries_[this->count_].sent_ms = now_ms;
        this->entries_[this->count_].superseded = false;
        ++this->count_;
        return unacked;
    }

    /// Consume the oldest outstanding SET. Returns entries that timed out
    /// while looking for it.
    uint8_t ack_oldest(uint32_t now_ms, uint32_t timeout_ms) {
        uint8_t unacked = this->expire(now_ms, timeout_ms);
        if (this->count_ > 0) {
            this->remove_front();
        }
        return unacked;
    }

    /// Expire entries older than the ACK timeout. Returns how many were
    /// unacked (superseded entries were already counted and are not counted
    /// again).
    uint8_t expire(uint32_t now_ms, uint32_t timeout_ms) {
        uint8_t unacked = 0;
        while (this->count_ > 0 &&
               static_cast<uint32_t>(now_ms - this->entries_[0].sent_ms) > timeout_ms) {
            if (!this->entries_[0].superseded) {
                ++unacked;
            }
            this->remove_front();
        }
        return unacked;
    }

    uint8_t pending() const { return this->count_; }

private:
    struct Entry {
        uint32_t sent_ms;
        bool superseded;
    };

    void remove_front() {
        for (uint8_t i = 1; i < this->count_; ++i) {
            this->entries_[i - 1] = this->entries_[i];
        }
        --this->count_;
        this->entries_[this->count_] = Entry{};
    }

    Entry entries_[MAX_PENDING]{};
    uint8_t count_{0};
};

}  // namespace esphome
