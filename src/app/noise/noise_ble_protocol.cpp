#include "noise_ble_protocol.h"

#include <cmath>

namespace {
int16_t tenths(float db) {
    if (!std::isfinite(db)) {
        return 0;
    }
    const float scaled = std::round(db * 10.0f);
    if (scaled > 32767.0f) return 32767;
    if (scaled < -32768.0f) return -32768;
    return static_cast<int16_t>(scaled);
}

uint8_t clampU8(int value) {
    return static_cast<uint8_t>(value < 0 ? 0 : (value > 255 ? 255 : value));
}

void putU16(uint8_t *p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>(v >> 8);
}
}  // namespace

size_t encodeNoiseBleLive(const NoiseBleLiveInput &in, uint8_t *out, size_t len) {
    if (out == nullptr || len < kNoiseBleLiveSize) {
        return 0;
    }
    uint8_t flags = 0;
    if (in.running) flags |= kNoiseBleFlagRunning;
    if (in.micOk) flags |= kNoiseBleFlagMicOk;
    if (in.hasReading) flags |= kNoiseBleFlagHasReading;
    if (in.beeping) flags |= kNoiseBleFlagBeeping;
    if (in.silenced) flags |= kNoiseBleFlagSilenced;
    if (in.hasAlerted) flags |= kNoiseBleFlagHasAlerted;

    out[0] = kNoiseBleLiveVersion;
    out[1] = static_cast<uint8_t>(in.level);
    out[2] = flags;
    out[3] = clampU8(in.moderateDb);
    out[4] = clampU8(in.loudDb);
    putU16(out + 5, static_cast<uint16_t>(tenths(in.currentDb)));
    putU16(out + 7, static_cast<uint16_t>(tenths(in.smoothedDb)));
    putU16(out + 9, static_cast<uint16_t>(tenths(in.peakDb)));
    putU16(out + 11, static_cast<uint16_t>(tenths(in.averageDb)));
    putU16(out + 13, static_cast<uint16_t>(in.alertCount > 0xFFFF ? 0xFFFF : in.alertCount));
    uint16_t since = kNoiseBleNoAlert;
    if (in.hasAlerted) {
        since = static_cast<uint16_t>(in.secondsSinceAlert >= kNoiseBleNoAlert
                                          ? kNoiseBleNoAlert - 1
                                          : in.secondsSinceAlert);
    }
    putU16(out + 15, since);
    out[17] = in.learnState;
    out[18] = in.learnSecondsLeft;
    return kNoiseBleLiveSize;
}

uint32_t noiseBlePasskeyFromRandom(uint32_t random) {
    return 100000u + (random % 900000u);
}
