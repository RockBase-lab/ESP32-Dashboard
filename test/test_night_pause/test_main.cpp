#include <unity.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "app/scheduler/night_pause.h"

namespace {
time_t at(int month, int day, int hour, int minute, int second = 0) {
    struct tm local {};
    local.tm_year = 2027 - 1900;
    local.tm_mon = month - 1;
    local.tm_mday = day;
    local.tm_hour = hour;
    local.tm_min = minute;
    local.tm_sec = second;
    local.tm_isdst = -1;
    return mktime(&local);
}

// Local time of the next refresh, planned after 30 minutes.
std::string next(time_t now, int bedHour, int wakeHour, uint32_t planned = 1800) {
    const time_t refresh =
        now + static_cast<time_t>(sleepSecondsWithNightPause(planned, now, bedHour, wakeHour));
    struct tm local {};
    localtime_r(&refresh, &local);
    char text[24];
    std::strftime(text, sizeof(text), "%d %H:%M", &local);
    return text;
}
}  // namespace

void test_no_pause_by_day_or_when_switched_off() {
    TEST_ASSERT_EQUAL_STRING("15 12:30", next(at(1, 15, 12, 0), 23, 7).c_str());
    TEST_ASSERT_EQUAL_STRING("15 22:59", next(at(1, 15, 22, 29), 23, 7).c_str());
    TEST_ASSERT_EQUAL_STRING("15 07:00", next(at(1, 15, 6, 30), 23, 7).c_str());
    TEST_ASSERT_EQUAL_STRING("15 03:30", next(at(1, 15, 3, 0), 0, 0).c_str());
    TEST_ASSERT_EQUAL_STRING("15 03:30", next(at(1, 15, 3, 0), 7, 7).c_str());
    TEST_ASSERT_EQUAL_STRING("15 03:30", next(at(1, 15, 3, 0), 0, 24).c_str());
    TEST_ASSERT_EQUAL_STRING("15 03:30", next(at(1, 15, 3, 0), -1, 6).c_str());
    TEST_ASSERT_EQUAL_UINT32(1800, sleepSecondsWithNightPause(1800, 7200, 0, 6));  // clock not set
}

void test_default_pause_starts_with_the_new_day() {
    TEST_ASSERT_EQUAL_STRING("16 00:05", next(at(1, 15, 23, 40), 0, 6).c_str());
    TEST_ASSERT_EQUAL_STRING("16 06:00", next(at(1, 16, 0, 7), 0, 6).c_str());
    TEST_ASSERT_EQUAL_STRING("16 06:00", next(at(1, 16, 3, 15), 0, 6).c_str());  // button
    TEST_ASSERT_EQUAL_STRING("16 06:20", next(at(1, 16, 5, 50), 0, 6).c_str());
    // Woken too early by a fast clock: once more.
    TEST_ASSERT_EQUAL_STRING("16 00:05", next(at(1, 15, 23, 59, 50), 0, 6).c_str());
    TEST_ASSERT_EQUAL_STRING("16 00:05", next(at(1, 16, 0, 2), 0, 6).c_str());
}

void test_pause_over_midnight_refreshes_once_for_the_new_day() {
    TEST_ASSERT_EQUAL_STRING("16 00:05", next(at(1, 15, 22, 40), 23, 7).c_str());
    TEST_ASSERT_EQUAL_STRING("16 00:05", next(at(1, 15, 23, 20), 23, 7).c_str());
    TEST_ASSERT_EQUAL_STRING("16 07:00", next(at(1, 16, 0, 7), 23, 7).c_str());
    TEST_ASSERT_EQUAL_STRING("01 00:05", next(at(12, 31, 23, 40), 23, 7).c_str());
}

void test_pause_after_midnight_and_by_day() {
    TEST_ASSERT_EQUAL_STRING("16 06:00", next(at(1, 16, 0, 45), 1, 6).c_str());
    TEST_ASSERT_EQUAL_STRING("15 17:00", next(at(1, 15, 8, 45), 9, 17).c_str());
}

void test_long_interval_skips_over_or_ends_in_the_pause() {
    TEST_ASSERT_EQUAL_STRING("16 08:00", next(at(1, 15, 20, 0), 23, 7, 12 * 3600).c_str());
    TEST_ASSERT_EQUAL_STRING("16 00:05", next(at(1, 15, 20, 0), 23, 7, 8 * 3600).c_str());
}

void test_wake_hour_is_right_when_clocks_change() {
    // Rome: 28 March 2027 02:00 -> 03:00, 31 October 2027 03:00 -> 02:00.
    TEST_ASSERT_EQUAL_STRING("28 06:00", next(at(3, 28, 0, 7), 0, 6).c_str());
    TEST_ASSERT_EQUAL_STRING("31 06:00", next(at(10, 31, 0, 7), 0, 6).c_str());
}

void setup() {
    setenv("TZ", "CET-1CEST,M3.5.0/2,M10.5.0/3", 1);
    tzset();
    UNITY_BEGIN();
    RUN_TEST(test_no_pause_by_day_or_when_switched_off);
    RUN_TEST(test_default_pause_starts_with_the_new_day);
    RUN_TEST(test_pause_over_midnight_refreshes_once_for_the_new_day);
    RUN_TEST(test_pause_after_midnight_and_by_day);
    RUN_TEST(test_long_interval_skips_over_or_ends_in_the_pause);
    RUN_TEST(test_wake_hour_is_right_when_clocks_change);
    UNITY_END();
}

void loop() {}
