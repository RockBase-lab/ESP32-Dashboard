#pragma once

// Noise monitor — pure (hardware-free) logic.
//
// Everything in this header is deterministic and host-testable: config
// normalization, dB math, 3-level classification with hysteresis, the
// sustain/cooldown alert state machine and the e-paper refresh policy.
// The ES8311 microphone driver and the sampling task live elsewhere
// (drivers/audio/es8311_audio.*, app/noise/noise_monitor_service.*) and only
// feed dB readings into NoiseMonitor::update().

#include <stddef.h>
#include <stdint.h>

#include <string>

enum class NoiseLevel : uint8_t {
    Quiet = 0,
    Moderate = 1,
    Loud = 2,
};

enum class NoiseMode : uint8_t {
    AlwaysOn = 0,  // stay awake, sample continuously, web page always reachable (USB power)
    Periodic = 1,  // wake every N minutes, sample for a few seconds, deep sleep (battery)
};

// ─── Limits / defaults ─────────────────────────────────────────────────────
constexpr int kNoiseDbMin = 30;
constexpr int kNoiseDbMax = 120;
constexpr int kNoiseDefaultModerateDb = 34;
constexpr int kNoiseDefaultLoudDb = 37;
constexpr uint16_t kNoiseDefaultSustainSec = 3;
constexpr uint16_t kNoiseMaxSustainSec = 60;
constexpr uint16_t kNoiseDefaultCooldownSec = 30;
constexpr uint16_t kNoiseMaxCooldownSec = 3600;
constexpr uint8_t kNoiseDefaultBeepVolume = 60;
// dB SPL = dBFS + calibration. Default assumes a -38 dBV/Pa analog MEMS mic
// with the ES8311 PGA at +30 dB; calibrate against a reference meter.
constexpr int kNoiseDefaultCalibrationDb = 100;
constexpr int kNoiseMinCalibrationDb = 40;
constexpr int kNoiseMaxCalibrationDb = 160;
constexpr uint16_t kNoiseDefaultPeriodicMinutes = 5;
constexpr uint16_t kNoiseMaxPeriodicMinutes = 120;
constexpr uint16_t kNoiseDefaultPeriodicSampleSec = 10;
constexpr uint16_t kNoiseMinPeriodicSampleSec = 3;
constexpr uint16_t kNoiseMaxPeriodicSampleSec = 60;
constexpr uint16_t kNoiseDefaultRefreshSec = 60;
constexpr uint16_t kNoiseMinRefreshSec = 60;
constexpr uint16_t kNoiseMaxRefreshSec = 300;
constexpr size_t kNoiseMaxMessageLength = 32;
// No hysteresis band: the level always matches the shown (rounded, smoothed)
// reading; the sustain time debounces level changes instead.
constexpr float kNoiseHysteresisDb = 0.0f;
constexpr float kNoiseFloorDbfs = -120.0f;
constexpr const char *kNoiseDefaultLoudMessage = "PLEASE KEEP IT DOWN";
// Warning beeps follow the sound level: they start at the Moderate threshold
// with a slow cadence and speed up as the (smoothed) level rises — 3 s at
// Moderate, 1 s at Loud, 0.5 s from Loud + 10 dB up. The 0.5 s floor leaves
// room for microphone readings between beeps (the mic is blanked briefly
// around each beep so it cannot hear itself).
constexpr uint32_t kNoiseBeepModerateIntervalMs = 3000;
constexpr uint32_t kNoiseBeepLoudIntervalMs = 1000;
constexpr uint32_t kNoiseBeepMinIntervalMs = 500;
constexpr float kNoiseBeepFastestAboveLoudDb = 10.0f;
// Smoothing for the level that drives the beep rate (time constant ~1 s).
constexpr uint32_t kNoiseBeepSmoothingMs = 1000;


struct NoiseConfig {
    NoiseMode mode = NoiseMode::AlwaysOn;
    int moderateDb = kNoiseDefaultModerateDb;   // >= this → Moderate
    int loudDb = kNoiseDefaultLoudDb;           // >= this → Loud
    uint16_t sustainSec = kNoiseDefaultSustainSec;    // level must hold this long
    uint16_t cooldownSec = kNoiseDefaultCooldownSec;  // min gap between alerts
    bool beepEnabled = true;
    uint8_t beepVolume = kNoiseDefaultBeepVolume;     // 0..100 %
    int calibrationDb = kNoiseDefaultCalibrationDb;
    uint16_t periodicMinutes = kNoiseDefaultPeriodicMinutes;
    uint16_t periodicSampleSec = kNoiseDefaultPeriodicSampleSec;
    uint16_t refreshSec = kNoiseDefaultRefreshSec;    // always-on dB readout refresh
    std::string loudMessage = kNoiseDefaultLoudMessage;
};

// Clamp every field into its supported range. Guarantees
// kNoiseDbMin <= moderateDb < loudDb <= kNoiseDbMax.
NoiseConfig normalizeNoiseConfig(const NoiseConfig &config);

const char *noiseLevelName(NoiseLevel level);   // "QUIET" / "MODERATE" / "LOUD"
const char *noiseModeName(NoiseMode mode);      // "always-on" / "periodic"
bool parseNoiseMode(const std::string &text, NoiseMode &out);

// rms is normalized to full scale (0..1). Returns kNoiseFloorDbfs for silence.
float dbfsFromRms(double rms);
float splFromDbfs(float dbfs, int calibrationDb);

