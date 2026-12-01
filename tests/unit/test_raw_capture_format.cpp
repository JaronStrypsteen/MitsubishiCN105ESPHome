/// test_raw_capture_format.cpp — Stable rolling raw-capture line format.
#include <gtest/gtest.h>

#include <cstdint>

#include "raw_capture_format.h"

using esphome::format_raw_capture_entry;

TEST(RawCaptureFormat, IncludesTimestampCodeAndPayload) {
    const uint8_t payload[] = {0x02, 0xAB, 0x00};
    EXPECT_EQ(format_raw_capture_entry(1234, 0x02, payload, 3),
              "+1234ms 0x62 0x02: 02 AB 00");
}

TEST(RawCaptureFormat, HandlesEmptyPayload) {
    EXPECT_EQ(format_raw_capture_entry(0, 0x06, nullptr, 0),
              "+0ms 0x62 0x06:");
}
