# NM-EPD-420 Hardware Reference

This is a portable reference for writing firmware for the NM-EPD-420 board family: the ESP32-S3 with a 4.2" e-paper panel. It was compiled from the BSP sources of this repository (`src/bsp/nm_*/`) and from work on the noise-monitor feature (November 2026).

Confidence markers:

- **[src]**: read directly from this repo's board-support code, which runs on shipping devices.
- **[built]**: compiles and links, but has not been verified on hardware.
- **[inferred]**: reasoned from datasheets or reference drivers; verify before relying on it.

> The pin table in `README.md` ("NM Display 420") is **out of date** for rev2 boards. For example, it lists EPD CS = 3 and battery ADC = A0. Use the tables below, which match `src/bsp/*/config.h`.

---

## 1. Variants

All three variants share the same ESP32-S3 base board and pinout. Only the e-paper panel differs.

| PlatformIO env | Panel | Controller / GxEPD2 class | Colors | Partial refresh | Full refresh |
|---|---|---|---|---|---|
| `nm-display-420` | GDEY042Z98 4.2" | `GxEPD2_420c_GDEY042Z98` in `GxEPD2_3C<..., HEIGHT/2>` (paged) | black / white / red | no | ~15–20 s |
| `nm-epd-420-4c` | GDEY0420F51 4.2" | `GxEPD2_420c_GDEY0420F51` (HX8717) in `GxEPD2_4C<..., HEIGHT>` | black / white / red / yellow | no | ~15–20 s |
| `nm-epd-420-bw` | GDEY042T81 4.2" | `GxEPD2_420_GDEY042T81` (SSD1683) in `GxEPD2_BW<..., HEIGHT>` (full buffer, 15000 B) | black / white | **yes** (`displayWindow()`), ~0.5–1 s | ~3–4 s |

All variants are 400 × 300 px. **[src]**

The panel init calls differ slightly. **[src]**

- 3C and BW: `display.init(115200, initialPowerOn)`.
- 4C: `display.init(115200, initialPowerOn, 2, false)` (2 ms reset pulse).
- In all cases, pass `initialPowerOn = true` only on cold boot. On a timer wake, skipping it avoids a blank flash and shortens the refresh.

Colors on a BW panel: `GxEPD2_BW` treats any non-zero color as white. If you draw "red" or "yellow" on BW, map it to black or it disappears. On 3C there is no yellow, so map highlight to red. **[src]**

---

## 2. MCU, memory and toolchain

| Item | Value |
|---|---|
| MCU | ESP32-S3 (QFN56) rev v0.2 |
| Flash | 16 MB quad, `board_build.flash_mode = dio` |
| PSRAM | 8 MB embedded **octal** (AP_3v3), `board_build.arduino.memory_type = qio_opi`, `-DBOARD_HAS_PSRAM` |
| CPU clock used | 80 MHz (`board_build.f_cpu = 80000000L`) for power saving |
| PlatformIO board | `lilygo-t-display-s3` (closest match; only the pin map differs) |
| Platform | **pioarduino 54.03.21** = Arduino-ESP32 3.2.x + ESP-IDF 5.3: `https://github.com/pioarduino/platform-espressif32/releases/download/54.03.21/platform-espressif32.zip` |
| USB serial | native USB-Serial/JTAG; needs `-DARDUINO_USB_CDC_ON_BOOT=1` or logs are invisible |

All of the above is **[src]**.

**Critical: do not use `platform = espressif32 @ 6.x`** (Arduino 2.x / IDF 4.4) on this board. Its IDF 4.4 bootloader hangs in PSRAM init with the AP_3v3 octal PSRAM, which gives an `RTC_SW_SYS_RST` boot loop whatever `memory_type` is set to. The factory firmware uses the IDF 5.x toolchain. **[src]**

Other toolchain notes:

