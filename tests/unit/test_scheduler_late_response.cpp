/// test_scheduler_late_response.cpp — Awaited frames advance the cycle; late
/// or unsolicited frames only decode their payload. This links the production
/// request_scheduler.cpp against minimal CN105Climate/ESPHome stubs.
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "mocks/scheduler/cn105.h"
#include "request_scheduler.h"

namespace esphome {

uint32_t fake_now_ms = 0;

uint32_t millis() { return fake_now_ms; }
void delay(uint32_t ms) { fake_now_ms += ms; }

}  // namespace esphome

namespace {

using namespace esphome;

struct SchedulerHarness {
    CN105Climate climate;
    std::vector<uint8_t> sent;
    int terminations{0};
    RequestScheduler scheduler;
    InfoRequest status{"status", "Status", 0x06};
    InfoRequest next{"next", "Next", 0x09};

    SchedulerHarness()
        : scheduler(
              [this](uint8_t code) { this->sent.push_back(code); },
              nullptr,
              [this]() { ++this->terminations; },
              [this]() { return &this->climate; }) {
    // Registration is deferred to each test so `awaiting` flags are copied into
    // the scheduler's own request vector.
    }
};

}  // namespace

TEST(SchedulerLateResponse, AwaitedResponseRunsHandlerAndAdvancesCycle) {
    SchedulerHarness h;
    h.status.awaiting = true;

    int awaited_calls = 0;
    int late_calls = 0;
    h.status.onResponse = [&](CN105Climate&) { ++awaited_calls; };
    h.status.onLateResponse = [&](CN105Climate&) { ++late_calls; };

    h.scheduler.register_request(h.status);
    h.scheduler.register_request(h.next);

    const auto result = h.scheduler.process_response(0x06, &h.climate);

    EXPECT_EQ(result, RequestScheduler::ResponseResult::AWAITED);
    EXPECT_EQ(awaited_calls, 1);
    EXPECT_EQ(late_calls, 0);
    ASSERT_EQ(h.sent.size(), 1u);
    EXPECT_EQ(h.sent[0], 0x09);
}

TEST(SchedulerLateResponse, LateResponseUsesLateHandlerWithoutAdvancingCycle) {
    SchedulerHarness h;
    h.status.awaiting = false;
    h.next.awaiting = true;

    int awaited_calls = 0;
    int late_calls = 0;
    h.status.onResponse = [&](CN105Climate&) { ++awaited_calls; };
    h.status.onLateResponse = [&](CN105Climate&) { ++late_calls; };

    h.scheduler.register_request(h.status);
    h.scheduler.register_request(h.next);

    const auto result = h.scheduler.process_response(0x06, &h.climate);

    EXPECT_EQ(result, RequestScheduler::ResponseResult::LATE);
    EXPECT_EQ(late_calls, 1);
    EXPECT_EQ(awaited_calls, 0);
    EXPECT_FALSE(h.status.awaiting);
    EXPECT_TRUE(h.next.awaiting);
    EXPECT_TRUE(h.sent.empty());
    EXPECT_EQ(h.terminations, 0);
}

TEST(SchedulerLateResponse, FallsBackToOnResponseWhenLateHandlerIsMissing) {
    SchedulerHarness h;
    h.status.awaiting = false;

    int awaited_calls = 0;
    h.status.onResponse = [&](CN105Climate&) { ++awaited_calls; };

    h.scheduler.register_request(h.status);
    h.scheduler.register_request(h.next);

    const auto result = h.scheduler.process_response(0x06, &h.climate);

    EXPECT_EQ(result, RequestScheduler::ResponseResult::LATE);
    EXPECT_EQ(awaited_calls, 1);
    EXPECT_FALSE(h.status.awaiting);
    EXPECT_TRUE(h.sent.empty());
}

TEST(SchedulerLateResponse, UnknownResponseCodeIsIgnored) {
    SchedulerHarness h;

    h.scheduler.register_request(h.status);
    h.scheduler.register_request(h.next);

    EXPECT_EQ(h.scheduler.process_response(0x99, &h.climate),
              RequestScheduler::ResponseResult::NONE);
    EXPECT_TRUE(h.sent.empty());
}

TEST(SchedulerLateResponse, DiagnosticsReportAwaitedResponseAndNextWait) {
    SchedulerHarness h;
    h.status.awaiting = true;
    h.scheduler.register_request(h.status);
    h.scheduler.register_request(h.next);

    const auto result = h.scheduler.process_response(0x06, &h.climate);
    ASSERT_EQ(result, RequestScheduler::ResponseResult::AWAITED);

    const std::string diag = h.scheduler.diagnostics(2000);
    EXPECT_NE(diag.find("0x06:ok"), std::string::npos) << diag;
    EXPECT_NE(diag.find("0x09:wait"), std::string::npos) << diag;
}

TEST(SchedulerLateResponse, ResetCycleClearsAwaitingFlags) {
    SchedulerHarness h;
    h.status.awaiting = true;
    h.scheduler.register_request(h.status);
    h.scheduler.register_request(h.next);

    EXPECT_NE(h.scheduler.diagnostics(1000).find("0x06:wait"), std::string::npos);
    h.scheduler.reset_cycle();
    const std::string diag = h.scheduler.diagnostics(1000);
    EXPECT_EQ(diag.find("0x06:wait"), std::string::npos) << diag;
    EXPECT_NE(diag.find("0x06:new"), std::string::npos) << diag;
}
