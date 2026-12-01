#include <unity.h>

#include "app/power/power_mode.h"
#include "app/power/power_mode.cpp"

void test_battery_mode_always_sleeps() {
    TEST_ASSERT_FALSE(shouldStayAwake(PowerMode::Battery, false));
    TEST_ASSERT_FALSE(shouldStayAwake(PowerMode::Battery, true));
}

void test_always_on_never_sleeps() {
    TEST_ASSERT_TRUE(shouldStayAwake(PowerMode::AlwaysOn, false));
    TEST_ASSERT_TRUE(shouldStayAwake(PowerMode::AlwaysOn, true));
}

void test_auto_follows_usb_host() {
    TEST_ASSERT_TRUE(shouldStayAwake(PowerMode::Auto, true));
    TEST_ASSERT_FALSE(shouldStayAwake(PowerMode::Auto, false));
}

void test_unknown_stored_values_fall_back_to_auto() {
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(PowerMode::Battery),
                            static_cast<uint8_t>(powerModeFromValue(0)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(PowerMode::AlwaysOn),
                            static_cast<uint8_t>(powerModeFromValue(1)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(PowerMode::Auto),
                            static_cast<uint8_t>(powerModeFromValue(2)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(PowerMode::Auto),
                            static_cast<uint8_t>(powerModeFromValue(-1)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(PowerMode::Auto),
                            static_cast<uint8_t>(powerModeFromValue(99)));
}

void setup() {
    UNITY_BEGIN();
    RUN_TEST(test_battery_mode_always_sleeps);
    RUN_TEST(test_always_on_never_sleeps);
    RUN_TEST(test_auto_follows_usb_host);
    RUN_TEST(test_unknown_stored_values_fall_back_to_auto);
    UNITY_END();
}

void loop() {}
