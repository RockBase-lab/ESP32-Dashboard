#pragma once

#include <stdint.h>

#include <string>
#include <vector>

struct TimezoneCatalogEntry {
    const char *iana;
    const char *posix;
    int standardOffsetSeconds;
    int daylightOffsetSeconds;
    bool observesDst;
};

const std::vector<TimezoneCatalogEntry> &timezoneCatalog();
std::string canonicalTimezoneId(const std::string &timezoneId);
std::string timezonePosixRule(const std::string &iana);
// POSIX TZ string for the system clock. Falls back to a fixed whole-hour offset
// when the zone is not in the catalog.
std::string systemPosixTimezone(const std::string &iana, int fallbackUtcOffsetHours);
int timezoneOffsetSecondsAtUtc(const std::string &iana, int64_t utcSeconds);
