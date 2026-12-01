#pragma once

// BLE protocol shared with the Android app (mobile/noise_monitor_app).
// The byte layout is documented in docs/ble-protocol.md; keep both in sync.

#include <stddef.h>
#include <stdint.h>

#include "app/noise/noise_monitor_model.h"

// 128-bit UUIDs, one random base with the 16-bit slot varying.
#define NOISE_BLE_SERVICE_UUID  "7a1e0001-5c3b-4f2a-9d1e-6b8c4e2f9a10"
#define NOISE_BLE_LIVE_UUID     "7a1e0002-5c3b-4f2a-9d1e-6b8c4e2f9a10"  // read, notify (1 Hz)
#define NOISE_BLE_CONFIG_UUID   "7a1e0003-5c3b-4f2a-9d1e-6b8c4e2f9a10"  // read, write (paired)
#define NOISE_BLE_LIMITS_UUID   "7a1e0004-5c3b-4f2a-9d1e-6b8c4e2f9a10"  // read
#define NOISE_BLE_COMMAND_UUID  "7a1e0005-5c3b-4f2a-9d1e-6b8c4e2f9a10"  // write (paired)
#define NOISE_BLE_RESULT_UUID   "7a1e0006-5c3b-4f2a-9d1e-6b8c4e2f9a10"  // read, notify

constexpr uint8_t kNoiseBleLiveVersion = 1;
// 17 bytes in the first release; 2 learn bytes appended since (clients
// accept longer packets, so the version stays 1).
constexpr size_t kNoiseBleLiveSize = 19;

// Live status flags (byte 2).
constexpr uint8_t kNoiseBleFlagRunning = 0x01;
constexpr uint8_t kNoiseBleFlagMicOk = 0x02;
constexpr uint8_t kNoiseBleFlagHasReading = 0x04;
constexpr uint8_t kNoiseBleFlagBeeping = 0x08;
constexpr uint8_t kNoiseBleFlagSilenced = 0x10;
constexpr uint8_t kNoiseBleFlagHasAlerted = 0x20;

// "Seconds since last alert" when there has been none.
constexpr uint16_t kNoiseBleNoAlert = 0xFFFF;

// Command characteristic: one byte.
enum class NoiseBleCommand : uint8_t {
    Silence = 1,
    ResetStats = 2,
    TestBeep = 3,
    LearnQuiet = 4,  // listen 30 s, then set thresholds above the quiet level
};

struct NoiseBleLiveInput {
    bool running = false;
    bool micOk = false;
    bool hasReading = false;
    bool beeping = false;
    bool silenced = false;
    bool hasAlerted = false;
    NoiseLevel level = NoiseLevel::Quiet;
    float currentDb = 0.0f;
    float smoothedDb = 0.0f;
    float peakDb = 0.0f;
    float averageDb = 0.0f;
    uint32_t alertCount = 0;
    uint32_t secondsSinceAlert = 0;
    int moderateDb = kNoiseDefaultModerateDb;
    int loudDb = kNoiseDefaultLoudDb;
    uint8_t learnState = 0;        // 0 idle, 1 listening, 2 done, 3 failed
    uint8_t learnSecondsLeft = 0;
};

// Little-endian packet, fits one notification at the default 23-byte MTU:
//   0 u8 version  1 u8 level  2 u8 flags  3 u8 moderateDb  4 u8 loudDb
//   5 i16 currentDb x10  7 i16 smoothedDb x10  9 i16 peakDb x10
//   11 i16 averageDb x10  13 u16 alertCount  15 u16 secondsSinceAlert
//   17 u8 learnState  18 u8 learnSecondsLeft
// Returns the number of bytes written (kNoiseBleLiveSize) or 0 if `len` is
// too small.
size_t encodeNoiseBleLive(const NoiseBleLiveInput &in, uint8_t *out, size_t len);

// Six-digit pairing passkey from a random 32-bit value (100000-999999).
uint32_t noiseBlePasskeyFromRandom(uint32_t random);