- Use `lib_ldf_mode = chain`, not `chain+` or `deep+`. On Arduino-ESP32 3.x, WiFi's `#include "Network.h"` is behind `#if SOC_WIFI_SUPPORTED`. The conditional LDF modes evaluate it wrongly and fail with "Network.h: No such file". **[src]**
- **Pin `click==8.1.8`** in the Python environment that runs PlatformIO. With click ≥ 8.2 the bootloader build step fails with `TypeError: ParamType.get_metavar() missing 1 required positional argument: 'ctx'`. A throwaway venv (`pip install platformio "click==8.1.8"`) works without touching the global penv. **[built]**
- With this toolchain, the `esp_idf_size` step prints `No such option: --ng`. It is harmless; the firmware is still produced. **[built]**
- Because Arduino 3.x is IDF 5, the new drivers are available, for example `driver/i2s_std.h`. Guard them with `#if __has_include(<driver/i2s_std.h>)` if the same source must also build for Arduino 2.x targets. **[built]**

### Partition table (16 MB, OTA)

**[src]**: `partition/partitions_16mb_ota.csv`

```
nvs,      data, nvs,    0x9000,   0x10000    # 64 KB
otadata,  data, ota,    0x19000,  0x2000
app0,     app,  ota_0,  0x20000,  0x400000   # 4 MB
app1,     app,  ota_1,  0x420000, 0x400000   # 4 MB
littlefs, data, spiffs, 0x820000, 0x7E0000   # ~7.9 MB (label "littlefs")
```

A dashboard-sized firmware (WiFi, TLS, async web server, GxEPD2) uses about 2.1 MB of flash (50 % of the slot) and about 93 KB of static RAM. **[built]**

---

## 3. Pin map (rev2, all three variants)

| Function | GPIO | Notes |
|---|---|---|
| **EPD** SCK | 2 | SPI (`SPI.begin(2, -1, 1, 46)`) |
| EPD MOSI | 1 | |
| EPD MISO | — | not connected; the display is write-only |
| EPD CS | **46** | rev2 (IO3 was freed for the battery ADC) |
| EPD DC | 4 | |
| EPD RST | 5 | hold-disable on wake |
| EPD BUSY | 6 | |
| **BOOT button** | 0 | external pull-up, pressed = LOW, **EXT0 deep-sleep wake** |
| **USER button** | 45 | external pull-up, pressed = LOW; light-sleep GPIO wake only (see §6) |
| **Battery ADC** | 3 | ADC1_CH2, 1:1 divider (×2) |
| Battery ADC enable | 43 | HIGH = divider connected |
| **I²C SDA** | 39 | shared by the AHT20 (0x38) and the ES8311 (0x18) |
| I²C SCL | 38 | |
| TEMP_CTL (AHT20 power) | 40 | HIGH = sensor powered |
| **PA_CTRL** (speaker amp) | 41 | HIGH = amplifier on |
| **CODEC_EN** (ES8311 power) | 44 | HIGH = codec powered (rev2 hardware power cut) |
| LORA_EN | 47 | HIGH = LoRa module powered |
| LoRa NSS / SCK / MOSI / MISO | 8 / 9 / 10 / 11 | SPI shared with the TF card |
| LoRa RST / BUSY / DIO1 | 12 / 13 / 14 | |
| TF card CS | 7 | CLK/CMD/DAT0 = 9/10/11 (shared with LoRa) |
| **I²S** MCLK | 21 | ESP → codec |
| I²S SCLK (BCLK) | 15 | |
| I²S LRCK (WS) | 17 | |
| I²S ASDOUT | 16 | **codec → ESP** (microphone data in) |
| I²S DSIN | 18 | **ESP → codec** (speaker data out) |

All of the above is **[src]**.

The LoRa radio and the TF card are physically present but unused by this firmware. Their exact part numbers are not identified here.

---

## 4. Power gating: the most important rule

Every peripheral on this board has an enable pin. **Keep everything off unless you are using it.** This is what makes sub-mA deep sleep possible. **[src]**

