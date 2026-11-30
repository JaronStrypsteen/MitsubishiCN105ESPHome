/// frame_parser.h — Standalone UART frame parser for Mitsubishi CN105 protocol.
/// Deps: cn105_protocol.h (checksum), cn105_types.h (MAX_DATA_BYTES)
///
/// Extracts byte-by-byte frame assembly from CN105Climate into a pure,
/// testable class with no ESPHome dependency.
///
/// Usage:
///   FrameParser parser;
///   while (serial.available()) {
///       parser.feed(serial.read());
///       if (parser.frame_complete()) {
///           process(parser.command(), parser.data(), parser.data_length());
///           parser.reset();
///       }
///   }
#pragma once

#include <cstdint>
#include <cstring>
#include "cn105_protocol.h"
#include "cn105_types.h"

namespace cn105_protocol {

class FrameParser {
public:
    static constexpr uint32_t PARTIAL_FRAME_TIMEOUT_MS = 150;

    FrameParser() { reset(); }

    void set_now(uint32_t now_ms) { current_now_ms_ = now_ms; has_now_ = true; }

    void set_expected_profile(uint8_t id) { expected_profile_ = id; }

    /// Feed one byte from the UART stream.
    /// After each call, check frame_complete() to see if a full frame is ready.
    void feed(uint8_t byte) {
        if (has_now_) last_byte_ms_ = current_now_ms_;

        if (!found_start_) {
            if (byte == 0xFC) {
                if (resync_pending_) {
                    ++resync_count_;
                    resync_pending_ = false;
                }
                found_start_ = true;
                bytes_read_ = 0;
                buffer_[bytes_read_++] = byte;
            }
            // Ignore garbage bytes before 0xFC
            return;
        }

        // Overflow protection
        if (bytes_read_ >= MAX_DATA_BYTES) {
            invalid_frame_ = true;
            resync_pending_ = true;
            reset_state_();
            return;
        }

        buffer_[bytes_read_] = byte;

        // At index 4, we know the data length
        if (bytes_read_ == 4) {
            data_length_ = byte;
            command_ = buffer_[1];

            // Sanity check: declared length must fit in buffer
            // Total frame = 5 (header) + data_length + 1 (checksum)
            if ((data_length_ + 6) > MAX_DATA_BYTES) {
                invalid_frame_ = true;
                resync_pending_ = true;
                reset_state_();
                return;
            }
        }

        // Check if we have a complete frame
        if (data_length_ >= 0 && bytes_read_ == data_length_ + 5) {
            checksum_byte_ = byte;
            frame_complete_ = true;
            if (expected_profile_ != 0 && buffer_[3] != expected_profile_) {
                invalid_frame_ = true;
                resync_pending_ = true;
                reset_state_();
                return;
            }
        } else {
            bytes_read_++;
        }
    }

    /// Returns true and marks sticky partial timeout if a started incomplete
    /// frame has no byte for more than PARTIAL_FRAME_TIMEOUT_MS.
    bool check_timeout(uint32_t now_ms) {
        set_now(now_ms);
        if (!found_start_ || frame_complete_) return false;
        if (!has_now_) return false;
        if ((now_ms - last_byte_ms_) > PARTIAL_FRAME_TIMEOUT_MS) {
            partial_timeout_ = true;
            resync_pending_ = true;
            reset_state_();
            return true;
        }
        return false;
    }

    bool consume_partial_timeout() {
        const bool v = partial_timeout_;
        partial_timeout_ = false;
        return v;
    }

    uint32_t consume_resync_count() {
        const uint32_t v = resync_count_;
        resync_count_ = 0;
        return v;
    }

    /// True when the parser discarded bytes because a frame was malformed.
    /// The flag is sticky until consume_invalid_frame() is called, so a reset()
    /// performed after feed() cannot hide the error from the caller.
    bool consume_invalid_frame() {
        const bool invalid = invalid_frame_;
        invalid_frame_ = false;
        return invalid;
    }

    /// Reset the parser to accept a new frame.
    void reset() {
        reset_state_();
        invalid_frame_ = false;
        partial_timeout_ = false;
        resync_pending_ = false;
    }

    /// True when a complete frame (header + payload + checksum) has been received.
    bool frame_complete() const { return frame_complete_; }

    /// True when the received checksum matches the computed one.
    /// Only valid after frame_complete() returns true.
    bool checksum_valid() const {
        if (!frame_complete_) return false;
        uint8_t computed = checksum(buffer_, data_length_ + 5);
        return computed == checksum_byte_;
    }

    /// The command byte (offset 1 in the frame header).
    uint8_t command() const { return command_; }

    /// The declared data length (offset 4 in the frame header).
    int data_length() const { return data_length_ < 0 ? 0 : data_length_; }

    /// Pointer to the payload data (starts at offset 5 in the buffer).
    /// Only valid after frame_complete() returns true.
    const uint8_t* data() const { return &buffer_[5]; }

    /// Pointer to the full raw frame buffer (header + payload + received checksum).
    const uint8_t* raw() const { return buffer_; }

    /// Received checksum byte, only valid after frame_complete().
    uint8_t received_checksum() const { return checksum_byte_; }

    /// Checksum computed from the received header/payload, only valid after frame_complete().
    uint8_t expected_checksum() const {
        if (!frame_complete_) return 0;
        return checksum(buffer_, data_length_ + 5);
    }

    /// Total frame size including header, payload, and checksum.
    int frame_size() const {
        if (!frame_complete_) return 0;
        return data_length_ + 6; // 5 header + data + 1 checksum
    }

private:
    void reset_state_() {
        found_start_ = false;
        frame_complete_ = false;
        bytes_read_ = 0;
        data_length_ = -1;
        command_ = 0;
        checksum_byte_ = 0;
    }

    uint8_t buffer_[MAX_DATA_BYTES]{};
    bool found_start_ = false;
    bool frame_complete_ = false;
    int bytes_read_ = 0;
    int data_length_ = -1;
    uint8_t command_ = 0;
    uint8_t checksum_byte_ = 0;
    bool invalid_frame_ = false;

    uint32_t current_now_ms_ = 0;
    uint32_t last_byte_ms_ = 0;
    bool has_now_ = false;
    bool partial_timeout_ = false;
    uint32_t resync_count_ = 0;
    bool resync_pending_ = false;
    uint8_t expected_profile_ = 0;
};

} // namespace cn105_protocol
