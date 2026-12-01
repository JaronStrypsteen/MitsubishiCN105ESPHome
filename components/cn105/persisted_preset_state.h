#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace esphome {

    /// Flash-safe snapshot used by supports.restore_presets.
    ///
    /// ESPHome enum numeric values are stable within one ESPHome release but
    /// have changed across releases, so the snapshot carries the compile-time
    /// version code and is discarded when firmware is rebuilt with a different
    /// version. Custom fan modes are stored as fixed-size strings.
    struct PersistedPresetState {
        static constexpr uint8_t MAGIC = 0xA5;
        static constexpr size_t FAN_NAME_LEN = 24;

        uint8_t magic{MAGIC};
        uint32_t esphome_version_code{0};
        uint8_t preset{0};
        uint8_t mode{0};
        uint8_t fan_mode{255};
        char custom_fan[FAN_NAME_LEN]{};
        float target{0.0f};
        float target_low{0.0f};
        float target_high{0.0f};
        uint32_t duration_ms{0};
        uint8_t boost_active{0};
        uint8_t away_active{0};

        bool is_valid(uint32_t expected_version) const {
            return magic == MAGIC && esphome_version_code == expected_version;
        }

        void set_custom_fan(const std::string& value) {
            std::memset(this->custom_fan, 0, sizeof(this->custom_fan));
            if (!value.empty()) {
                std::strncpy(this->custom_fan, value.c_str(), sizeof(this->custom_fan) - 1);
            }
        }

        std::string get_custom_fan() const { return std::string(this->custom_fan); }
    };

}  // namespace esphome
