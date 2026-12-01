#include <unity.h>

#include "app/noise/noise_ble_protocol.h"
#include "app/noise/noise_ble_protocol.cpp"

// The same bytes are checked by the app's decoder test
// (mobile/noise_monitor_app/test/live_packet_test.dart).
static const uint8_t kGolden[kNoiseBleLiveSize] = {
    0x01, 0x02, 0x2F, 0x37, 0x41,  // v1, LOUD, flags, moderate 55, loud 65
    0xA1, 0x02,                    // current 67.3
    0x9A, 0x02,                    // smoothed 66.6
    0xF6, 0x02,                    // peak 75.8
    0x36, 0x02,                    // average 56.6
    0x03, 0x00,                    // 3 alerts
    0x2A, 0x00,                    // 42 s since the last alert
    0x01, 0x12,                    // learning: listening, 18 s left
};

static NoiseBleLiveInput goldenInput() {
    NoiseBleLiveInput in;
    in.running = true;
    in.micOk = true;
    in.hasReading = true;
    in.beeping = true;
    in.silenced = false;
    in.hasAlerted = true;
    in.level = NoiseLevel::Loud;
    in.currentDb = 67.3f;
    in.smoothedDb = 66.6f;
    in.peakDb = 75.8f;
    in.averageDb = 56.6f;
    in.alertCount = 3;
    in.secondsSinceAlert = 42;
    in.moderateDb = 55;
    in.loudDb = 65;
    in.learnState = 1;
    in.learnSecondsLeft = 18;
    return in;
}

void test_encodes_golden_packet() {
    uint8_t buf[32] = {0};
    TEST_ASSERT_EQUAL_UINT(kNoiseBleLiveSize, encodeNoiseBleLive(goldenInput(), buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(kGolden, buf, kNoiseBleLiveSize);
}

void test_fits_one_default_mtu_notification() {
    TEST_ASSERT_TRUE(kNoiseBleLiveSize <= 20);  // default ATT MTU 23 - 3
}

void test_rejects_short_buffer() {
    uint8_t buf[kNoiseBleLiveSize - 1];
    TEST_ASSERT_EQUAL_UINT(0, encodeNoiseBleLive(goldenInput(), buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_UINT(0, encodeNoiseBleLive(goldenInput(), nullptr, 64));
}

void test_no_alert_and_saturation() {
    NoiseBleLiveInput in;
    in.alertCount = 70000;
    uint8_t buf[kNoiseBleLiveSize];
    encodeNoiseBleLive(in, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_HEX8(0x00, buf[2]);  // no flags
    TEST_ASSERT_EQUAL_HEX8(0xFF, buf[13]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, buf[14]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, buf[15]);  // no alert yet
    TEST_ASSERT_EQUAL_HEX8(0xFF, buf[16]);

    in.hasAlerted = true;
    in.secondsSinceAlert = 100000;  // long ago: saturates below the "none" marker
    encodeNoiseBleLive(in, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_HEX8(0xFE, buf[15]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, buf[16]);
}

void test_negative_and_nan_db() {
    NoiseBleLiveInput in;
    in.currentDb = -1.5f;
    in.smoothedDb = NAN;
    uint8_t buf[kNoiseBleLiveSize];
    encodeNoiseBleLive(in, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_HEX8(0xF1, buf[5]);  // -15 = 0xFFF1
    TEST_ASSERT_EQUAL_HEX8(0xFF, buf[6]);
    TEST_ASSERT_EQUAL_HEX8(0x00, buf[7]);
    TEST_ASSERT_EQUAL_HEX8(0x00, buf[8]);
}

void test_passkey_is_six_digits() {
    TEST_ASSERT_EQUAL_UINT32(100000, noiseBlePasskeyFromRandom(0));
    TEST_ASSERT_EQUAL_UINT32(999999, noiseBlePasskeyFromRandom(899999));
    TEST_ASSERT_EQUAL_UINT32(100000, noiseBlePasskeyFromRandom(900000));
    const uint32_t key = noiseBlePasskeyFromRandom(0xFFFFFFFFu);
    TEST_ASSERT_TRUE(key >= 100000 && key <= 999999);
}

void setUp() {}
void tearDown() {}

#if defined(ARDUINO)
#include <Arduino.h>
void setup() {
    delay(2000);
#else
int main(int, char **) {
#endif
    UNITY_BEGIN();
    RUN_TEST(test_encodes_golden_packet);
    RUN_TEST(test_fits_one_default_mtu_notification);
    RUN_TEST(test_rejects_short_buffer);
    RUN_TEST(test_no_alert_and_saturation);
    RUN_TEST(test_negative_and_nan_db);
    RUN_TEST(test_passkey_is_six_digits);
#if defined(ARDUINO)
    UNITY_END();
}
void loop() {}
#else
    return UNITY_END();
}
#endif
