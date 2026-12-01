/// Minimal ESPHome header for the standalone RequestScheduler test target.
#pragma once

#include <cinttypes>
#include <cstdint>

namespace esphome {

extern uint32_t millis();
void delay(uint32_t ms);

}  // namespace esphome
