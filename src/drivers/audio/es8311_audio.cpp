#include "es8311_audio.h"

#include <Arduino.h>

#if __has_include(<driver/i2s_std.h>)
#define ES8311_AUDIO_SUPPORTED 1
#include <Wire.h>
#include <driver/i2s_std.h>

#include <algorithm>
#include <cmath>

#include "utils/logger.h"

namespace {
constexpr const char *TAG_AUDIO = "ES8311";
constexpr uint8_t kCodecAddr = 0x18;
constexpr size_t kChunkFrames = 256;  // stereo frames per I2S transfer

// ES8311 registers used below (names follow the datasheet / esp-bsp driver).
constexpr uint8_t REG_RESET = 0x00;
constexpr uint8_t REG_CLK_MANAGER_01 = 0x01;
constexpr uint8_t REG_CLK_MANAGER_02 = 0x02;
constexpr uint8_t REG_CLK_MANAGER_03 = 0x03;
constexpr uint8_t REG_CLK_MANAGER_04 = 0x04;
constexpr uint8_t REG_CLK_MANAGER_05 = 0x05;
constexpr uint8_t REG_CLK_MANAGER_06 = 0x06;
constexpr uint8_t REG_CLK_MANAGER_07 = 0x07;
constexpr uint8_t REG_CLK_MANAGER_08 = 0x08;
constexpr uint8_t REG_SDP_IN_09 = 0x09;    // DAC serial port
constexpr uint8_t REG_SDP_OUT_0A = 0x0A;   // ADC serial port
constexpr uint8_t REG_SYSTEM_0D = 0x0D;
constexpr uint8_t REG_SYSTEM_0E = 0x0E;
constexpr uint8_t REG_SYSTEM_12 = 0x12;
constexpr uint8_t REG_SYSTEM_13 = 0x13;
constexpr uint8_t REG_SYSTEM_14 = 0x14;    // mic select + PGA gain
constexpr uint8_t REG_ADC_16 = 0x16;       // ADC digital scale (mic gain, 6 dB steps)
constexpr uint8_t REG_ADC_17 = 0x17;       // ADC volume
constexpr uint8_t REG_ADC_1C = 0x1C;       // ADC EQ bypass / DC cancel
constexpr uint8_t REG_DAC_31 = 0x31;       // DAC mute
constexpr uint8_t REG_DAC_32 = 0x32;       // DAC volume
constexpr uint8_t REG_DAC_37 = 0x37;       // DAC EQ bypass
constexpr uint8_t REG_CHIP_ID1 = 0xFD;

int16_t s_buffer[kChunkFrames * 2];

bool writeReg(uint8_t reg, uint8_t value) {
    Wire.beginTransmission(kCodecAddr);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

bool readReg(uint8_t reg, uint8_t &value) {
    Wire.beginTransmission(kCodecAddr);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) {
        return false;
    }
    if (Wire.requestFrom(static_cast<int>(kCodecAddr), 1) != 1) {
        return false;
    }
    value = static_cast<uint8_t>(Wire.read());
    return true;
}

bool probeCodec() {
    Wire.beginTransmission(kCodecAddr);
    return Wire.endTransmission() == 0;
}

gpio_num_t gpioOrUnused(int pin) {
    return pin < 0 ? I2S_GPIO_UNUSED : static_cast<gpio_num_t>(pin);
}

void setOutputPin(int pin, uint8_t level) {
    if (pin < 0) {
        return;
    }
    pinMode(pin, OUTPUT);
    digitalWrite(pin, level);
}
}  // namespace

bool Es8311Audio::begin() {
    if (_ready) {
        return true;
    }
    setOutputPin(_pins.ampEnable, LOW);
    setOutputPin(_pins.codecEnable, HIGH);
    delay(50);  // codec LDO / power-on reset

    Wire.begin(_pins.sda, _pins.scl, 100000);
    _wireActive = true;
    bool present = probeCodec();
    if (!present && _pins.i2cAuxPower >= 0) {
        // Some board revisions route the I2C pull-ups through the sensor rail.
        setOutputPin(_pins.i2cAuxPower, HIGH);
        _auxPowerRaised = true;
        delay(20);
        present = probeCodec();
    }
    if (!present) {
        log_e(TAG_AUDIO, "no ACK at 0x%02x on SDA=%d SCL=%d", kCodecAddr, _pins.sda, _pins.scl);
        end();
        return false;
    }

    // MCLK must be running before the codec clock tree is configured.
    if (!startI2s()) {
        log_e(TAG_AUDIO, "I2S start failed");
        end();
        return false;
    }
    if (!configureCodec()) {
        log_e(TAG_AUDIO, "codec register configuration failed");
        end();
        return false;
    }
    // Release the I2C pins: the shared bus also carries the AHT20, which is
    // driven by its own TwoWire(1) instance. No register writes happen after
    // begin() (tone volume is applied in the sample domain).
    Wire.end();
    _wireActive = false;

    _dcPrevIn[0] = _dcPrevIn[1] = 0.0f;
    _dcPrevOut[0] = _dcPrevOut[1] = 0.0f;
    _ready = true;
    log_i(TAG_AUDIO, "ready: %lu Hz, 16-bit, analog mic PGA +30 dB",
          static_cast<unsigned long>(kSampleRate));
    return true;
}