| Rail | Pin | Idle state | Notes |
|---|---|---|---|
| ES8311 codec | CODEC_EN 44 | LOW | about 3 mA if left on; the hardware cut means no I²C power-down sequence is needed |
| Speaker amp | PA_CTRL 41 | LOW | raise only while playing sound (+15 ms settle before audio) |
| AHT20 | TEMP_CTL 40 | LOW | draws hundreds of µA when on; power it for a single reading, then turn it off |
| Battery divider | ADC_EN 43 | LOW | raise only for the sampling burst |
| LoRa | LORA_EN 47 | LOW | |

Boot sequence (`Board::init()`):

1. Call `gpio_deep_sleep_hold_dis()` and `gpio_hold_dis()` on every enable pin and on EPD_RST. They were latched before the last deep sleep.
2. Drive all enable pins LOW.
3. Put every LoRa, TF, I²S, I²C and EPD signal pin into `INPUT` (high-Z) so nothing back-powers an unpowered module.
4. Set the buttons to `INPUT_PULLUP`.

The `nm-display-420` BSP also clears `rtc_gpio_hold` and calls `rtc_gpio_deinit` on LoRa MOSI/MISO (IO10/11).

Before deep sleep (`prepareForSleep()` + `deepSleep()`):

1. Drive all enable pins LOW and set all signal pins to INPUT.
2. Call `gpio_hold_en()` on LORA_EN, CODEC_EN, ADC_EN, TEMP_CTL and PA_CTRL, then `gpio_deep_sleep_hold_en()`. Without the hold, the pins float during deep sleep and the modules may power up.
3. Hibernate the EPD (`display.hibernate()`) before sleeping.

---

## 5. Peripherals

### 5.1 Battery measurement **[src]**

- 1S Li-ion through a 1:1 divider on IO3 (≤ ~2100 mV at the pin), gated by ADC_EN (IO43).
- Sequence: ADC_EN HIGH → wait **20 ms** (5 ms reads low because the RC is not settled) → attach the pin → set **ADC_11db** → average 8 × `analogReadMilliVolts()` with a 1 ms gap → ADC_EN LOW. Battery mV = pin mV × 2.
- **Ordering trap:** `analogSetPinAttenuation()` does nothing (it logs `Pin is not configured as analog channel`) unless the pin has already been registered by an `analogRead*()` call. Do one throwaway `analogReadMilliVolts(pin)` first, then set the attenuation.
- Use `analogReadMilliVolts()` (calibrated), not raw counts × nominal full scale.
- The dashboard maps 3300 mV to 0 % and 4200 mV to 100 %.

### 5.2 AHT20 temperature/humidity **[src]**

- I²C address 0x38 on SDA 39 / SCL 38, powered by TEMP_CTL (IO40).
- This repo drives it with its own `TwoWire(1)` instance (`Wire1`) so it does not collide with other users of the bus.
- Power up → short delay → read → power down. A "no ACK at 0x38" error usually means TEMP_CTL was not raised.

### 5.3 ES8311 audio codec (microphone + speaker)

**[src] facts:**

- I²C address **0x18** on the same bus as the AHT20, powered by CODEC_EN (IO44).
- The speaker amplifier enable is PA_CTRL (IO41).
- I²S pins are listed in §3.
- The factory firmware has a codec self-test (`NM-Display-420/src/tests/test_t4_codec.h` in the vendor repo), so the microphone and speaker paths exist on the board.

**[built] working configuration from the noise-monitor driver (`src/drivers/audio/es8311_audio.cpp`), not yet hardware-verified:**

- The ESP32-S3 is the **I²S master** (`I2S_NUM_0`, full duplex: one `i2s_new_channel(&cfg, &tx, &rx)`).
  - Standard Philips mode, 16-bit, stereo slots, 16 kHz.
  - `mclk_multiple = 256`, so MCLK = 4.096 MHz on IO21.
  - Start the I²S clocks **before** writing the codec clock registers.
