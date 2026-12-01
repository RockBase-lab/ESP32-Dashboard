#include <unity.h>
#include <vector>

#include <cmath>
#include <string>

#include "app/noise/noise_monitor_model.h"
#include "app/noise/noise_monitor_model.cpp"

namespace {
NoiseConfig testConfig() {
    NoiseConfig cfg;
    cfg.moderateDb = 55;
    cfg.loudDb = 70;
    cfg.sustainSec = 2;
    cfg.cooldownSec = 10;
    cfg.beepEnabled = true;
    return cfg;
}

// Feed a constant level every 250 ms from startMs (inclusive) to endMs (exclusive).
NoiseEvents feed(NoiseMonitor &monitor, float db, uint32_t startMs, uint32_t endMs,
                 uint32_t *alerts = nullptr, uint32_t *changes = nullptr) {
    NoiseEvents last;
    for (uint32_t t = startMs; t < endMs; t += 250) {
        last = monitor.update(db, t);
        if (alerts && last.alert) ++*alerts;
        if (changes && last.levelChanged) ++*changes;
    }
    return last;
}

// Feed `db` every 250 ms from startMs until the level becomes `target`.
// Returns that time (or endMs if it never does). The level is judged on the
// ~1 s smoothed reading, so a step change commits sustain + up to ~1.5 s later.
uint32_t feedUntil(NoiseMonitor &monitor, float db, uint32_t startMs, NoiseLevel target,
                   NoiseEvents *atChange = nullptr, uint32_t *alerts = nullptr,
                   uint32_t endMs = 60000) {
    for (uint32_t t = startMs; t < endMs; t += 250) {
        const NoiseEvents ev = monitor.update(db, t);
        if (alerts && ev.alert) ++*alerts;
        if (monitor.level() == target) {
            if (atChange) *atChange = ev;
            return t;
        }
    }
    return endMs;
}
}  // namespace

void test_normalize_orders_and_clamps_thresholds() {
    NoiseConfig cfg;
    cfg.moderateDb = 90;
    cfg.loudDb = 60;
    cfg.sustainSec = 999;
    cfg.cooldownSec = 60000;
    cfg.beepVolume = 250;
    cfg.calibrationDb = 5;
    cfg.periodicMinutes = 0;
    cfg.periodicSampleSec = 1;
    cfg.refreshSec = 1;
    cfg.loudMessage = std::string("  QUIET\tPLEASE  ") + std::string(40, 'X');
    const NoiseConfig clean = normalizeNoiseConfig(cfg);

    TEST_ASSERT_EQUAL_INT(90, clean.moderateDb);
    TEST_ASSERT_EQUAL_INT(91, clean.loudDb);
    TEST_ASSERT_EQUAL_UINT16(kNoiseMaxSustainSec, clean.sustainSec);
    TEST_ASSERT_EQUAL_UINT16(kNoiseMaxCooldownSec, clean.cooldownSec);
    TEST_ASSERT_EQUAL_UINT8(100, clean.beepVolume);
    TEST_ASSERT_EQUAL_INT(kNoiseMinCalibrationDb, clean.calibrationDb);
    TEST_ASSERT_EQUAL_UINT16(1, clean.periodicMinutes);
    TEST_ASSERT_EQUAL_UINT16(kNoiseMinPeriodicSampleSec, clean.periodicSampleSec);
    TEST_ASSERT_EQUAL_UINT16(kNoiseMinRefreshSec, clean.refreshSec);
    TEST_ASSERT_TRUE(clean.loudMessage.size() <= kNoiseMaxMessageLength);
    // Control characters are dropped and surrounding spaces trimmed.
    TEST_ASSERT_EQUAL_UINT(0, clean.loudMessage.find("QUIETPLEASE"));
    TEST_ASSERT_TRUE(clean.loudMessage.find('\t') == std::string::npos);
}

void test_normalize_keeps_top_of_range_valid() {
    NoiseConfig cfg;
    cfg.moderateDb = 200;
    cfg.loudDb = 200;
    const NoiseConfig clean = normalizeNoiseConfig(cfg);
    TEST_ASSERT_EQUAL_INT(kNoiseDbMax - 1, clean.moderateDb);
    TEST_ASSERT_EQUAL_INT(kNoiseDbMax, clean.loudDb);
}