bool Es8311Audio::configureCodec() {
    uint8_t chipId = 0;
    if (readReg(REG_CHIP_ID1, chipId)) {
        log_i(TAG_AUDIO, "chip id 0x%02x", chipId);
    }

    bool ok = true;
    // Reset, then power-on command; slave mode (bit 6 = 0).
    ok &= writeReg(REG_RESET, 0x1F);
    delay(20);
    ok &= writeReg(REG_RESET, 0x00);
    // From the vendor's working speaker self-test (NM-EPD-420
    // src/tests/test_t4_codec.h) and Espressif's es8311 init: I2C noise
    // immunity, then analog bias/reference and output-stage power. Without
    // 0x10/0x11 the DAC runs but nothing reaches the speaker.
    ok &= writeReg(0x44, 0x08);
    ok &= writeReg(0x0B, 0x00);
    ok &= writeReg(0x0C, 0x00);
    ok &= writeReg(0x10, 0x1F);
    ok &= writeReg(0x11, 0x7F);
    ok &= writeReg(REG_RESET, 0x80);

    // Clock tree for MCLK = 4.096 MHz (256 × 16 kHz), coefficients from the
    // esp-bsp coefficient table entry {4096000, 16000}:
    // pre_div=1, pre_multi=1x, adc_div=1, dac_div=1, fs_mode=single,
    // lrck=0x00FF, bclk_div=4, adc_osr=0x10, dac_osr=0x10.
    ok &= writeReg(REG_CLK_MANAGER_01, 0x3F);  // MCLK from pin, all clocks on
    ok &= writeReg(REG_CLK_MANAGER_02, 0x00);
    ok &= writeReg(REG_CLK_MANAGER_03, 0x10);
    ok &= writeReg(REG_CLK_MANAGER_04, 0x20);  // DAC OSR 32 (0x10 left the speaker silent)
    ok &= writeReg(REG_CLK_MANAGER_05, 0x00);
    ok &= writeReg(REG_CLK_MANAGER_06, 0x03);
    ok &= writeReg(REG_CLK_MANAGER_07, 0x00);
    ok &= writeReg(REG_CLK_MANAGER_08, 0xFF);

    // Serial ports: Philips I2S, 16-bit word length, unmuted.
    ok &= writeReg(REG_SDP_IN_09, 0x0C);
    ok &= writeReg(REG_SDP_OUT_0A, 0x0C);

    // Power up analog, PGA + ADC modulator, DAC and output driver.
    ok &= writeReg(REG_SYSTEM_0D, 0x01);
    ok &= writeReg(REG_SYSTEM_0E, 0x02);
    ok &= writeReg(REG_SYSTEM_12, 0x00);
    ok &= writeReg(REG_SYSTEM_13, 0x10);
    ok &= writeReg(0x1B, 0x0A);         // ADC HPF settings (vendor/esp-bsp value)
    ok &= writeReg(REG_ADC_1C, 0x6A);   // ADC EQ bypass, digital DC-offset cancel
    ok &= writeReg(REG_DAC_37, 0x08);   // DAC EQ bypass
    ok &= writeReg(0x15, 0x40);         // ADC/DAC ramp (vendor/esp-bsp value)
    ok &= writeReg(0x45, 0x00);         // leave low-power state

    // Analog microphone, PGA +30 dB; digital scale 0 dB; ADC volume 0 dB.
    ok &= writeReg(REG_SYSTEM_14, 0x1A);
    ok &= writeReg(REG_ADC_16, 0x00);
    ok &= writeReg(REG_ADC_17, 0xBF);

    // DAC unmuted at 0 dB; tone loudness is scaled in software.
    ok &= writeReg(REG_DAC_31, 0x00);
    ok &= writeReg(0x44, 0x58);         // ADC -> I2S SDP (vendor full-duplex value)
    ok &= writeReg(REG_DAC_32, 0xD3);   // DAC +10 dB (vendor value); tones scaled in software
    return ok;
}

