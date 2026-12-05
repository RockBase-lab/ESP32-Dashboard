#include "noise_monitor_service.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <string>
#include <vector>

#include "app/noise/noise_config_api.h"
#include "drivers/audio/IAudioCodec.h"
#include "utils/logger.h"

namespace {
constexpr const char *TAG_NOISE = "NoiseSvc";
constexpr uint32_t kWindowMs = 125;
// Ignore the microphone while (and shortly after) our own tone plays so the
// beep cannot re-trigger the Loud state it is announcing.
constexpr uint32_t kBeepBlankingMs = 400;
constexpr uint16_t kBeepHz = 2000;
constexpr uint16_t kBeepMs = 160;
constexpr uint16_t kBeepGapMs = 90;
// Escalating Loud beeps are single short tones (they can repeat every
// kNoiseBeepMinIntervalMs), with a shorter mic blanking window so readings
// still arrive between beeps and the level can drop back out of Loud.
constexpr uint16_t kEscalatingBeepMs = 90;
constexpr uint32_t kEscalatingBlankingMs = 200;
constexpr uint32_t kTaskStackBytes = 6144;
constexpr UBaseType_t kTaskPriority = 3;
constexpr BaseType_t kTaskCore = 0;  // Arduino loop runs on core 1

struct ServiceState {
    SemaphoreHandle_t mutex = nullptr;
    TaskHandle_t task = nullptr;
    IAudioCodec *codec = nullptr;
    volatile bool stopRequested = false;
    volatile bool taskDone = true;
    // Guarded by mutex:
    NoiseConfig config;
    bool configDirty = false;
    bool testBeep = false;
    bool resetStats = false;
    bool silenceRequested = false;
    bool learnRequested = false;
    NoiseLiveStatus status;
    uint32_t startedMs = 0;
};

ServiceState g;
// Beep diagnostics, surfaced in NoiseLiveStatus (written by the sampling task).
volatile uint32_t gBeepsPlayed = 0;
volatile int gSilencePin = -1;
volatile uint32_t gLastSilenceMs = 0;
volatile uint32_t gBeepFailures = 0;

void countTone(bool ok) {
    if (ok) {
        ++gBeepsPlayed;
    } else {
        ++gBeepFailures;
    }
}
volatile uint32_t gSettingsGeneration = 0;

void ensureMutex() {
    if (!g.mutex) {
        g.mutex = xSemaphoreCreateMutex();
    }
}

class Lock {
public:
    Lock() { xSemaphoreTake(g.mutex, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(g.mutex); }
};

void playAlert(IAudioCodec &codec, uint8_t volume) {
    const bool first = codec.playTone(kBeepHz, kBeepMs, volume);
    countTone(first);
    delay(kBeepGapMs);
    const bool second = codec.playTone(kBeepHz, kBeepMs, volume);
    countTone(second);
    log_i(TAG_NOISE, "alert beep: volume=%u%% played=%d/%d", static_cast<unsigned>(volume),
          first ? 1 : 0, second ? 1 : 0);
}

// Saving settings needs more stack than the sampling task has (NVS +
// ArduinoJson), so a short-lived task applies the learned thresholds.
void applyLearnedTask(void *arg) {
    NoiseLearnResult *res = static_cast<NoiseLearnResult *>(arg);
    char patch[64];
    snprintf(patch, sizeof(patch), "{\"moderateDb\":%d,\"loudDb\":%d}", res->moderateDb,
             res->loudDb);
    NoiseConfig saved;
    String error;
    const bool ok = applyNoiseConfigPatch(patch, saved, error);
    {
        Lock lock;
        NoiseLiveStatus &s = g.status;
        s.learnState = ok ? NoiseLearnState::Done : NoiseLearnState::Failed;
        s.learnBaselineDb = res->baselineDb;
        s.learnModerateDb = res->moderateDb;
        s.learnLoudDb = res->loudDb;
        s.learnSecondsLeft = 0;
        ++s.learnSeq;
    }
    log_i(TAG_NOISE, "learned quiet room: baseline %.1f dB -> moderate %d, loud %d (%s)",
          res->baselineDb, res->moderateDb, res->loudDb, ok ? "saved" : error.c_str());
    delete res;
    vTaskDelete(nullptr);
}

void finishLearn(const std::vector<float> &readings) {
    const size_t expected = (kNoiseLearnSeconds * 1000UL) / kWindowMs;
    const NoiseLearnResult result = noiseLearnThresholds(readings.data(), readings.size(), expected);
    if (!result.ok) {
        log_w(TAG_NOISE, "quiet-room learn failed: %u of %u readings",
              static_cast<unsigned>(readings.size()), static_cast<unsigned>(expected));
        Lock lock;
        g.status.learnState = NoiseLearnState::Failed;
        g.status.learnSecondsLeft = 0;
        ++g.status.learnSeq;
        return;
    }
    NoiseLearnResult *copy = new NoiseLearnResult(result);
    if (xTaskCreate(applyLearnedTask, "noise_learn", 8192, copy, 2, nullptr) != pdPASS) {
        delete copy;
        Lock lock;
        g.status.learnState = NoiseLearnState::Failed;
        g.status.learnSecondsLeft = 0;
        ++g.status.learnSeq;
    }
}

// The codec's mic path needs a moment after start before readings are real.
// Windows in that time read far too low (about 12 dB) and would seed the
// smoothed level and the first screen refresh.
constexpr uint32_t kStartupSettleMs = 1500;

void samplingTask(void *) {
    IAudioCodec *codec = g.codec;
    const uint32_t taskStartMs = millis();
    NoiseConfig config;
    {
        Lock lock;
        config = g.config;
        g.configDirty = false;
    }
    NoiseMonitor monitor(config);
    uint32_t blankUntilMs = 0;
    bool blanking = false;
    uint32_t readErrors = 0;
    bool learning = false;
    uint32_t learnStartMs = 0;
    std::vector<float> learnReadings;

    while (!g.stopRequested) {
        bool doTestBeep = false;
        bool doReset = false;
        bool doSilence = false;
        {
            Lock lock;
            if (g.configDirty) {
                config = g.config;
                monitor.setConfig(config);
                g.configDirty = false;
            }
            doTestBeep = g.testBeep;
            doReset = g.resetStats;
            doSilence = g.silenceRequested;
            if (g.learnRequested && !learning) {
                learning = true;
                learnStartMs = millis();
                learnReadings.clear();
                learnReadings.reserve((kNoiseLearnSeconds * 1000UL) / kWindowMs + 8);
                g.status.learnState = NoiseLearnState::Listening;
                g.status.learnSecondsLeft = kNoiseLearnSeconds;
                log_i(TAG_NOISE, "listening to the quiet room for %u s",
                      static_cast<unsigned>(kNoiseLearnSeconds));
            }
            g.learnRequested = false;
            g.testBeep = false;
            g.resetStats = false;
            g.silenceRequested = false;
        }
        const int silencePin = gSilencePin;
        if (silencePin >= 0 && monitor.isBeeping() && digitalRead(silencePin) == LOW) {
            doSilence = true;
        }
        if (doSilence && monitor.isBeeping()) {
            monitor.silenceCurrentAlert();
            gLastSilenceMs = millis() | 1U;  // never 0
            log_i(TAG_NOISE, "warning beeps silenced until the room is quiet");
        }
        if (doReset) {
            monitor.resetStats();
        }
        if (doTestBeep) {
            playAlert(*codec, config.beepVolume);
            blanking = true;
            blankUntilMs = millis() + kBeepBlankingMs;
        }

        double rms = 0.0;
        if (!codec->readRms(kWindowMs, rms)) {
            ++readErrors;
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        const uint32_t nowMs = millis();
        if (blanking && static_cast<int32_t>(nowMs - blankUntilMs) < 0) {
            continue;
        }
        blanking = false;

        const float db = splFromDbfs(dbfsFromRms(rms), config.calibrationDb);
        if (nowMs - taskStartMs < kStartupSettleMs) {
            log_i(TAG_NOISE, "startup window ignored (%.1f dB)", db);
            continue;
        }
        const NoiseEvents events = monitor.update(db, nowMs);
        if (events.levelChanged) {
            log_i(TAG_NOISE, "level -> %s (%.1f dB)", noiseLevelName(monitor.level()), db);
        }
        if (learning) {
            learnReadings.push_back(monitor.smoothedDb());
            const uint32_t elapsed = nowMs - learnStartMs;
            if (elapsed >= kNoiseLearnSeconds * 1000UL) {
                learning = false;
                finishLearn(learnReadings);
                learnReadings.clear();
                learnReadings.shrink_to_fit();
            } else {
                Lock lock;
                g.status.learnSecondsLeft =
                    static_cast<uint8_t>((kNoiseLearnSeconds * 1000UL - elapsed + 999) / 1000UL);
            }
        }
        // No warning beeps while learning: the room should stay as quiet as
        // it normally is (and the mic is blanked around each beep).
        if (events.beep && !learning) {
            countTone(codec->playTone(kBeepHz, kEscalatingBeepMs, config.beepVolume));
            blanking = true;
            blankUntilMs = millis() + kEscalatingBlankingMs;
        }

        Lock lock;
        NoiseLiveStatus &s = g.status;
        s.running = true;
        s.micOk = true;
        s.currentDb = monitor.currentDb();
        s.smoothedDb = monitor.smoothedDb();
        s.level = monitor.level();
        s.peakDb = monitor.peakDb();
        s.averageDb = monitor.averageDb();
        s.alertCount = monitor.alertCount();
        s.sampleCount = monitor.sampleCount();
        s.hasAlerted = monitor.hasAlerted();
        s.secondsSinceAlert = monitor.hasAlerted() ? (nowMs - monitor.lastAlertMs()) / 1000UL : 0;
        s.uptimeSec = (nowMs - g.startedMs) / 1000UL;
        s.readErrors = readErrors;
        s.beeping = monitor.isBeeping();
        s.silenced = monitor.isSilenced();
        s.beepsPlayed = gBeepsPlayed;
        s.beepFailures = gBeepFailures;
    }

    g.taskDone = true;
    vTaskDelete(nullptr);
}
}  // namespace

NoiseMonitorService::NoiseMonitorService() {
    ensureMutex();
}

bool NoiseMonitorService::start(IAudioCodec *codec, const NoiseConfig &config) {
    ensureMutex();
    if (isRunning()) {
        applyConfig(config);
        return true;
    }
    {
        Lock lock;
        g.status = NoiseLiveStatus();
        g.config = normalizeNoiseConfig(config);
        g.configDirty = false;
        g.testBeep = false;
        g.resetStats = false;
        g.learnRequested = false;
    }
    if (!codec) {
        log_w(TAG_NOISE, "no audio codec on this board");
        return false;
    }
    if (!codec->begin()) {
        log_e(TAG_NOISE, "microphone start failed");
        return false;
    }
    g.codec = codec;
    g.stopRequested = false;
    g.taskDone = false;
    g.startedMs = millis();
    {
        Lock lock;
        g.status.running = true;
        g.status.micOk = true;
    }
    const BaseType_t created = xTaskCreatePinnedToCore(samplingTask, "noise", kTaskStackBytes,
                                                       nullptr, kTaskPriority, &g.task, kTaskCore);
    if (created != pdPASS) {
        log_e(TAG_NOISE, "sampling task create failed");
        g.taskDone = true;
        g.task = nullptr;
        codec->end();
        g.codec = nullptr;
        Lock lock;
        g.status = NoiseLiveStatus();
        return false;
    }
    log_i(TAG_NOISE, "started (%s, moderate=%d loud=%d sustain=%us cooldown=%us)",
          noiseModeName(config.mode), config.moderateDb, config.loudDb,
          static_cast<unsigned>(config.sustainSec), static_cast<unsigned>(config.cooldownSec));
    return true;
}

void NoiseMonitorService::stop() {
    ensureMutex();
    if (!g.codec) {
        return;
    }
    g.stopRequested = true;
    const uint32_t startMs = millis();
    // One window (125 ms) plus a possible alert tone (~0.5 s) bounds the wait.
    while (!g.taskDone && millis() - startMs < 3000UL) {
        delay(10);
    }
    if (!g.taskDone && g.task) {
        log_w(TAG_NOISE, "sampling task did not exit; deleting");
        vTaskDelete(g.task);
        g.taskDone = true;
    }
    g.task = nullptr;
    g.codec->end();
    g.codec = nullptr;
    {
        Lock lock;
        g.status.running = false;
    }
    log_i(TAG_NOISE, "stopped");
}

bool NoiseMonitorService::isRunning() const {
    return g.codec != nullptr && !g.taskDone;
}

void NoiseMonitorService::applyConfig(const NoiseConfig &config) {
    ensureMutex();
    Lock lock;
    g.config = normalizeNoiseConfig(config);
    g.configDirty = true;
}

NoiseConfig NoiseMonitorService::config() const {
    ensureMutex();
    Lock lock;
    return g.config;
}

NoiseLiveStatus NoiseMonitorService::status() const {
    ensureMutex();
    Lock lock;
    return g.status;
}

bool NoiseMonitorService::requestTestBeep() {
    ensureMutex();
    if (!isRunning()) {
        return false;
    }
    Lock lock;
    g.testBeep = true;
    return true;
}

bool NoiseMonitorService::requestLearnQuiet() {
    ensureMutex();
    if (!isRunning()) {
        return false;
    }
    Lock lock;
    if (g.status.learnState == NoiseLearnState::Listening || g.learnRequested) {
        return false;
    }
    g.learnRequested = true;
    return true;
}

void NoiseMonitorService::requestSilence() {
    ensureMutex();
    Lock lock;
    g.silenceRequested = true;
}

void NoiseMonitorService::setSilenceButtonPin(int pin) {
    gSilencePin = pin;
}

uint32_t NoiseMonitorService::lastSilenceMs() {
    return gLastSilenceMs;
}

void NoiseMonitorService::requestStatsReset() {
    ensureMutex();
    Lock lock;
    g.resetStats = true;
}

uint32_t NoiseMonitorService::settingsGeneration() {
    return gSettingsGeneration;
}

void NoiseMonitorService::bumpSettingsGeneration() {
    gSettingsGeneration = gSettingsGeneration + 1;
}

NoiseMonitorService &noiseMonitorService() {
    static NoiseMonitorService service;
    return service;
}
