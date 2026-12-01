#include "noise_monitor_model.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {
template <typename T>
T clampValue(T value, T lo, T hi) {
    return value < lo ? lo : (value > hi ? hi : value);
}

std::string sanitizeMessage(const std::string &text) {
    std::string out;
    out.reserve(std::min(text.size(), kNoiseMaxMessageLength));
    for (char c : text) {
        if (out.size() >= kNoiseMaxMessageLength) {
            break;
        }
        // The e-paper font is the 7-bit GFX default; keep printable ASCII.
        if (c >= 0x20 && c < 0x7F) {
            out.push_back(c);
        }
    }
    const size_t first = out.find_first_not_of(' ');
    if (first == std::string::npos) {
        return std::string();
    }
    const size_t last = out.find_last_not_of(' ');
    return out.substr(first, last - first + 1);
}
}  // namespace

NoiseConfig normalizeNoiseConfig(const NoiseConfig &config) {
    NoiseConfig clean = config;
    if (clean.mode != NoiseMode::AlwaysOn && clean.mode != NoiseMode::Periodic) {
        clean.mode = NoiseMode::AlwaysOn;
    }
    clean.moderateDb = clampValue(clean.moderateDb, kNoiseDbMin, kNoiseDbMax - 1);
    clean.loudDb = clampValue(clean.loudDb, kNoiseDbMin + 1, kNoiseDbMax);
    if (clean.loudDb <= clean.moderateDb) {
        clean.loudDb = std::min(clean.moderateDb + 1, kNoiseDbMax);
        if (clean.loudDb <= clean.moderateDb) {
            clean.moderateDb = clean.loudDb - 1;
        }
    }
    clean.sustainSec = std::min(clean.sustainSec, kNoiseMaxSustainSec);
    clean.cooldownSec = std::min(clean.cooldownSec, kNoiseMaxCooldownSec);
    clean.beepVolume = std::min<uint8_t>(clean.beepVolume, 100);
    clean.calibrationDb =
        clampValue(clean.calibrationDb, kNoiseMinCalibrationDb, kNoiseMaxCalibrationDb);
    clean.periodicMinutes =
        clampValue<uint16_t>(clean.periodicMinutes, 1, kNoiseMaxPeriodicMinutes);
    clean.periodicSampleSec = clampValue(clean.periodicSampleSec, kNoiseMinPeriodicSampleSec,
                                         kNoiseMaxPeriodicSampleSec);
    clean.refreshSec = clampValue(clean.refreshSec, kNoiseMinRefreshSec, kNoiseMaxRefreshSec);
    clean.loudMessage = sanitizeMessage(clean.loudMessage);
    return clean;
}

const char *noiseLevelName(NoiseLevel level) {
    switch (level) {
        case NoiseLevel::Quiet: return "QUIET";
        case NoiseLevel::Moderate: return "MODERATE";
        case NoiseLevel::Loud: return "LOUD";
    }
    return "QUIET";
}

const char *noiseModeName(NoiseMode mode) {
    return mode == NoiseMode::Periodic ? "periodic" : "always-on";
}

bool parseNoiseMode(const std::string &text, NoiseMode &out) {
    if (text == "always-on" || text == "0") {
        out = NoiseMode::AlwaysOn;
        return true;
    }
    if (text == "periodic" || text == "1") {
        out = NoiseMode::Periodic;
        return true;
    }
    return false;
}

float dbfsFromRms(double rms) {
    if (!(rms > 0.0)) {
        return kNoiseFloorDbfs;
    }
    const double db = 20.0 * std::log10(rms);
    return static_cast<float>(std::max<double>(db, kNoiseFloorDbfs));
}

float splFromDbfs(float dbfs, int calibrationDb) {
    return std::max(0.0f, dbfs + static_cast<float>(calibrationDb));
}

NoiseLevel classifyNoiseLevel(float db, const NoiseConfig &config, NoiseLevel current,
                              float hysteresisDb) {
    const float moderate = static_cast<float>(config.moderateDb);
    const float loud = static_cast<float>(config.loudDb);
    // Thresholds at or below the committed level get the hysteresis margin so
    // a reading hovering on a boundary does not flap between levels.
    const float loudCut = current == NoiseLevel::Loud ? loud - hysteresisDb : loud;
    const float moderateCut = current != NoiseLevel::Quiet ? moderate - hysteresisDb : moderate;
    if (db >= loudCut) {
        return NoiseLevel::Loud;
    }
    if (db >= moderateCut) {
        return NoiseLevel::Moderate;
    }
    return NoiseLevel::Quiet;
}

