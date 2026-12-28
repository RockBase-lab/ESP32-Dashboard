#pragma once

#include <stdint.h>

#include <ctime>

// Seconds to sleep when a night pause from bedHour to wakeHour is set (local
// time, no pause when both are the same). A refresh that would fall into the
// pause moves to its end. When a new day begins during the pause, there is one
// more refresh just after midnight, so that the display never shows the wrong
// date in the morning.
inline uint32_t sleepSecondsWithNightPause(uint32_t sleepSeconds, time_t now, int bedHour,
                                           int wakeHour) {
    constexpr time_t kClockIsSet = 1600000000;
    constexpr int kSecondsAfterMidnight = 60;
    const auto validHour = [](int hour) { return hour >= 0 && hour <= 23; };
    if (now < kClockIsSet || bedHour == wakeHour || !validHour(bedHour) || !validHour(wakeHour)) {
        return sleepSeconds;
    }

    const time_t refresh = now + static_cast<time_t>(sleepSeconds);
    struct tm local {};
    localtime_r(&refresh, &local);
    const bool overMidnight = bedHour > wakeHour;
    const bool inPause = overMidnight ? local.tm_hour >= bedHour || local.tm_hour < wakeHour
                                      : local.tm_hour >= bedHour && local.tm_hour < wakeHour;
    if (!inPause) {
        return sleepSeconds;
    }

    // mktime() takes care of daylight saving time.
    const auto localTime = [](struct tm day, int addDays, int hour, int second) {
        day.tm_mday += addDays;
        day.tm_hour = hour;
        day.tm_min = 0;
        day.tm_sec = second;
        day.tm_isdst = -1;
        return mktime(&day);
    };
    const bool beforeMidnight = overMidnight && local.tm_hour >= bedHour;
    time_t next = localTime(local, beforeMidnight ? 1 : 0, wakeHour, 0);
    if (overMidnight || bedHour == 0) {
        const time_t newDay = localTime(local, beforeMidnight ? 1 : 0, 0, kSecondsAfterMidnight);
        if (newDay > now) {
            next = newDay;
        }
    }
    const time_t wait = next - now;
    return wait > 60 ? static_cast<uint32_t>(wait) : 60U;
}