- The codec runs as an **I²S slave**, with MCLK taken from the MCLK pin.
- Register sequence, following Espressif's esp-bsp `es8311` component and its coefficient table entry {4096000 Hz, 16000 Hz}:

  ```
  0x00=0x1F, wait 20 ms, 0x00=0x00, 0x00=0x80   reset, power-on, slave (bit6=0)
  0x01=0x3F                                     MCLK from pin, all clocks on
  0x02=0x00 0x03=0x10 0x04=0x10 0x05=0x00       pre-div/mult, ADC/DAC OSR, dividers
  0x06=0x03 0x07=0x00 0x08=0xFF                 BCLK div, LRCK div (unused in slave)
  0x09=0x0C 0x0A=0x0C                           DAC/ADC serial port: I2S, 16-bit, unmuted
  0x0D=0x01 0x0E=0x02                           analog power, PGA + ADC modulator on
  0x12=0x00 0x13=0x10                           DAC on, output driver on
  0x1C=0x6A                                     ADC EQ bypass + digital DC-offset cancel
  0x37=0x08                                     DAC EQ bypass
  0x14=0x1A                                     analog mic input, PGA +30 dB
  0x16=0x00                                     ADC digital gain 0 dB (6 dB steps, 0..7)
  0x17=0xBF                                     ADC volume 0 dB
  0x31=0x00 0x32=0xBF                           DAC unmuted, 0 dB
  0xFD (read)                                   chip ID register, useful as a probe
  ```

- The mono microphone lands in one I²S slot (usually left). Read stereo and use the louder slot so the code works with either layout.
- Apply a 1-pole DC blocker (`y = x − x₁ + 0.995·y₁`) on top of the codec's DC cancel before computing RMS.
- **Level estimate:** dB SPL ≈ 20·log10(RMS / full-scale) + **~100**. This offset is an estimate for a −38 dBV/Pa analog MEMS mic at +30 dB PGA; calibrate it against a meter. No A-weighting is applied.
- **Tones:** write sine samples to the TX channel with the amplifier on.
  - Use 5 ms fade-in/out ramps to avoid clicks.
  - Wait about 40 ms after the last write so the DMA drains before dropping PA_CTRL; otherwise the tone is truncated with a pop.
  - Set `auto_clear = true` on the channel so idle TX sends silence.
  - Scale volume in software so there are no I²C writes during playback.
- Release the I²C bus (`Wire.end()`) after configuration. Both TwoWire controllers sit on the same pins, so never talk to the AHT20 and the codec at the same time.
- If the codec does not ACK, the firmware retries after raising TEMP_CTL, in case the I²C pull-ups are on the sensor rail. **[inferred]**: unconfirmed which rail feeds the pull-ups.
- **[inferred]** The microphone and speaker part numbers are unknown.

**[src]** Legacy suspend sequence for boards without CODEC_EN (rev1), from `src/drivers/audio/es8311.h`:
`0x32=0, 0x17=0, 0x0E=0xFF, 0x12=0x02, 0x14=0x00, 0x0D=0xFA, 0x15=0x00, 0x45=0x01`.

### 5.4 E-paper drawing notes **[src]**

- With the default Adafruit GFX font (`setFont()`), `setCursor(x, y)` is the **top-left** of the glyph cell. Each size-1 cell is 6 × 8 px; `setTextSize(n)` scales it to 6n × 8n.
- Paged panels (3C) must draw inside `firstPage(); do { … } while (nextPage());`.
- The BW full-buffer panel can draw once, then call `displayWindow(x, y, w, h)` for a fast partial update. **Partial refreshes leave ghosting**, so do a full refresh periodically (this firmware uses every 20 partials).
- Color panels need about 15–20 s per refresh and block the calling task while BUSY is high. Run time-critical work (such as audio sampling) in a separate FreeRTOS task. The Arduino loop runs on core 1; core 0 works well for a sampling task at priority ~3.