void test_db_math() {
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, dbfsFromRms(1.0));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, -20.0f, dbfsFromRms(0.1));
    TEST_ASSERT_EQUAL_FLOAT(kNoiseFloorDbfs, dbfsFromRms(0.0));
    TEST_ASSERT_EQUAL_FLOAT(kNoiseFloorDbfs, dbfsFromRms(-1.0));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 80.0f, splFromDbfs(-20.0f, 100));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, splFromDbfs(-200.0f, 100));
}

void test_classify_uses_hysteresis_relative_to_current_level() {
    const NoiseConfig cfg = testConfig();
    TEST_ASSERT_EQUAL(NoiseLevel::Quiet, classifyNoiseLevel(54.0f, cfg, NoiseLevel::Quiet));
    TEST_ASSERT_EQUAL(NoiseLevel::Moderate, classifyNoiseLevel(55.0f, cfg, NoiseLevel::Quiet));
    TEST_ASSERT_EQUAL(NoiseLevel::Loud, classifyNoiseLevel(70.0f, cfg, NoiseLevel::Quiet));
    // Default: no band, the level follows the thresholds exactly.
    TEST_ASSERT_EQUAL(NoiseLevel::Quiet, classifyNoiseLevel(54.0f, cfg, NoiseLevel::Moderate));
    TEST_ASSERT_EQUAL(NoiseLevel::Moderate, classifyNoiseLevel(69.0f, cfg, NoiseLevel::Loud));
    // An explicit band still works relative to the current level.
    TEST_ASSERT_EQUAL(NoiseLevel::Moderate, classifyNoiseLevel(53.0f, cfg, NoiseLevel::Moderate, 3.0f));
    TEST_ASSERT_EQUAL(NoiseLevel::Quiet, classifyNoiseLevel(51.9f, cfg, NoiseLevel::Moderate, 3.0f));
    TEST_ASSERT_EQUAL(NoiseLevel::Loud, classifyNoiseLevel(68.0f, cfg, NoiseLevel::Loud, 3.0f));
    TEST_ASSERT_EQUAL(NoiseLevel::Moderate, classifyNoiseLevel(66.9f, cfg, NoiseLevel::Loud, 3.0f));
}

void test_level_matches_shown_reading_below_threshold() {
    // The reported bug: Moderate at 36, room settles at 35 dB -> must drop
    // back to Quiet after the sustain time (no 3 dB band holding it).
    NoiseConfig cfg = testConfig();
    cfg.moderateDb = 36;
    cfg.loudDb = 38;
    cfg.sustainSec = 2;
    NoiseMonitor monitor(cfg);
    for (uint32_t t = 0; t <= 5000; t += 125) monitor.update(37.0f, t);
    TEST_ASSERT_EQUAL(NoiseLevel::Moderate, monitor.level());
    for (uint32_t t = 5125; t <= 12000; t += 125) monitor.update(35.0f, t);
    TEST_ASSERT_EQUAL(NoiseLevel::Quiet, monitor.level());
    // 35.6 is shown as "36": that counts as Moderate again.
    for (uint32_t t = 12125; t <= 20000; t += 125) monitor.update(35.6f, t);
    TEST_ASSERT_EQUAL(NoiseLevel::Moderate, monitor.level());
}

void test_short_burst_does_not_change_level() {
    NoiseMonitor monitor(testConfig());
    uint32_t alerts = 0;
    uint32_t changes = 0;
    feed(monitor, 40.0f, 0, 1000, &alerts, &changes);
    feed(monitor, 85.0f, 1000, 2500, &alerts, &changes);  // 1.5 s clap/door slam
    feed(monitor, 40.0f, 2500, 6000, &alerts, &changes);
    TEST_ASSERT_EQUAL(NoiseLevel::Quiet, monitor.level());
    TEST_ASSERT_EQUAL_UINT32(0, alerts);
    TEST_ASSERT_EQUAL_UINT32(0, changes);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 85.0f, monitor.peakDb());
}

void test_sustained_loud_alerts_once_then_repeats_after_cooldown() {
    NoiseMonitor monitor(testConfig());
    uint32_t alerts = 0;
    feed(monitor, 40.0f, 0, 1000);
    // Loud from t=1000; sustain 2 s (+ smoothing) before it commits.
    NoiseEvents ev;
    const uint32_t loudAt = feedUntil(monitor, 80.0f, 1000, NoiseLevel::Loud, &ev, &alerts);
    TEST_ASSERT_TRUE(loudAt >= 3000 && loudAt <= 4500);
    TEST_ASSERT_TRUE(ev.levelChanged);
    TEST_ASSERT_TRUE(ev.alert);
    TEST_ASSERT_EQUAL_UINT32(1, alerts);
    // Still loud: no new alert until the 10 s cooldown elapses.
    alerts = 0;
    feed(monitor, 80.0f, loudAt + 250, loudAt + 10000, &alerts);
    TEST_ASSERT_EQUAL_UINT32(0, alerts);
    TEST_ASSERT_TRUE(monitor.update(80.0f, loudAt + 10000).alert);
    TEST_ASSERT_EQUAL_UINT32(2, monitor.alertCount());
}

