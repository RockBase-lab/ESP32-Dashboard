#include <unity.h>

#include "app/calendar/timezone_resolver.h"
#include "app/time/timezone_catalog.cpp"
#include "app/calendar/timezone_resolver.cpp"

void test_european_zones_convert_both_ways() {
    struct Case {
        const char *zone;
        int winterHours;
        int summerHours;
    };
    static const Case cases[] = {
        {"Europe/Belgrade", 1, 2}, {"Europe/Podgorica", 1, 2}, {"Europe/Vienna", 1, 2},
        {"Europe/Kyiv", 2, 3},     {"Europe/Sofia", 2, 3},     {"Europe/Istanbul", 3, 3},
        {"Europe/Samara", 4, 4},   {"Europe/Jersey", 0, 1},    {"Europe/Not_In_Catalog", 1, 2},
    };
    TimezoneResolver resolver;
    for (const Case &item : cases) {
        for (int month : {1, 7}) {
            const LocalDateTime local{2027, month, 15, 10, 0, 0};
            const int64_t utc = resolver.toUtc(item.zone, local);
            const int64_t localEpochSeconds = resolver.toUtc("Etc/UTC", local);
            const int hours = month == 1 ? item.winterHours : item.summerHours;
            TEST_ASSERT_EQUAL_INT64_MESSAGE(hours * 3600LL, localEpochSeconds - utc, item.zone);
            TEST_ASSERT_EQUAL_INT64_MESSAGE(localEpochSeconds, resolver.fromUtc(item.zone, utc),
                                            item.zone);
        }
    }
}

void test_new_york_dst_spring_forward_uses_daylight_offset() {
    TEST_ASSERT_EQUAL_INT64(1784552400LL,
                            TimezoneResolver().toUtc("America/New_York", LocalDateTime{2026, 7, 20, 9, 0, 0}));
}

void test_new_york_winter_uses_standard_offset() {
    TEST_ASSERT_EQUAL_INT64(1768917600LL,
                            TimezoneResolver().toUtc("America/New_York", LocalDateTime{2026, 1, 20, 9, 0, 0}));
}

void test_utc_values_are_not_shifted() {
    TEST_ASSERT_EQUAL_INT64(1784538000LL,
                            TimezoneResolver().toUtc("Etc/UTC", LocalDateTime{2026, 7, 20, 9, 0, 0}));
}

void test_windows_timezone_names_resolve_to_iana_rules() {
    TEST_ASSERT_EQUAL_INT64(1784563200LL,
                            TimezoneResolver().toUtc("Pacific Standard Time", LocalDateTime{2026, 7, 20, 9, 0, 0}));
    TEST_ASSERT_EQUAL(-7 * 3600,
                      TimezoneResolver().offsetSeconds("Pacific Standard Time", 1784563200LL));
}

void test_unknown_timezone_falls_back_to_utc_without_shift() {
    TEST_ASSERT_EQUAL_INT64(1784538000LL,
                            TimezoneResolver().toUtc("Mars/Base", LocalDateTime{2026, 7, 20, 9, 0, 0}));
}

void setup() {
    UNITY_BEGIN();
    RUN_TEST(test_european_zones_convert_both_ways);
    RUN_TEST(test_new_york_dst_spring_forward_uses_daylight_offset);
    RUN_TEST(test_new_york_winter_uses_standard_offset);
    RUN_TEST(test_utc_values_are_not_shifted);
    RUN_TEST(test_windows_timezone_names_resolve_to_iana_rules);
    RUN_TEST(test_unknown_timezone_falls_back_to_utc_without_shift);
    UNITY_END();
}

void loop() {}
