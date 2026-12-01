/// test_persisted_preset_state.cpp — Flash POD guards for opt-in BOOST/AWAY
/// persistence. The POD is version-tagged because ESPHome enum values drift.
#include <gtest/gtest.h>

#include "persisted_preset_state.h"

using esphome::PersistedPresetState;

TEST(PersistedPresetStateTest, VersionGuardRejectsSnapshotsFromOtherBuilds) {
    PersistedPresetState snapshot{};
    snapshot.esphome_version_code = 20251100;

    EXPECT_TRUE(snapshot.is_valid(20251100));
    EXPECT_FALSE(snapshot.is_valid(20261100));
}

TEST(PersistedPresetStateTest, InvalidMagicNeverRestores) {
    PersistedPresetState snapshot{};
    snapshot.magic = 0;
    snapshot.esphome_version_code = 20251100;

    EXPECT_FALSE(snapshot.is_valid(20251100));
}

TEST(PersistedPresetStateTest, CustomFanNameRoundTripsWithoutOverflow) {
    PersistedPresetState snapshot{};
    const std::string long_name(100, 'X');

    snapshot.set_custom_fan(long_name);

    EXPECT_EQ(snapshot.get_custom_fan().size(), PersistedPresetState::FAN_NAME_LEN - 1);
    EXPECT_EQ(snapshot.custom_fan[PersistedPresetState::FAN_NAME_LEN - 1], '\0');
}

TEST(PersistedPresetStateTest, ClearingCustomFanRemovesStaleBytes) {
    PersistedPresetState snapshot{};
    snapshot.set_custom_fan("FULL");
    snapshot.set_custom_fan("");

    EXPECT_TRUE(snapshot.get_custom_fan().empty());
    EXPECT_EQ(snapshot.custom_fan[0], '\0');
}
