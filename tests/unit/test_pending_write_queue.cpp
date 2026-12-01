/// test_pending_write_queue.cpp — Pure helper checks for the bounded deferred
/// write queue used during reconnects. No ESPHome dependencies.
#include <gtest/gtest.h>

#include <array>

#include "pending_write_queue.h"

using namespace esphome;

namespace {

PendingWrite make_entry(PendingWriteKind kind, uint32_t generation = 0) {
    PendingWrite entry{};
    entry.kind = kind;
    entry.generation = generation;
    entry.length = 2;
    entry.bytes[0] = 0xFC;
    entry.bytes[1] = 0x41;
    return entry;
}

}  // namespace

TEST(PendingWriteQueue, SettingsOutrankRunStatesAndRemoteTemperature) {
    EXPECT_GT(pending_write_priority(PendingWriteKind::SETTINGS),
              pending_write_priority(PendingWriteKind::RUN_STATES));
    EXPECT_GT(pending_write_priority(PendingWriteKind::RUN_STATES),
              pending_write_priority(PendingWriteKind::REMOTE_TEMP));
    EXPECT_GT(pending_write_priority(PendingWriteKind::REMOTE_TEMP),
              pending_write_priority(PendingWriteKind::GENERAL));
}

TEST(PendingWriteQueue, SelectsHighestPriorityWritableEntry) {
    std::array<PendingWrite, 3> entries{
        make_entry(PendingWriteKind::GENERAL),
        make_entry(PendingWriteKind::SETTINGS),
        make_entry(PendingWriteKind::RUN_STATES),
    };

    EXPECT_EQ(pending_write_select_writable(entries.data(), 3, true, true), 1);
    EXPECT_EQ(pending_write_select_writable(entries.data(), 3, true, false), -1);
    EXPECT_EQ(pending_write_select_writable(entries.data(), 3, false, true), -1);
}

TEST(PendingWriteQueue, NonActiveEntryIsWritableWhileDisconnected) {
    auto entry = make_entry(PendingWriteKind::GENERAL);
    entry.check_is_active = false;

    EXPECT_EQ(pending_write_select_writable(&entry, 1, true, false), 0);
}

TEST(PendingWriteQueue, DuplicateRequiresMatchingGeneration) {
    const uint8_t packet[2] = {0xFC, 0x41};
    const auto queued = make_entry(PendingWriteKind::SETTINGS, 7);

    EXPECT_TRUE(pending_write_is_duplicate(queued, PendingWriteKind::SETTINGS, 7,
                                           packet, 2, true, 0.0f));
    EXPECT_FALSE(pending_write_is_duplicate(queued, PendingWriteKind::SETTINGS, 8,
                                            packet, 2, true, 0.0f));
}

TEST(PendingWriteQueue, NewestGenerationCoalescesOlderWantedWrites) {
    const auto older = make_entry(PendingWriteKind::SETTINGS, 4);

    EXPECT_TRUE(pending_write_should_coalesce(older, PendingWriteKind::SETTINGS, 5));
    EXPECT_FALSE(pending_write_should_coalesce(older, PendingWriteKind::SETTINGS, 4));
}

TEST(PendingWriteQueue, RemoteTemperatureRefreshesCoalesceUnconditionally) {
    const auto queued = make_entry(PendingWriteKind::REMOTE_TEMP);

    EXPECT_TRUE(pending_write_should_coalesce(queued, PendingWriteKind::REMOTE_TEMP, 0));
}