void test_cooldown_zero_alerts_once_per_episode() {
    NoiseConfig cfg = testConfig();
    cfg.cooldownSec = 0;
    NoiseMonitor monitor(cfg);
    uint32_t alerts = 0;
    feed(monitor, 80.0f, 0, 30000, &alerts);
    TEST_ASSERT_EQUAL_UINT32(1, alerts);
}

void test_reentering_loud_inside_cooldown_defers_alert() {
    NoiseConfig cfg = testConfig();
    cfg.cooldownSec = 20;
    NoiseMonitor monitor(cfg);
    uint32_t alerts = 0;
    const uint32_t firstAlert = feedUntil(monitor, 80.0f, 0, NoiseLevel::Loud, nullptr, &alerts);
    TEST_ASSERT_EQUAL_UINT32(1, alerts);
    const uint32_t quietAt =
        feedUntil(monitor, 40.0f, firstAlert + 250, NoiseLevel::Quiet, nullptr, &alerts);
    const uint32_t loudAgain =
        feedUntil(monitor, 80.0f, quietAt + 250, NoiseLevel::Loud, nullptr, &alerts);
    TEST_ASSERT_TRUE(loudAgain < firstAlert + 20000);  // inside the cooldown
    TEST_ASSERT_EQUAL_UINT32(1, alerts);               // so no second alert yet
    feed(monitor, 80.0f, loudAgain + 250, firstAlert + 20250, &alerts);
    TEST_ASSERT_EQUAL_UINT32(2, alerts);               // fires when the cooldown ends
}

void test_beep_disabled_still_counts_alerts() {
    NoiseConfig cfg = testConfig();
    cfg.beepEnabled = false;
    NoiseMonitor monitor(cfg);
    feed(monitor, 80.0f, 0, 2000);
    const NoiseEvents ev = monitor.update(80.0f, 2000);
    TEST_ASSERT_TRUE(ev.alert);
    TEST_ASSERT_FALSE(ev.beep);
}

void test_mixed_moderate_and_loud_escalates_to_moderate() {
    NoiseMonitor monitor(testConfig());
    // Alternating 60/75 dB never holds Loud for 2 s but always >= Moderate.
    for (uint32_t t = 0; t < 4000; t += 250) {
        monitor.update((t / 250) % 2 ? 75.0f : 60.0f, t);
    }
    TEST_ASSERT_EQUAL(NoiseLevel::Moderate, monitor.level());
}

void test_de_escalation_requires_sustain() {
    NoiseMonitor monitor(testConfig());
    feed(monitor, 80.0f, 0, 6000);
    TEST_ASSERT_EQUAL(NoiseLevel::Loud, monitor.level());
    feed(monitor, 40.0f, 6000, 7750);  // 1.75 s of quiet: not long enough
    TEST_ASSERT_EQUAL(NoiseLevel::Loud, monitor.level());
    feed(monitor, 40.0f, 7750, 12000);
    TEST_ASSERT_EQUAL(NoiseLevel::Quiet, monitor.level());
}

void test_zero_sustain_reacts_immediately() {
    NoiseConfig cfg = testConfig();
    cfg.sustainSec = 0;
    NoiseMonitor monitor(cfg);
    TEST_ASSERT_TRUE(monitor.update(60.0f, 0).levelChanged);
    TEST_ASSERT_EQUAL(NoiseLevel::Moderate, monitor.level());
}

void test_average_is_energy_based() {
    NoiseMonitor monitor(testConfig());
    monitor.update(60.0f, 0);
    monitor.update(80.0f, 250);
    // Leq of 60 and 80 dB ≈ 77.04 dB (not the arithmetic 70).
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 77.04f, monitor.averageDb());
    monitor.resetStats();
    TEST_ASSERT_EQUAL_UINT32(0, monitor.sampleCount());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, monitor.averageDb());
}

