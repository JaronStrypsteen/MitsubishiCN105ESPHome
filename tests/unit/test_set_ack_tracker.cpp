/// test_set_ack_tracker.cpp — Pure FIFO checks for SET/ACK tracking.
#include <gtest/gtest.h>

#include "set_ack_tracker.h"

using esphome::SetAckTracker;

TEST(SetAckTracker, SingleSetIsAcknowledged) {
    SetAckTracker tracker;
    EXPECT_EQ(tracker.mark_sent(1000, 3000), 0u);
    EXPECT_EQ(tracker.pending(), 1u);
    EXPECT_EQ(tracker.ack_oldest(1100, 3000), 0u);
    EXPECT_EQ(tracker.pending(), 0u);
}

TEST(SetAckTracker, LateAckForSupersededSetDoesNotClearNewSet) {
    SetAckTracker tracker;
    EXPECT_EQ(tracker.mark_sent(1000, 3000), 0u);
    EXPECT_EQ(tracker.mark_sent(1200, 3000), 1u);  // first SET superseded
    EXPECT_EQ(tracker.pending(), 2u);

    // ACK consumes the old (already counted) entry, leaving the new SET.
    EXPECT_EQ(tracker.ack_oldest(1300, 3000), 0u);
    EXPECT_EQ(tracker.pending(), 1u);

    EXPECT_EQ(tracker.ack_oldest(1400, 3000), 0u);
    EXPECT_EQ(tracker.pending(), 0u);
}

TEST(SetAckTracker, TimeoutExpiresOnlyUncountedEntries) {
    SetAckTracker tracker;
    EXPECT_EQ(tracker.mark_sent(1000, 3000), 0u);
    EXPECT_EQ(tracker.expire(4000, 3000), 0u);  // exactly at timeout is not expired
    EXPECT_EQ(tracker.expire(4001, 3000), 1u);
    EXPECT_EQ(tracker.pending(), 0u);
}

TEST(SetAckTracker, SupersededEntryIsNotCountedTwiceOnTimeout) {
    SetAckTracker tracker;
    EXPECT_EQ(tracker.mark_sent(1000, 3000), 0u);
    EXPECT_EQ(tracker.mark_sent(1100, 3000), 1u);  // old entry counted as superseded
    EXPECT_EQ(tracker.expire(5000, 3000), 1u);     // only the newest is newly unacked
}

TEST(SetAckTracker, FifoEvictionCountsUncountedEntry) {
    SetAckTracker tracker;
    for (uint8_t i = 0; i < SetAckTracker::MAX_PENDING; ++i) {
        EXPECT_EQ(tracker.mark_sent(1000 + i, 10000), i == 0 ? 0u : 1u);
    }
    EXPECT_EQ(tracker.pending(), SetAckTracker::MAX_PENDING);
    EXPECT_EQ(tracker.mark_sent(1100, 10000), 1u);  // newest was uncounted
    EXPECT_EQ(tracker.pending(), SetAckTracker::MAX_PENDING);
}

TEST(SetAckTracker, RolloverSafeTimeout) {
    SetAckTracker tracker;
    EXPECT_EQ(tracker.mark_sent(0xFFFFFF00U, 100), 0u);
    EXPECT_EQ(tracker.expire(0x00000010U, 100), 1u);
}