---

## 6. Sleep, wake and buttons **[src]**

- **Deep sleep wake sources:**
  - Timer: `esp_sleep_enable_timer_wakeup(us)`.
  - **BOOT (IO0) via EXT0, LOW level**: `esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0)`.
  - The USER button (IO45) is **not** used as a deep-sleep wake source.
- **Light sleep:**
  - Both buttons can wake via `gpio_wakeup_enable(pin, GPIO_INTR_LOW_LEVEL)` + `esp_sleep_enable_gpio_wakeup()`.
  - After waking, `GPIO.status` can read 0 for a fast tap. Install a level ISR (`gpio_isr_handler_add`) that latches a bit, and OR it with the status so a press is never lost.
  - Disable the wake sources and remove the handlers after waking.
- Classifying a wake press: after an EXT0 wake, time how long IO0 stays LOW **before** board init. In this firmware, < 2 s is a short press, ≥ 2 s opens config mode, and ≥ 6 s is recovery AP.
- Awake button semantics in this firmware (debounced, fired on release):

  | Button | Short press | Long press (≥ 2 s) | Very long press |
  |---|---|---|---|
  | BOOT | next page | config / AP mode | recovery AP |
  | USER | previous page | page-local action | — |

---

## 7. Software stack that works on this board **[src]**

| Library | Version |
|---|---|
| GxEPD2 | `zinggjm/GxEPD2 @ 1.6.8` |
| ArduinoJson | `bblanchon/ArduinoJson @ 7.4.3` |
| AsyncTCP | `esp32async/AsyncTCP @ ^3.3.2` (ESP32Async forks work on Arduino 2.x and 3.x) |
| ESPAsyncWebServer | `esp32async/ESPAsyncWebServer @ ^3.7.0` |
| AHT20 | `adafruit/Adafruit AHTX0 @ 2.0.5` + BusIO 1.17.4 + Unified Sensor 1.1.15 |
| Unit tests | Unity (`throwtheswitch/Unity @ ^2.6.1`); tests run build-only with `pio test --without-uploading --without-testing` |

ESPAsyncWebServer quirk: the route `"/api/x"` also matches `"/api/x/sub"` (prefix match). Register the more specific routes first.

Web assets: `src/html/*` is gzipped into `data/*.gz` by `extra_script_fs.py` and served from the `littlefs` partition. Flash both the firmware and the filesystem with `pio run -e <env> -t upload_all`.

---

## 8. Related, non-NM targets in this repo (for contrast)

These use the FireBeetle 2 ESP32-E / FireBeetle32 (classic ESP32) with a 7.5" GDEY075T7 BW panel (800 × 480) and a BME280. **[src]** Pins:

| Signal | GPIO |
|---|---|
| EPD BUSY | 14 |
| EPD CS | 13 |
| EPD RST | 21 |
| EPD DC | 22 |
| EPD SCK | 18 |
| EPD MOSI | 23 |
| EPD PWR | 26 |
| BME SDA / SCL / PWR | 17 / 16 / 4 |
| Battery ADC | A2 (×2 divider) |

They have no audio codec, use `espressif32 @ 6.13.0`, and **already fail to compile at this repo's HEAD** (`formatWorldClockChromeTimeLabel` is undeclared, and `HTTPClient::setAcceptEncoding` does not exist on Arduino 2.x). They are not in CI.

---

## 9. Open questions to verify on hardware

1. ES8311 microphone path: does the configuration in §5.3 produce sensible levels, and which I²S slot carries the microphone?
2. The true dB calibration offset, ideally against a Type 2 meter at a 1 kHz tone.
3. Speaker and amplifier loudness, and whether PA_CTRL needs a longer settle time.
4. Which rail feeds the I²C pull-ups (always-on 3V3 vs. TEMP_CTL).
5. Measured current in each state: deep sleep, awake with WiFi in modem sleep, and the always-on noise session.