void test_wraparound_millis_is_safe() {
    NoiseMonitor monitor(testConfig());
    const uint32_t start = 0xFFFFF000UL;
    for (uint32_t i = 0; i < 12; ++i) {
        monitor.update(80.0f, start + i * 250UL);
    }
    TEST_ASSERT_EQUAL(NoiseLevel::Loud, monitor.level());
}

void test_render_policy() {
    NoiseRenderInputs in;
    TEST_ASSERT_TRUE(noiseShouldRender(in));  // first render

    in.hasRendered = true;
    in.refreshSec = 60;
    in.lastRenderMs = 1000;
    in.shownLevel = NoiseLevel::Quiet;

    in.level = NoiseLevel::Loud;  // alert level reached: refresh right away
    in.nowMs = 1500;
    TEST_ASSERT_TRUE(noiseShouldRender(in));

    in.shownLevel = NoiseLevel::Loud;
    in.level = NoiseLevel::Quiet;  // back to normal: refresh right away
    TEST_ASSERT_TRUE(noiseShouldRender(in));

    in.shownLevel = NoiseLevel::Quiet;
    in.nowMs = 50000;  // same level, before refreshSec
    TEST_ASSERT_FALSE(noiseShouldRender(in));
    in.nowMs = 61000;  // periodic refresh, even if the dB did not move
    TEST_ASSERT_TRUE(noiseShouldRender(in));
    in.nowMs = 50000;
    in.force = true;
    TEST_ASSERT_TRUE(noiseShouldRender(in));
}

void test_mode_parsing() {
    NoiseMode mode = NoiseMode::AlwaysOn;
    TEST_ASSERT_TRUE(parseNoiseMode("periodic", mode));
    TEST_ASSERT_EQUAL(NoiseMode::Periodic, mode);
    TEST_ASSERT_TRUE(parseNoiseMode("always-on", mode));
    TEST_ASSERT_EQUAL(NoiseMode::AlwaysOn, mode);
    TEST_ASSERT_FALSE(parseNoiseMode("sometimes", mode));
    TEST_ASSERT_EQUAL_STRING("LOUD", noiseLevelName(NoiseLevel::Loud));
}


// Count beep events while feeding a constant level every 125 ms.
uint32_t countBeeps(NoiseMonitor &monitor, float db, uint32_t startMs, uint32_t endMs,
                    uint32_t *firstBeepMs = nullptr) {
    uint32_t beeps = 0;
    for (uint32_t t = startMs; t < endMs; t += 125) {
        if (monitor.update(db, t).beep) {
            if (beeps == 0 && firstBeepMs) *firstBeepMs = t;
            ++beeps;
        }
    }
    return beeps;
}

void test_beep_interval_follows_level() {
    const NoiseConfig cfg = testConfig();  // moderate 55, loud 70
    TEST_ASSERT_EQUAL_UINT32(0, noiseBeepIntervalMs(54.9f, cfg));
    TEST_ASSERT_EQUAL_UINT32(kNoiseBeepModerateIntervalMs, noiseBeepIntervalMs(55.0f, cfg));
    TEST_ASSERT_EQUAL_UINT32(kNoiseBeepLoudIntervalMs, noiseBeepIntervalMs(70.0f, cfg));
    TEST_ASSERT_EQUAL_UINT32(kNoiseBeepMinIntervalMs, noiseBeepIntervalMs(80.0f, cfg));
    TEST_ASSERT_EQUAL_UINT32(kNoiseBeepMinIntervalMs, noiseBeepIntervalMs(95.0f, cfg));
    // Halfway between Moderate and Loud: geometric mean of 3000 and 1000.
    TEST_ASSERT_UINT32_WITHIN(5, 1732, noiseBeepIntervalMs(62.5f, cfg));
    // Strictly faster as the level rises.
    uint32_t previous = noiseBeepIntervalMs(55.0f, cfg);
    for (float db = 56.0f; db <= 80.0f; db += 1.0f) {
        const uint32_t interval = noiseBeepIntervalMs(db, cfg);
        TEST_ASSERT_TRUE(interval < previous);
        previous = interval;
    }
}