NoiseMonitor::NoiseMonitor(const NoiseConfig &config) : _config(normalizeNoiseConfig(config)) {}

void NoiseMonitor::setConfig(const NoiseConfig &config) {
    _config = normalizeNoiseConfig(config);
}

void NoiseMonitor::track(Timer &timer, bool condition, uint32_t nowMs) {
    if (!condition) {
        timer.running = false;
        return;
    }
    if (!timer.running) {
        timer.running = true;
        timer.sinceMs = nowMs;
    }
}

bool NoiseMonitor::held(const Timer &timer, uint32_t nowMs) const {
    return timer.running &&
           nowMs - timer.sinceMs >= static_cast<uint32_t>(_config.sustainSec) * 1000UL;
}

NoiseEvents NoiseMonitor::update(float db, uint32_t nowMs) {
    NoiseEvents events;
    if (!std::isfinite(db)) {
        return events;
    }
    _currentDb = db;
    if (_sampleCount == 0 || db > _peakDb) {
        _peakDb = db;
    }
    _energySum += std::pow(10.0, static_cast<double>(db) / 10.0);
    ++_sampleCount;

    // Smoothed level (exponential, ~1 s time constant): what the display and
    // apps show, what drives the beep rate, and what the level is judged on.
    if (!_beepDbValid) {
        _beepDb = db;
        _beepDbValid = true;
    } else {
        const uint32_t dtMs = nowMs - _lastUpdateMs;
        const float alpha = std::min(1.0f, static_cast<float>(dtMs) /
                                               static_cast<float>(kNoiseBeepSmoothingMs));
        _beepDb += alpha * (db - _beepDb);
    }
    _lastUpdateMs = nowMs;

    // Judge the level on the smoothed reading rounded the way it is shown,
    // with no hysteresis band: "35 dB" with Moderate at 36 is Quiet. The
    // sustain time is what keeps the level from flickering at a threshold.
    const NoiseLevel raw =
        classifyNoiseLevel(std::round(_beepDb), _config, _level, kNoiseHysteresisDb);
    const uint8_t rawIndex = static_cast<uint8_t>(raw);
    track(_atLeast[1], rawIndex >= 1, nowMs);
    track(_atLeast[2], rawIndex >= 2, nowMs);
    track(_atMost[0], rawIndex <= 0, nowMs);
    track(_atMost[1], rawIndex <= 1, nowMs);

    NoiseLevel next = _level;
    switch (_level) {
        case NoiseLevel::Quiet:
            if (held(_atLeast[2], nowMs)) {
                next = NoiseLevel::Loud;
            } else if (held(_atLeast[1], nowMs)) {
                next = NoiseLevel::Moderate;
            }
            break;
        case NoiseLevel::Moderate:
            if (held(_atLeast[2], nowMs)) {
                next = NoiseLevel::Loud;
            } else if (held(_atMost[0], nowMs)) {
                next = NoiseLevel::Quiet;
            }
            break;
        case NoiseLevel::Loud:
            if (held(_atMost[0], nowMs)) {
                next = NoiseLevel::Quiet;
            } else if (held(_atMost[1], nowMs)) {
                next = NoiseLevel::Moderate;
            }
            break;
    }

    if (next != _level) {
        _level = next;
        events.levelChanged = true;
        // With a hysteresis band, classification depends on the committed
        // level, so sustain timing restarts relative to the new level.
        // Without one (the default) the timers stay valid: a sudden loud
        // noise passing through Moderate must not restart the Loud timer.
        if (kNoiseHysteresisDb > 0.0f) {
            for (Timer &timer : _atLeast) timer.running = false;
            for (Timer &timer : _atMost) timer.running = false;
        }
    }

    if (_level == NoiseLevel::Loud) {
        const uint32_t cooldownMs = static_cast<uint32_t>(_config.cooldownSec) * 1000UL;
        const bool enteringLoud = events.levelChanged;
        const bool cooledDown = !_hasAlerted || nowMs - _lastAlertMs >= cooldownMs;
        // Entering Loud alerts only once the cooldown since the previous alert
        // has elapsed; staying Loud re-alerts every cooldown period (never when
        // the cooldown is 0, which means "alert once per Loud episode").
        if ((enteringLoud && cooledDown) || (!enteringLoud && cooldownMs > 0 && cooledDown)) {
            events.alert = true;  // counted only; beeping is the warning cadence below
            _hasAlerted = true;
            _lastAlertMs = nowMs;
            ++_alertCount;
        }
    }

    // Warning beeps while the committed level is Moderate or Loud: first beep
    // right away, then the gap follows the smoothed level (louder = faster).
    // A rising level shortens the wait immediately.
    if (_level != NoiseLevel::Quiet && _config.beepEnabled) {
        // Committed Moderate/Loud can briefly sit below the threshold
        // (hysteresis, smoothing): keep the slowest cadence there. While
        // still Moderate, never go faster than the Loud cadence.
        uint32_t interval = noiseBeepIntervalMs(_beepDb, _config);
        if (interval == 0) {
            interval = kNoiseBeepModerateIntervalMs;
        }
        if (_level == NoiseLevel::Moderate) {
            interval = std::max<uint32_t>(interval, kNoiseBeepLoudIntervalMs);
        }
        if (!_silenced && (_beepIntervalMs == 0 || nowMs - _lastBeepMs >= interval)) {
            events.beep = true;
            _lastBeepMs = nowMs;
        }
        _beepIntervalMs = interval;
    } else {
        _beepIntervalMs = 0;
    }
    if (_level == NoiseLevel::Quiet) {
        _silenced = false;  // episode over: the next one beeps again
    }
    return events;
}