bool Es8311Audio::startI2s() {
    i2s_chan_config_t chanCfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chanCfg.auto_clear = true;  // TX sends silence when no tone is queued
    i2s_chan_handle_t tx = nullptr;
    i2s_chan_handle_t rx = nullptr;
    if (i2s_new_channel(&chanCfg, &tx, &rx) != ESP_OK) {
        return false;
    }
    _tx = tx;
    _rx = rx;

    i2s_std_config_t stdCfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kSampleRate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = gpioOrUnused(_pins.mclk),
            .bclk = gpioOrUnused(_pins.bclk),
            .ws = gpioOrUnused(_pins.lrck),
            .dout = gpioOrUnused(_pins.dataOut),
            .din = gpioOrUnused(_pins.dataIn),
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    stdCfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;

    if (i2s_channel_init_std_mode(tx, &stdCfg) != ESP_OK ||
        i2s_channel_init_std_mode(rx, &stdCfg) != ESP_OK ||
        i2s_channel_enable(tx) != ESP_OK ||
        i2s_channel_enable(rx) != ESP_OK) {
        stopI2s();
        return false;
    }
    delay(10);  // let MCLK settle before the codec is clocked
    return true;
}

void Es8311Audio::stopI2s() {
    auto tx = static_cast<i2s_chan_handle_t>(_tx);
    auto rx = static_cast<i2s_chan_handle_t>(_rx);
    if (tx) {
        i2s_channel_disable(tx);
        i2s_del_channel(tx);
    }
    if (rx) {
        i2s_channel_disable(rx);
        i2s_del_channel(rx);
    }
    _tx = nullptr;
    _rx = nullptr;
}

void Es8311Audio::releasePins() {
    const int pins[] = {_pins.mclk, _pins.bclk, _pins.lrck, _pins.dataOut, _pins.dataIn,
                        _pins.sda, _pins.scl};
    for (int pin : pins) {
        if (pin >= 0) {
            pinMode(pin, INPUT);
        }
    }
}

void Es8311Audio::end() {
    setOutputPin(_pins.ampEnable, LOW);
    _ampOn = false;
    if (!_ready && !_tx && !_rx && !_wireActive && !_auxPowerRaised) {
        // Never started (or already stopped): only guarantee the power gates
        // are low. Leave SDA/SCL alone — the AHT20 may own the shared bus.
        setOutputPin(_pins.codecEnable, LOW);
        return;
    }
    stopI2s();
    if (_wireActive) {
        Wire.end();
        _wireActive = false;
    }
    setOutputPin(_pins.codecEnable, LOW);
    if (_auxPowerRaised) {
        setOutputPin(_pins.i2cAuxPower, LOW);
        _auxPowerRaised = false;
    }
    releasePins();
    _ready = false;
}

namespace {
// The board's class-D speaker amp soft-starts for roughly 100 ms after its
// enable rises; a tone played sooner is partly or wholly silent. The vendor
// self-test raises PA_CTRL 100 ms before playing and keeps it on.
constexpr uint32_t kAmpWarmupMs = 250;
constexpr uint32_t kAmpIdleOffMs = 15000;  // > slowest warning cadence (3 s), so the amp stays warm through a beep sequence
}  // namespace

bool Es8311Audio::readRms(uint32_t windowMs, double &rmsOut) {
    rmsOut = 0.0;
    // Sampling runs continuously, so this is where an idle amp gets cut.
    if (_ampOn && millis() - _lastToneEndMs > kAmpIdleOffMs) {
        setOutputPin(_pins.ampEnable, LOW);
        _ampOn = false;
    }
    auto rx = static_cast<i2s_chan_handle_t>(_rx);
    if (!_ready || !rx) {
        return false;
    }
    const size_t totalFrames =
        static_cast<size_t>(kSampleRate) * static_cast<size_t>(windowMs) / 1000U;
    double sumSq[2] = {0.0, 0.0};
    size_t frames = 0;
    // A 1-pole DC blocker (fc ≈ 13 Hz at 16 kHz) on top of the codec's DC
    // cancel removes any residual offset that would inflate quiet readings.
    constexpr float kDcPole = 0.995f;
    while (frames < totalFrames) {
        const size_t want = std::min(kChunkFrames, totalFrames - frames);
        size_t bytesRead = 0;
        const esp_err_t err = i2s_channel_read(rx, s_buffer, want * 2 * sizeof(int16_t),
                                               &bytesRead, pdMS_TO_TICKS(windowMs + 200));
        if (err != ESP_OK || bytesRead == 0) {
            return false;
        }
        const size_t got = bytesRead / (2 * sizeof(int16_t));
        for (size_t i = 0; i < got; ++i) {
            for (int ch = 0; ch < 2; ++ch) {
                const float x = static_cast<float>(s_buffer[i * 2 + ch]) / 32768.0f;
                const float y = x - _dcPrevIn[ch] + kDcPole * _dcPrevOut[ch];
                _dcPrevIn[ch] = x;
                _dcPrevOut[ch] = y;
                sumSq[ch] += static_cast<double>(y) * static_cast<double>(y);
            }
        }
        frames += got;
    }
    if (frames == 0) {
        return false;
    }
    // The mono mic lands in one slot (left on most layouts); take the louder
    // slot so the reading is correct regardless of which one carries it.
    const double rmsL = std::sqrt(sumSq[0] / static_cast<double>(frames));
    const double rmsR = std::sqrt(sumSq[1] / static_cast<double>(frames));
    rmsOut = std::max(rmsL, rmsR);
    return true;
}

