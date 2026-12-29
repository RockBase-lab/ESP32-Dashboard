#include <unity.h>

#include "app/scheduler/refresh_interval.h"

void test_time_awake_is_part_of_the_interval() {
    TEST_ASSERT_EQUAL_UINT32(1800, sleepSecondsUntilRefresh(30, 0));
    // 30 s of sync and drawing, then a config window of 30 or 600 s.
    TEST_ASSERT_EQUAL_UINT32(1740, sleepSecondsUntilRefresh(30, 60000));
    TEST_ASSERT_EQUAL_UINT32(1170, sleepSecondsUntilRefresh(30, 630000));
    TEST_ASSERT_EQUAL_UINT32(86400 - 630, sleepSecondsUntilRefresh(24 * 60, 630999));
}

void test_sleep_never_gets_too_short() {
    TEST_ASSERT_EQUAL_UINT32(60, sleepSecondsUntilRefresh(5, 240000));
    TEST_ASSERT_EQUAL_UINT32(60, sleepSecondsUntilRefresh(5, 241000));
    TEST_ASSERT_EQUAL_UINT32(60, sleepSecondsUntilRefresh(5, 630000));
    TEST_ASSERT_EQUAL_UINT32(60, sleepSecondsUntilRefresh(1, 30000));
    TEST_ASSERT_EQUAL_UINT32(60, sleepSecondsUntilRefresh(0, 0));
    TEST_ASSERT_EQUAL_UINT32(60, sleepSecondsUntilRefresh(-5, 1000));
}

void setup() {
    UNITY_BEGIN();
    RUN_TEST(test_time_awake_is_part_of_the_interval);
    RUN_TEST(test_sleep_never_gets_too_short);
    UNITY_END();
}

void loop() {}
