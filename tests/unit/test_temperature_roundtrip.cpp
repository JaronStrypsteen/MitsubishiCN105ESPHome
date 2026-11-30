/// test_temperature_roundtrip.cpp — Encoding A setpoint index/wire-byte round trip.
/// Deps: heatpump_profile_protocol.h, cn105_types.h, esphome_stubs.h
///
/// Encoding A stores setpoints in TEMP_MAP (31..16) and writes the matching
/// TEMP byte. The saved setpoint is rounded to whole degrees; the wire byte
/// must use that same rounded index or decode() reports a different setpoint.
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstring>

#include "esphome_stubs.h"
#include "cn105_types.h"
#include "heatpump_profile_protocol.h"

using esphome::cn105::HeatPumpProtocol;

namespace {

int expected_temperature_a_index(float setting) {
    const int rounded = static_cast<int>(std::lround(setting));
    if (rounded < 16) return 16;
    if (rounded > 31) return 31;
    return rounded;
}

/// Build a realistic 0x41 CONTROL packet and encode only the setpoint field.
uint8_t encode_control_a(float setting) {
    uint8_t packet[PACKET_LEN]{};
    std::memcpy(packet, HEADER, HEADER_LEN);

    wantedHeatpumpSettings wanted;
    wanted.temperature = setting;
    const heatpumpSettings current;

    HeatPumpProtocol::encode_control(packet, wanted, current, false, false, false, false);

    // Temperature is a valid field, so its presence bit must be set.
    EXPECT_NE(packet[6] & CONTROL_PACKET_1[2], 0);
    return packet[10];
}

}  // namespace

// ════════════════════════════════════════════════════════════════
// Explicit regression: truncation used to write 22 instead of 23.
// ════════════════════════════════════════════════════════════════

TEST(TemperatureRoundTrip, EncodingA_22_6_RoundsTo23) {
    EXPECT_EQ(HeatPumpProtocol::temperature_a_index(22.6f), 23);
    EXPECT_EQ(HeatPumpProtocol::temperature_a_index(
                  HeatPumpProtocol::calculate_temperature_setting(22.6f, false)),
              23);

    // TEMP_MAP[8] == 23, so 23°C is written as 0x08 on the wire.
    EXPECT_EQ(encode_control_a(22.6f), 0x08);

    const auto decoded = cn105_protocol::lookup_value_opt(
        TEMP_MAP, TEMP, 16, static_cast<uint8_t>(0x08));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, 23);
    EXPECT_EQ(HeatPumpProtocol::temperature_a_index(static_cast<float>(*decoded)), 23);
}

// ════════════════════════════════════════════════════════════════
// Property-style sweep: every 0.1°C step in the supported range.
// ════════════════════════════════════════════════════════════════

TEST(TemperatureRoundTrip, EncodingAIndexAndWireByteAgreeForEveryTenthDegree) {
    for (int step = 0; step <= 150; ++step) {
        const float setting = 16.0f + static_cast<float>(step) * 0.1f;
        const float validated = HeatPumpProtocol::calculate_temperature_setting(setting, false);
        const int index = HeatPumpProtocol::temperature_a_index(validated);
        const int expected = expected_temperature_a_index(setting);

        EXPECT_EQ(index, expected)
            << "setting=" << setting << " validated=" << validated;

        const int map_index = cn105_protocol::lookup_index(TEMP_MAP, 16, expected);
        ASSERT_GE(map_index, 0) << "expected index " << expected << " missing from TEMP_MAP";

        const uint8_t wire_byte = encode_control_a(setting);
        EXPECT_EQ(wire_byte, TEMP[map_index])
            << "setting=" << setting << " expected=" << expected
            << " map_index=" << map_index;

        const auto decoded = cn105_protocol::lookup_value_opt(TEMP_MAP, TEMP, 16, wire_byte);
        ASSERT_TRUE(decoded.has_value()) << "wire byte 0x" << std::hex
                                         << static_cast<int>(wire_byte) << " did not decode";
        EXPECT_EQ(HeatPumpProtocol::temperature_a_index(static_cast<float>(*decoded)), expected)
            << "decode/encode mismatch for setting=" << setting;
    }
}

TEST(TemperatureRoundTrip, TemperatureAIndexClampsOutsideTheValidRange) {
    EXPECT_EQ(HeatPumpProtocol::temperature_a_index(10.0f), 16);
    EXPECT_EQ(HeatPumpProtocol::temperature_a_index(15.6f), 16);
    EXPECT_EQ(HeatPumpProtocol::temperature_a_index(31.0f), 31);
    EXPECT_EQ(HeatPumpProtocol::temperature_a_index(40.0f), 31);
}
