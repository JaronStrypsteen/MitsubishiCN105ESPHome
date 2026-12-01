#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace esphome {

/// Format one rolling raw-capture entry. Keeping this pure makes the wire
/// representation testable without ESPHome/UART dependencies.
inline std::string format_raw_capture_entry(uint32_t now_ms, uint8_t code,
                                            const uint8_t* data, int length) {
    char header[40];
    std::snprintf(header, sizeof(header), "+%lums 0x62 0x%02X:",
                  static_cast<unsigned long>(now_ms), code);
    std::string out(header);
    if (data == nullptr || length <= 0) {
        return out;
    }

    char byte_buf[4];
    out.reserve(out.size() + static_cast<size_t>(length) * 3);
    for (int i = 0; i < length; ++i) {
        std::snprintf(byte_buf, sizeof(byte_buf), "%02X", data[i]);
        out += ' ';
        out += byte_buf;
    }
    return out;
}

}  // namespace esphome