void NoiseMonitor::silenceCurrentAlert() {
    if (_level != NoiseLevel::Quiet) {
        _silenced = true;
    }
}

void NoiseMonitor::resetStats() {
    _peakDb = _currentDb;
    _energySum = 0.0;
    _sampleCount = 0;
    _alertCount = 0;
}

float NoiseMonitor::averageDb() const {
    if (_sampleCount == 0) {
        return 0.0f;
    }
    return static_cast<float>(10.0 * std::log10(_energySum / static_cast<double>(_sampleCount)));
}

uint32_t noiseBeepIntervalMs(float db, const NoiseConfig &config) {
    const float moderate = static_cast<float>(config.moderateDb);
    const float loud = static_cast<float>(config.loudDb);
    if (!std::isfinite(db) || db < moderate) {
        return 0;
    }
    // Log-interpolate so each dB step changes the cadence by the same ratio.
    auto lerpLog = [](float fromMs, float toMs, float t) {
        t = std::min(1.0f, std::max(0.0f, t));
        return fromMs * std::pow(toMs / fromMs, t);
    };
    float ms;
    if (db < loud) {
        ms = lerpLog(static_cast<float>(kNoiseBeepModerateIntervalMs),
                     static_cast<float>(kNoiseBeepLoudIntervalMs), (db - moderate) / (loud - moderate));
    } else {
        ms = lerpLog(static_cast<float>(kNoiseBeepLoudIntervalMs),
                     static_cast<float>(kNoiseBeepMinIntervalMs),
                     (db - loud) / kNoiseBeepFastestAboveLoudDb);
    }
    return static_cast<uint32_t>(ms + 0.5f);
}

bool noiseShouldRender(const NoiseRenderInputs &in) {
    if (!in.hasRendered || in.force || in.level != in.shownLevel) {
        return true;
    }
    const uint32_t refreshMs = static_cast<uint32_t>(in.refreshSec) * 1000UL;
    return in.nowMs - in.lastRenderMs >= refreshMs;
}

NoiseLearnResult noiseLearnThresholds(const float *readings, size_t count, size_t expected) {
    NoiseLearnResult result;
    if (readings == nullptr || count == 0 || count * 2 < expected) {
        return result;
    }
    std::vector<float> sorted;
    sorted.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        if (std::isfinite(readings[i])) sorted.push_back(readings[i]);
    }
    if (sorted.empty() || sorted.size() * 2 < expected) {
        return result;
    }
    std::sort(sorted.begin(), sorted.end());
    const size_t index = std::min(sorted.size() - 1, (sorted.size() * 9) / 10);
    result.baselineDb = sorted[index];
    const int moderate = clampValue(static_cast<int>(std::lround(result.baselineDb)) +
                                        kNoiseLearnModerateMarginDb,
                                    kNoiseDbMin, kNoiseDbMax - 1);
    result.moderateDb = moderate;
    result.loudDb = std::min(moderate + kNoiseLearnLoudGapDb, kNoiseDbMax);
    result.ok = true;
    return result;
}