// Instantaneous classification with hysteresis relative to the currently
// committed level: rising needs db >= threshold, falling needs
// db < threshold - hysteresisDb.
NoiseLevel classifyNoiseLevel(float db, const NoiseConfig &config, NoiseLevel current,
                              float hysteresisDb = kNoiseHysteresisDb);

struct NoiseEvents {
    bool levelChanged = false;
    bool alert = false;  // a Loud alert fired (entering Loud, or still Loud after cooldown)
    bool beep = false;   // play one warning beep now (Moderate or Loud, beepEnabled only)
};

// Sustain + cooldown state machine with running statistics.
class NoiseMonitor {
public:
    explicit NoiseMonitor(const NoiseConfig &config = NoiseConfig());

    // Replace thresholds/timing; keeps statistics and the committed level.
    void setConfig(const NoiseConfig &config);
    const NoiseConfig &config() const { return _config; }

    // Feed one reading (dB SPL) taken at nowMs (wrap-safe millis()).
    NoiseEvents update(float db, uint32_t nowMs);

    void resetStats();

    // Silence the warning beeps until the level returns to Quiet (BOOT
    // button). The next noisy episode beeps again.
    void silenceCurrentAlert();
    bool isSilenced() const { return _silenced; }
    // True while warning beeps are being produced (not silenced).
    bool isBeeping() const { return _beepIntervalMs != 0 && !_silenced; }

    NoiseLevel level() const { return _level; }
    float currentDb() const { return _currentDb; }
    float peakDb() const { return _peakDb; }
    float averageDb() const;  // energy average (Leq) over all samples
    uint32_t alertCount() const { return _alertCount; }
    uint32_t sampleCount() const { return _sampleCount; }
    bool hasAlerted() const { return _hasAlerted; }
    uint32_t lastAlertMs() const { return _lastAlertMs; }
    // Current gap between warning beeps (0 when not beeping).
    uint32_t beepIntervalMs() const { return _beepIntervalMs; }
    float beepLevelDb() const { return _beepDb; }
    // Level smoothed over ~1 s (the value shown on the display).
    float smoothedDb() const { return _beepDb; }

private:
    struct Timer {
        bool running = false;
        uint32_t sinceMs = 0;
    };

    static void track(Timer &timer, bool condition, uint32_t nowMs);
    bool held(const Timer &timer, uint32_t nowMs) const;

    NoiseConfig _config;
    NoiseLevel _level = NoiseLevel::Quiet;
    // _atLeast[1]: raw >= Moderate, _atLeast[2]: raw >= Loud.
    // _atMost[0]:  raw <= Quiet,    _atMost[1]:  raw <= Moderate.
    Timer _atLeast[3];
    Timer _atMost[3];
    float _currentDb = 0.0f;
    float _peakDb = 0.0f;
    double _energySum = 0.0;
    uint32_t _sampleCount = 0;
    uint32_t _alertCount = 0;
    bool _hasAlerted = false;
    uint32_t _lastAlertMs = 0;
    uint32_t _beepIntervalMs = 0;  // 0 = not beeping
    bool _silenced = false;
    uint32_t _lastBeepMs = 0;
    float _beepDb = 0.0f;          // smoothed level driving the beep rate
    bool _beepDbValid = false;
    uint32_t _lastUpdateMs = 0;
};

// E-paper refresh policy for the always-on session.
//   - A level change (reaching Moderate/Loud, or returning to Quiet) renders
//     right away. The sustain time already debounces the level.
//   - Otherwise the screen refreshes every refreshSec (60-300 s) so the dB
//     readout and footer stay current.
struct NoiseRenderInputs {
    bool hasRendered = false;
    NoiseLevel shownLevel = NoiseLevel::Quiet;
    NoiseLevel level = NoiseLevel::Quiet;
    uint32_t nowMs = 0;
    uint32_t lastRenderMs = 0;
    uint16_t refreshSec = kNoiseDefaultRefreshSec;
    bool force = false;
};
bool noiseShouldRender(const NoiseRenderInputs &in);

// Gap between warning beeps for a given level: 0 below Moderate, 3 s at
// Moderate, 1 s at Loud, 0.5 s from Loud + 10 dB (log-interpolated).
uint32_t noiseBeepIntervalMs(float db, const NoiseConfig &config);

// ─── Learn thresholds from a quiet room ───────────────────────────────────
// The device listens to the room for kNoiseLearnSeconds while it is as quiet
// as it should normally be, then sets
//   Moderate = round(90th percentile of the smoothed readings) + kNoiseLearnModerateMarginDb
//   Loud     = Moderate + kNoiseLearnLoudGapDb
// The 90th percentile ignores brief bumps (a cough, a chair) that make up
// less than 10% of the listening time.
constexpr uint16_t kNoiseLearnSeconds = 30;
constexpr int kNoiseLearnModerateMarginDb = 2;
constexpr int kNoiseLearnLoudGapDb = 4;

struct NoiseLearnResult {
    bool ok = false;
    float baselineDb = 0.0f;  // 90th percentile of the quiet readings
    int moderateDb = 0;
    int loudDb = 0;
};

// `readings` are smoothed dB values, one per sample window. `expected` is how
// many windows the listen should have produced; fewer than half (mic errors,
// beep blanking) fails.
NoiseLearnResult noiseLearnThresholds(const float *readings, size_t count, size_t expected);