void test_moderate_level_beeps_slowly() {
    NoiseMonitor monitor(testConfig());
    uint32_t first = 0;
    // 60 dB holds Moderate from t=2000 (sustain 2 s): first beep right away.
    countBeeps(monitor, 60.0f, 0, 2125, &first);
    TEST_ASSERT_EQUAL(NoiseLevel::Moderate, monitor.level());
    TEST_ASSERT_EQUAL_UINT32(2000, first);
    // ~2.08 s cadence at 60 dB → about 9–10 beeps in 20 s.
    const uint32_t beeps = countBeeps(monitor, 60.0f, 2125, 22125);
    TEST_ASSERT_TRUE(beeps >= 9 && beeps <= 10);
    TEST_ASSERT_UINT32_WITHIN(20, noiseBeepIntervalMs(60.0f, testConfig()),
                              monitor.beepIntervalMs());
}

void test_louder_room_beeps_faster() {
    NoiseMonitor moderate(testConfig());
    NoiseMonitor loud(testConfig());
    countBeeps(moderate, 60.0f, 0, 5000);
    countBeeps(loud, 85.0f, 0, 5000);
    const uint32_t slow = countBeeps(moderate, 60.0f, 5000, 25000);
    const uint32_t fast = countBeeps(loud, 85.0f, 5000, 25000);
    TEST_ASSERT_TRUE(fast > slow * 3);
    TEST_ASSERT_EQUAL_UINT32(kNoiseBeepMinIntervalMs, loud.beepIntervalMs());
    TEST_ASSERT_TRUE(fast >= 39 && fast <= 41);  // 20 s / 0.5 s
}

void test_rising_level_speeds_up_beeping() {
    NoiseMonitor monitor(testConfig());
    countBeeps(monitor, 58.0f, 0, 10000);
    const uint32_t before = monitor.beepIntervalMs();
    countBeeps(monitor, 75.0f, 10000, 20000);
    TEST_ASSERT_TRUE(monitor.beepIntervalMs() < before);
}

void test_beeping_stops_when_quiet() {
    NoiseMonitor monitor(testConfig());
    countBeeps(monitor, 85.0f, 0, 20000);
    countBeeps(monitor, 40.0f, 20000, 26000);  // via Moderate, then Quiet
    TEST_ASSERT_EQUAL(NoiseLevel::Quiet, monitor.level());
    TEST_ASSERT_EQUAL_UINT32(0, monitor.beepIntervalMs());
    TEST_ASSERT_EQUAL_UINT32(0, countBeeps(monitor, 40.0f, 26000, 40000));
}

void test_silence_stops_beeps_until_quiet() {
    NoiseMonitor monitor(testConfig());
    countBeeps(monitor, 85.0f, 0, 5000);
    TEST_ASSERT_TRUE(monitor.isBeeping());
    monitor.silenceCurrentAlert();
    TEST_ASSERT_FALSE(monitor.isBeeping());
    // Still loud — even louder — but silenced for this episode.
    TEST_ASSERT_EQUAL_UINT32(0, countBeeps(monitor, 95.0f, 5000, 20000));
    // Room goes quiet, then a new episode beeps again.
    countBeeps(monitor, 40.0f, 20000, 26000);
    TEST_ASSERT_EQUAL(NoiseLevel::Quiet, monitor.level());
    TEST_ASSERT_FALSE(monitor.isSilenced());
    uint32_t first = 0;
    TEST_ASSERT_TRUE(countBeeps(monitor, 85.0f, 26000, 33000, &first) > 0);
    TEST_ASSERT_TRUE(first >= 28000 && first <= 29000);  // sustain 2 s after it got loud
}

void test_silence_when_quiet_is_ignored() {
    NoiseMonitor monitor(testConfig());
    countBeeps(monitor, 40.0f, 0, 3000);
    monitor.silenceCurrentAlert();
    TEST_ASSERT_FALSE(monitor.isSilenced());
    TEST_ASSERT_TRUE(countBeeps(monitor, 85.0f, 3000, 8000) > 0);
}

void test_quiet_never_beeps() {
    NoiseMonitor monitor(testConfig());
    TEST_ASSERT_EQUAL_UINT32(0, countBeeps(monitor, 50.0f, 0, 30000));
}

void test_beep_disabled_never_beeps() {
    NoiseConfig cfg = testConfig();
    cfg.beepEnabled = false;
    NoiseMonitor monitor(cfg);
    TEST_ASSERT_EQUAL_UINT32(0, countBeeps(monitor, 80.0f, 0, 30000));
    TEST_ASSERT_EQUAL(NoiseLevel::Loud, monitor.level());
}

