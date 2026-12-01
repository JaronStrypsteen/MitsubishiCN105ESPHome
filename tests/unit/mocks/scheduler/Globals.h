/// Minimal Globals.h stand-in for the standalone RequestScheduler test target.
#pragma once

#include <cstdint>
#include <esphome.h>

#define CUSTOM_MILLIS esphome::millis()

#ifndef LOG_CYCLE_TAG
#define LOG_CYCLE_TAG "scheduler"
#endif

#ifndef ESP_LOGD
#define ESP_LOGD(tag, fmt, ...) ((void) 0)
#endif
#ifndef ESP_LOGI
#define ESP_LOGI(tag, fmt, ...) ((void) 0)
#endif
#ifndef ESP_LOGW
#define ESP_LOGW(tag, fmt, ...) ((void) 0)
#endif
#ifndef ESP_LOGE
#define ESP_LOGE(tag, fmt, ...) ((void) 0)
#endif
