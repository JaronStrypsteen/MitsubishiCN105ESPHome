/// Minimal CN105Climate stand-in for linking request_scheduler.cpp standalone.
/// The production class is far too coupled to ESPHome UART/components to build
/// in the host test suite; the scheduler only needs this diagnostic counter.
#pragma once

namespace esphome {

class CN105Climate {
public:
    int response_timeout_count{0};

    void increment_response_timeouts() { ++this->response_timeout_count; }
};

}  // namespace esphome
