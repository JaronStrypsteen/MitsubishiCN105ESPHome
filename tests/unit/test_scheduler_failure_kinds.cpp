/// test_scheduler_failure_kinds.cpp — Standalone InfoRequest failure-kind checks.
/// Deps: info_request.h (header only; request_scheduler.cpp is not linked).
#include <gtest/gtest.h>

#include <cstdint>

#include "info_request.h"

namespace {

esphome::InfoRequest make_request() {
    return esphome::InfoRequest("0x02", "Settings", 0x02);
}

}  // namespace

TEST(SchedulerFailureKinds, NewRequestHasNoFailureKind) {
    const esphome::InfoRequest request = make_request();
    EXPECT_EQ(request.failure_kind, esphome::InfoRequest::FAILURE_NONE);
    EXPECT_EQ(request.failure_kind, 0u);
    EXPECT_EQ(request.failures, 0u);
}

TEST(SchedulerFailureKinds, ConstantsMatchTheDocumentedValues) {
    EXPECT_EQ(esphome::InfoRequest::FAILURE_NONE, 0u);
    EXPECT_EQ(esphome::InfoRequest::FAILURE_TEMPORARY, 1u);
    EXPECT_EQ(esphome::InfoRequest::FAILURE_PERMANENT, 2u);
}

TEST(SchedulerFailureKinds, FailureKindRoundTrips) {
    esphome::InfoRequest request = make_request();

    request.failure_kind = esphome::InfoRequest::FAILURE_TEMPORARY;
    EXPECT_EQ(request.failure_kind, 1u);
    EXPECT_EQ(request.failure_kind, esphome::InfoRequest::FAILURE_TEMPORARY);

    request.failure_kind = esphome::InfoRequest::FAILURE_PERMANENT;
    EXPECT_EQ(request.failure_kind, 2u);
    EXPECT_EQ(request.failure_kind, esphome::InfoRequest::FAILURE_PERMANENT);

    request.failure_kind = esphome::InfoRequest::FAILURE_NONE;
    EXPECT_EQ(request.failure_kind, 0u);
    EXPECT_EQ(request.failure_kind, esphome::InfoRequest::FAILURE_NONE);
}
