#pragma once

#include <stdint.h>

// The device always sleeps at least this long, even when it was awake for the
// whole refresh interval.
inline constexpr uint32_t kMinSleepSeconds = 60;

// Seconds to sleep so that the display is refreshed every refreshMinutes. The
// time awake (sync, drawing, config window, page browsing) is part of the
// interval.
inline uint32_t sleepSecondsUntilRefresh(int refreshMinutes, uint32_t awakeMs) {
    const uint32_t intervalSeconds =
        refreshMinutes > 0 ? static_cast<uint32_t>(refreshMinutes) * 60U : 0U;
    const uint32_t awakeSeconds = awakeMs / 1000U;
    if (intervalSeconds < awakeSeconds + kMinSleepSeconds) {
        return kMinSleepSeconds;
    }
    return intervalSeconds - awakeSeconds;
}
