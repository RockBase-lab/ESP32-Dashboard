#pragma once

#include <stdint.h>

// IAudioCodec — microphone level + simple tone output.
//
// Implemented by boards that carry an audio codec (NM-EPD-420 family: ES8311
// with analog MEMS mic and a speaker amplifier). The codec is powered DOWN
// until begin() and must be powered down again by end(); callers own the
// power lifetime exactly like ISensor.
//
// Threading: after begin(), readRms() and playTone() must be called from a
// single task (the noise sampling task). They block for the requested window.
class IAudioCodec {
public:
    virtual ~IAudioCodec() = default;

    // Power the codec, configure it over I2C and start the I2S clocks.
    // Returns false (with the codec powered back down) on failure.
    virtual bool begin() = 0;

    // Stop I2S, power the codec and amplifier down, release the pins. Idempotent.
    virtual void end() = 0;

    virtual bool isReady() const = 0;

    // Capture windowMs of microphone audio and return its RMS normalized to
    // full scale (0..1), DC removed. Returns false on an I2S read failure.
    virtual bool readRms(uint32_t windowMs, double &rmsOut) = 0;

    // Play a sine tone through the speaker amplifier. volumePct 0..100.
    virtual bool playTone(uint16_t frequencyHz, uint16_t durationMs, uint8_t volumePct) = 0;
};
