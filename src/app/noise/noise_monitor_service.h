#pragma once

// NoiseMonitorService — owns the audio codec while the Noise page is active.
//
// A dedicated FreeRTOS task reads 125 ms microphone windows, converts them to
// dB SPL, feeds NoiseMonitor (sustain/cooldown state machine) and plays the
// alert tone. Running sampling in its own task keeps measurement going while
// the main loop is blocked in a 15–20 s colour e-paper refresh.
//
// The web server and the display loop only read copies of NoiseLiveStatus, so
// there is a single owner of the codec at all times.

#include <stdint.h>

#include "app/noise/noise_monitor_model.h"

class IAudioCodec;

enum class NoiseLearnState : uint8_t { Idle = 0, Listening = 1, Done = 2, Failed = 3 };

struct NoiseLiveStatus {
    bool running = false;
    bool micOk = false;
    float currentDb = 0.0f;
    float smoothedDb = 0.0f;    // ~1 s smoothed level (what the display shows)
    NoiseLevel level = NoiseLevel::Quiet;
    float peakDb = 0.0f;
    float averageDb = 0.0f;
    uint32_t alertCount = 0;
    uint32_t sampleCount = 0;
    bool hasAlerted = false;
    uint32_t secondsSinceAlert = 0;  // valid when hasAlerted
    uint32_t uptimeSec = 0;
    uint32_t readErrors = 0;
    bool beeping = false;       // warning beeps active right now
    bool silenced = false;      // beeps silenced (BOOT) until the room is quiet
    uint32_t beepsPlayed = 0;   // tones the codec accepted
    uint32_t beepFailures = 0;  // tones the codec refused (I2S/codec not ready)
    // "Learn from a quiet room": state, seconds left while listening, and the
    // last result (thresholds it saved).
    NoiseLearnState learnState = NoiseLearnState::Idle;
    uint8_t learnSecondsLeft = 0;
    float learnBaselineDb = 0.0f;
    int learnModerateDb = 0;
    int learnLoudDb = 0;
    uint32_t learnSeq = 0;      // bumps each time a learn finishes
};

class NoiseMonitorService {
public:
    // Creates the state mutex. Touch noiseMonitorService() from the main task
    // before the web server starts so creation never races.
    NoiseMonitorService();

    // Power the codec and start sampling. Returns false if the codec is
    // missing or fails to start (status().micOk stays false).
    bool start(IAudioCodec *codec, const NoiseConfig &config);

    // Stop the task and power the codec down. Idempotent; blocks until the
    // task has released the codec (bounded by one sample window).
    void stop();

    bool isRunning() const;

    // Thread-safe: the task picks the new thresholds up on its next window.
    void applyConfig(const NoiseConfig &config);
    NoiseConfig config() const;

    // Thread-safe snapshot for the display loop and the web API.
    NoiseLiveStatus status() const;

    // Ask the task to play the alert tone once (web "Test beep"). Returns false
    // when the monitor is not running.
    bool requestTestBeep();

    // Clear peak/average/alert counters (USER long press on the device).
    void requestStatsReset();

    // Listen for kNoiseLearnSeconds (beeps muted), then save Moderate/Loud
    // thresholds just above the room's quiet level. Returns false when the
    // monitor is not running or a learn is already in progress.
    bool requestLearnQuiet();

    // Silence the current warning beeps until the level returns to Quiet.
    void requestSilence();
    // GPIO polled by the sampling task (core 0) to silence beeps: works even
    // while the main loop is blocked in a ~27 s e-paper refresh. -1 = none.
    void setSilenceButtonPin(int pin);
    // millis() of the last silence (button or request); 0 = never.
    static uint32_t lastSilenceMs();

    // Monotonic counter bumped whenever noise settings are saved via the web
    // API, so loops holding a config copy know to reload it.
    static uint32_t settingsGeneration();
    static void bumpSettingsGeneration();
};

NoiseMonitorService &noiseMonitorService();
