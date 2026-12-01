#pragma once

// ES8311 microphone + speaker driver for the NM-EPD-420 board family.
//
// Hardware (shared by nm-display-420, nm-epd-420-4c, nm-epd-420-bw):
//   ES8311 on I2C (SDA=39, SCL=38, addr 0x18), power-gated by CODEC_EN (IO44).
//   I2S: MCLK=21, SCLK=15, LRCK=17, ASDOUT=16 (codec→ESP), DSIN=18 (ESP→codec).
//   Speaker amplifier enable PA_CTRL (IO41).
//
// The ESP32-S3 is the I2S master and drives MCLK = 256 × fs; the codec runs
// in slave mode at 16 kHz / 16-bit Philips I2S. The register sequence follows
// Espressif's esp-bsp es8311 component (init → clock → format → mic config).

#include <stdint.h>

#include "drivers/audio/IAudioCodec.h"

struct Es8311Pins {
    int sda;
    int scl;
    int codecEnable;   // HIGH = codec powered
    int ampEnable;     // HIGH = speaker amplifier on
    int mclk;
    int bclk;
    int lrck;
    int dataOut;       // ESP → codec (DSIN)
    int dataIn;        // codec → ESP (ASDOUT)
    int i2cAuxPower;   // optional rail some boards need for I2C pull-ups (-1 = none)
};

class Es8311Audio final : public IAudioCodec {
public:
    explicit Es8311Audio(const Es8311Pins &pins) : _pins(pins) {}

    bool begin() override;
    void end() override;
    bool isReady() const override { return _ready; }
    bool readRms(uint32_t windowMs, double &rmsOut) override;
    bool playTone(uint16_t frequencyHz, uint16_t durationMs, uint8_t volumePct) override;

    static constexpr uint32_t kSampleRate = 16000;

private:
    bool configureCodec();
    bool startI2s();
    void stopI2s();
    void releasePins();

    Es8311Pins _pins;
    bool _ready = false;
    bool _auxPowerRaised = false;
    // Speaker amplifier: warmed up once, kept on between beeps (its soft-start
    // otherwise swallows short tones), switched off after kAmpIdleOffMs.
    bool _ampOn = false;
    uint32_t _lastToneEndMs = 0;
    bool _wireActive = false;
    void *_tx = nullptr;  // i2s_chan_handle_t (kept opaque to avoid IDF headers here)
    void *_rx = nullptr;
    // One-pole DC blocker state per channel, persisted across windows.
    float _dcPrevIn[2] = {0.0f, 0.0f};
    float _dcPrevOut[2] = {0.0f, 0.0f};
};