void test_refresh_interval_is_clamped_to_60_300() {
    NoiseConfig cfg;
    TEST_ASSERT_EQUAL_UINT16(60, cfg.refreshSec);  // default
    cfg.refreshSec = 10;
    TEST_ASSERT_EQUAL_UINT16(60, normalizeNoiseConfig(cfg).refreshSec);
    cfg.refreshSec = 3600;
    TEST_ASSERT_EQUAL_UINT16(300, normalizeNoiseConfig(cfg).refreshSec);
    cfg.refreshSec = 120;
    TEST_ASSERT_EQUAL_UINT16(120, normalizeNoiseConfig(cfg).refreshSec);
}

void test_learn_thresholds_from_quiet_room() {
    // 30 s of 125 ms windows around 33 dB, with a few brief bumps.
    std::vector<float> r;
    for (int i = 0; i < 240; ++i) r.push_back(32.5f + (i % 5) * 0.3f);  // 32.5..33.7
    for (int i = 0; i < 12; ++i) r[i * 20] = 50.0f;                      // 5% coughs
    const NoiseLearnResult res = noiseLearnThresholds(r.data(), r.size(), 240);
    TEST_ASSERT_TRUE(res.ok);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 33.7f, res.baselineDb);  // bumps ignored
    TEST_ASSERT_EQUAL_INT(36, res.moderateDb);              // 34 + 2
    TEST_ASSERT_EQUAL_INT(40, res.loudDb);                  // + 4
}

void test_learn_thresholds_rejects_too_few_readings_and_clamps() {
    std::vector<float> r(100, 33.0f);
    TEST_ASSERT_FALSE(noiseLearnThresholds(r.data(), r.size(), 240).ok);  // < half
    TEST_ASSERT_FALSE(noiseLearnThresholds(nullptr, 0, 240).ok);
    std::vector<float> silent(240, 10.0f);  // very quiet room / low calibration
    const NoiseLearnResult low = noiseLearnThresholds(silent.data(), silent.size(), 240);
    TEST_ASSERT_TRUE(low.ok);
    TEST_ASSERT_EQUAL_INT(kNoiseDbMin, low.moderateDb);
    TEST_ASSERT_TRUE(low.loudDb > low.moderateDb);
    std::vector<float> loud(240, 130.0f);
    const NoiseLearnResult high = noiseLearnThresholds(loud.data(), loud.size(), 240);
    TEST_ASSERT_EQUAL_INT(kNoiseDbMax - 1, high.moderateDb);
    TEST_ASSERT_EQUAL_INT(kNoiseDbMax, high.loudDb);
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
    RUN_TEST(test_normalize_orders_and_clamps_thresholds);
    RUN_TEST(test_normalize_keeps_top_of_range_valid);
    RUN_TEST(test_db_math);
    RUN_TEST(test_classify_uses_hysteresis_relative_to_current_level);
    RUN_TEST(test_level_matches_shown_reading_below_threshold);
    RUN_TEST(test_short_burst_does_not_change_level);
    RUN_TEST(test_sustained_loud_alerts_once_then_repeats_after_cooldown);
    RUN_TEST(test_cooldown_zero_alerts_once_per_episode);
    RUN_TEST(test_reentering_loud_inside_cooldown_defers_alert);
    RUN_TEST(test_beep_disabled_still_counts_alerts);
    RUN_TEST(test_mixed_moderate_and_loud_escalates_to_moderate);
    RUN_TEST(test_de_escalation_requires_sustain);
    RUN_TEST(test_zero_sustain_reacts_immediately);
    RUN_TEST(test_average_is_energy_based);
    RUN_TEST(test_wraparound_millis_is_safe);
    RUN_TEST(test_render_policy);
    RUN_TEST(test_mode_parsing);
    RUN_TEST(test_beep_interval_follows_level);
    RUN_TEST(test_moderate_level_beeps_slowly);
    RUN_TEST(test_louder_room_beeps_faster);
    RUN_TEST(test_rising_level_speeds_up_beeping);
    RUN_TEST(test_beeping_stops_when_quiet);
    RUN_TEST(test_silence_stops_beeps_until_quiet);
    RUN_TEST(test_silence_when_quiet_is_ignored);
    RUN_TEST(test_quiet_never_beeps);
    RUN_TEST(test_beep_disabled_never_beeps);
    RUN_TEST(test_refresh_interval_is_clamped_to_60_300);
    RUN_TEST(test_learn_thresholds_from_quiet_room);
    RUN_TEST(test_learn_thresholds_rejects_too_few_readings_and_clamps);
#if defined(ARDUINO)
    UNITY_END();
}
void loop() {}
#else
    return UNITY_END();
}
#endif