bool Es8311Audio::playTone(uint16_t frequencyHz, uint16_t durationMs, uint8_t volumePct) {
    auto tx = static_cast<i2s_chan_handle_t>(_tx);
    if (!_ready || !tx || frequencyHz == 0 || durationMs == 0) {
        return false;
    }
    const float volume = static_cast<float>(std::min<uint8_t>(volumePct, 100)) / 100.0f;
    // Square-law volume curve feels closer to linear loudness steps.
    // The DAC runs at +10 dB (0x32 = 0xD3, vendor value), so keep the
    // software peak at 0.3 FS: 100 % volume stays just below clipping.
    const float amplitude = 0.3f * 32767.0f * volume * volume;
    if (amplitude < 1.0f) {
        return true;  // volume 0 — silent by request
    }

    if (!_ampOn) {
        setOutputPin(_pins.ampEnable, HIGH);
        delay(kAmpWarmupMs);
        _ampOn = true;
    }

    const size_t totalFrames =
        static_cast<size_t>(kSampleRate) * static_cast<size_t>(durationMs) / 1000U;
    const size_t fadeFrames = kSampleRate / 200U;  // 5 ms ramps avoid clicks
    const float phaseStep = 2.0f * static_cast<float>(M_PI) * static_cast<float>(frequencyHz) /
                            static_cast<float>(kSampleRate);
    float phase = 0.0f;
    size_t written = 0;
    bool ok = true;
    while (written < totalFrames) {
        const size_t count = std::min(kChunkFrames, totalFrames - written);
        for (size_t i = 0; i < count; ++i) {
            const size_t n = written + i;
            float gain = 1.0f;
            if (n < fadeFrames) {
                gain = static_cast<float>(n) / static_cast<float>(fadeFrames);
            } else if (totalFrames - n < fadeFrames) {
                gain = static_cast<float>(totalFrames - n) / static_cast<float>(fadeFrames);
            }
            const int16_t sample = static_cast<int16_t>(amplitude * gain * sinf(phase));
            s_buffer[i * 2] = sample;
            s_buffer[i * 2 + 1] = sample;
            phase += phaseStep;
            if (phase > 2.0f * static_cast<float>(M_PI)) {
                phase -= 2.0f * static_cast<float>(M_PI);
            }
        }
        size_t bytesWritten = 0;
        if (i2s_channel_write(tx, s_buffer, count * 2 * sizeof(int16_t), &bytesWritten,
                              pdMS_TO_TICKS(500)) != ESP_OK) {
            ok = false;
            break;
        }
        written += count;
    }
    // Let the DMA drain the tail (auto_clear then emits silence). The amp
    // stays on; readRms() turns it off after kAmpIdleOffMs without a tone.
    delay(40);
    _lastToneEndMs = millis();
    return ok;
}

#else  // !__has_include(<driver/i2s_std.h>) — legacy cores (FireBeetle envs)

bool Es8311Audio::begin() { return false; }
void Es8311Audio::end() { _ready = false; }
bool Es8311Audio::readRms(uint32_t, double &rmsOut) {
    rmsOut = 0.0;
    return false;
}
bool Es8311Audio::playTone(uint16_t, uint16_t, uint8_t) { return false; }
bool Es8311Audio::configureCodec() { return false; }
bool Es8311Audio::startI2s() { return false; }
void Es8311Audio::stopI2s() {}
void Es8311Audio::releasePins() {}

#endif
