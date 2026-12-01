#include <unity.h>

#include <string>

#include "app/noise/noise_monitor_model.h"
#include "app/noise/noise_monitor_model.cpp"
#include "ui/canvas/draw_surface.h"
#include "ui/canvas/draw_surface.cpp"
#include "ui/components/calm_grid.h"
#include "ui/components/calm_grid.cpp"
#include "ui/layouts/epd_400x300/render_noise.h"
#include "ui/layouts/epd_400x300/render_noise.cpp"

namespace {
bool hasText(const MemoryDrawSurface &surface, const std::string &needle) {
    for (const auto &op : surface.textOps()) {
        if (op.text.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

void assertClean(const MemoryDrawSurface &surface) {
    TEST_ASSERT_EQUAL_UINT(0, surface.outOfBoundsCount());
    TEST_ASSERT_EQUAL_UINT(0, surface.invalidColorCount());
}
}  // namespace

void test_every_level_and_palette_renders_in_bounds() {
    const NoiseLevel levels[] = {NoiseLevel::Quiet, NoiseLevel::Moderate, NoiseLevel::Loud};
    for (bool distinct : {false, true}) {
        for (NoiseLevel level : levels) {
            NoisePageSnapshot snapshot = sampleNoisePageSnapshot();
            snapshot.level = level;
            snapshot.distinctHighlight = distinct;
            MemoryDrawSurface surface(400, 300);
            renderNoiseMonitorPage(surface, snapshot, 3, 12, "IP: 192.168.1.20");
            assertClean(surface);
            TEST_ASSERT_TRUE(hasText(surface, noiseLevelName(level)));
            TEST_ASSERT_TRUE(hasText(surface, "NOISE MONITOR"));
        }
    }
}

void test_extreme_readings_and_thresholds_stay_in_bounds() {
    const float readings[] = {0.0f, 12.0f, 30.0f, 119.6f, 160.0f};
    for (float db : readings) {
        NoisePageSnapshot snapshot = sampleNoisePageSnapshot();
        snapshot.currentDb = db;
        snapshot.peakDb = db;
        snapshot.moderateDb = kNoiseDbMax - 1;
        snapshot.loudDb = kNoiseDbMax;
        snapshot.level = NoiseLevel::Loud;
        MemoryDrawSurface surface(400, 300);
        renderNoiseMonitorPage(surface, snapshot);
        assertClean(surface);
    }
    NoisePageSnapshot low = sampleNoisePageSnapshot();
    low.moderateDb = kNoiseDbMin;
    low.loudDb = kNoiseDbMin + 1;
    TEST_ASSERT_TRUE(noiseMeterMinDb(low) < low.moderateDb);
    TEST_ASSERT_TRUE(noiseMeterMaxDb(low) > low.loudDb);
    MemoryDrawSurface surface(400, 300);
    renderNoiseMonitorPage(surface, low);
    assertClean(surface);
}

void test_loud_shows_custom_message_and_falls_back() {
    NoisePageSnapshot snapshot = sampleNoisePageSnapshot();
    snapshot.level = NoiseLevel::Loud;
    snapshot.loudMessage = "QUIET PLEASE - LIBRARY";
    MemoryDrawSurface custom(400, 300);
    renderNoiseMonitorPage(custom, snapshot);
    TEST_ASSERT_TRUE(hasText(custom, "QUIET PLEASE - LIBRARY"));

    snapshot.loudMessage.clear();
    MemoryDrawSurface fallback(400, 300);
    renderNoiseMonitorPage(fallback, snapshot);
    TEST_ASSERT_TRUE(hasText(fallback, "TOO LOUD"));
}

void test_pairing_pin_is_shown_when_set() {
    NoisePageSnapshot snapshot = sampleNoisePageSnapshot();
    MemoryDrawSurface without(400, 300);
    renderNoiseMonitorPage(without, snapshot);
    TEST_ASSERT_FALSE(hasText(without, "BT PIN"));

    snapshot.pairingText = "BT PIN 123456";
    snapshot.lastAlertText = "LAST ALERT 59 MIN AGO";
    MemoryDrawSurface with(400, 300);
    renderNoiseMonitorPage(with, snapshot);
    TEST_ASSERT_TRUE(hasText(with, "BT PIN 123456"));
    assertClean(with);
}

void test_waiting_and_no_mic_states() {
    NoisePageSnapshot waiting;
    waiting.hasReading = false;
    MemoryDrawSurface listening(400, 300);
    renderNoiseMonitorPage(listening, waiting);
    assertClean(listening);
    TEST_ASSERT_TRUE(hasText(listening, "LISTENING"));
    TEST_ASSERT_TRUE(hasText(listening, "--"));

    NoisePageSnapshot noMic;
    noMic.micOk = false;
    MemoryDrawSurface missing(400, 300);
    renderNoiseMonitorPage(missing, noMic);
    assertClean(missing);
    TEST_ASSERT_TRUE(hasText(missing, "NO MICROPHONE"));
}

void setUp() {}
void tearDown() {}

#if defined(ARDUINO)
#include <Arduino.h>
void setup() {
    delay(2000);
#else
int main() {
#endif
    UNITY_BEGIN();
    RUN_TEST(test_every_level_and_palette_renders_in_bounds);
    RUN_TEST(test_extreme_readings_and_thresholds_stay_in_bounds);
    RUN_TEST(test_loud_shows_custom_message_and_falls_back);
    RUN_TEST(test_pairing_pin_is_shown_when_set);
    RUN_TEST(test_waiting_and_no_mic_states);
#if defined(ARDUINO)
    UNITY_END();
}
void loop() {}
#else
    return UNITY_END();
}
#endif
