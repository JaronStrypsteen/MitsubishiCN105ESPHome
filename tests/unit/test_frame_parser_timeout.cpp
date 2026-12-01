/// test_frame_parser_timeout.cpp — Timeout, resync and profile checks for FrameParser.
/// Deps: frame_parser.h, cn105_protocol.h
///
/// Uses the same real CN105 frames as test_frame_parser.cpp so the recovery
/// checks exercise the byte-by-byte parser exactly as the UART loop does.
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>

#include "frame_parser.h"

using namespace cn105_protocol;

namespace {

// Real CONNECT response (ACK) from a 0x30 profile unit.
constexpr uint8_t CONNECT_ACK[] = {0xFC, 0x7A, 0x01, 0x30, 0x01, 0x00, 0x54};

// Same frame shape with profile byte changed to 0x31, checksum recomputed so
// only the profile validation can reject it.
constexpr uint8_t OTHER_PROFILE_ACK[] = {0xFC, 0x7A, 0x01, 0x31, 0x01, 0x00, 0x53};

void feed_all(FrameParser& parser, const uint8_t* frame, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        parser.feed(frame[i]);
    }
}

template<size_t N>
void feed_all(FrameParser& parser, const uint8_t (&frame)[N]) {
    feed_all(parser, frame, N);
}

/// Start a header, then stop feeding bytes to simulate a stalled frame.
void start_partial_frame(FrameParser& parser, uint32_t now_ms) {
    parser.set_now(now_ms);
    parser.feed(0xFC);
    parser.feed(0x62);
    parser.feed(0x01);
}

}  // namespace

// ════════════════════════════════════════════════════════════════
// (a) Sticky partial-frame timeout
// ════════════════════════════════════════════════════════════════

TEST(FrameParserTimeout, PartialFrameTimesOutOnlyAfterMoreThan150Ms) {
    FrameParser at_limit;
    start_partial_frame(at_limit, 1000);
    const uint32_t limit_now = 1000 + FrameParser::PARTIAL_FRAME_TIMEOUT_MS;
    at_limit.set_now(limit_now);
    EXPECT_FALSE(at_limit.check_timeout(limit_now));
    EXPECT_FALSE(at_limit.consume_partial_timeout());

    FrameParser past_limit;
    start_partial_frame(past_limit, 1000);
    const uint32_t timeout_now = limit_now + 1;
    past_limit.set_now(timeout_now);
    EXPECT_TRUE(past_limit.check_timeout(timeout_now));

    // The timeout flag is sticky until consumed, and consuming clears it.
    EXPECT_TRUE(past_limit.consume_partial_timeout());
    EXPECT_FALSE(past_limit.consume_partial_timeout());
}

TEST(FrameParserTimeout, NoPartialTimeoutForAStalledCompleteFrame) {
    FrameParser parser;
    parser.set_now(1000);
    feed_all(parser, CONNECT_ACK);
    ASSERT_TRUE(parser.frame_complete());

    parser.set_now(1000 + FrameParser::PARTIAL_FRAME_TIMEOUT_MS + 1000);
    EXPECT_FALSE(parser.check_timeout(1000 + FrameParser::PARTIAL_FRAME_TIMEOUT_MS + 1000));
    EXPECT_FALSE(parser.consume_partial_timeout());
}

// ════════════════════════════════════════════════════════════════
// (b) Recovery: a valid frame parses after the timed-out partial frame
// ════════════════════════════════════════════════════════════════

TEST(FrameParserTimeout, ValidFrameParsesAfterTimedOutPartialFrame) {
    FrameParser parser;
    start_partial_frame(parser, 1000);

    const uint32_t timeout_now = 1000 + FrameParser::PARTIAL_FRAME_TIMEOUT_MS + 1;
    parser.set_now(timeout_now);
    ASSERT_TRUE(parser.check_timeout(timeout_now));
    EXPECT_TRUE(parser.consume_partial_timeout());

    // Fresh frame from the real capture; no explicit reset() should be needed.
    parser.set_now(2000);
    feed_all(parser, CONNECT_ACK);
    EXPECT_TRUE(parser.frame_complete());
    EXPECT_TRUE(parser.checksum_valid());
    EXPECT_EQ(parser.command(), 0x7A);
    EXPECT_EQ(parser.data_length(), 1);
    EXPECT_EQ(parser.data()[0], 0x00);
}

// ════════════════════════════════════════════════════════════════
// (c) Embedded 0xFC resync after an impossible declared length
// ════════════════════════════════════════════════════════════════

TEST(FrameParserTimeout, ResyncCountedAfterImpossibleLengthByte) {
    FrameParser parser;
    parser.set_now(0);

    // 0xFC 62 01 30 FF: header declares 255 payload bytes, which cannot fit.
    const uint8_t malformed[] = {0xFC, 0x62, 0x01, 0x30, 0xFF};
    feed_all(parser, malformed);
    EXPECT_FALSE(parser.frame_complete());

    // The next 0xFC must restart framing and be counted exactly once.
    feed_all(parser, CONNECT_ACK);
    EXPECT_TRUE(parser.frame_complete());
    EXPECT_TRUE(parser.checksum_valid());
    EXPECT_EQ(parser.command(), 0x7A);

    EXPECT_EQ(parser.consume_resync_count(), 1u);
    EXPECT_EQ(parser.consume_resync_count(), 0u);
}

// ════════════════════════════════════════════════════════════════
// (d)/(e) Expected-profile validation
// ════════════════════════════════════════════════════════════════

TEST(FrameParserTimeout, ExpectedProfileAcceptsMatchingFrame) {
    FrameParser parser;
    parser.set_expected_profile(0x30);
    parser.set_now(0);

    feed_all(parser, CONNECT_ACK);
    EXPECT_TRUE(parser.frame_complete());
    EXPECT_TRUE(parser.checksum_valid());
    EXPECT_EQ(parser.raw()[3], 0x30);
    EXPECT_FALSE(parser.consume_invalid_frame());
}

TEST(FrameParserTimeout, ExpectedProfileRejectsDifferentProfile) {
    FrameParser parser;
    parser.set_expected_profile(0x30);
    parser.set_now(0);

    feed_all(parser, OTHER_PROFILE_ACK);
    EXPECT_FALSE(parser.frame_complete());
    EXPECT_TRUE(parser.consume_invalid_frame());
}

TEST(FrameParserTimeout, ZeroExpectedProfileKeepsValidationDisabled) {
    FrameParser parser;
    parser.set_expected_profile(0);
    parser.set_now(0);

    feed_all(parser, OTHER_PROFILE_ACK);
    EXPECT_TRUE(parser.frame_complete());
    EXPECT_TRUE(parser.checksum_valid());
    EXPECT_EQ(parser.raw()[3], 0x31);
}

// ════════════════════════════════════════════════════════════════
// (f) Per-byte timestamps: a gap in the middle of a frame must count
// ════════════════════════════════════════════════════════════════

TEST(FrameParserTimeout, TimeoutUsesLastReceivedByteNotLoopStartTime) {
    FrameParser parser;
    parser.set_now(1000);
    parser.feed(0xFC);

    // The second byte arrives 200 ms later, so the partial-frame clock starts
    // at 1200 rather than at the 1000 ms loop-entry timestamp.
    parser.set_now(1200);
    parser.feed(0x62);

    EXPECT_FALSE(parser.check_timeout(1300));
    EXPECT_TRUE(parser.check_timeout(1400));
}
