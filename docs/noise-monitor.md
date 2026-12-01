# Noise Monitor

The Noise Monitor page turns an NM-EPD-420 board into a "quiet please" sound-level sign. The on-board ES8311 codec samples the microphone. The display shows the current level in dB with a three-level status:

| Status | When | 4-color panel | 3-color panel | Black/white panel |
|---|---|---|---|---|
| **QUIET** | below the Moderate threshold | outlined banner | outlined banner | outlined banner |
| **MODERATE** | at or above Moderate | yellow banner | thick red outline | thick black outline, hatched meter zone |
| **LOUD** | at or above Loud | solid red banner + loud message | solid red banner + loud message | inverted (solid black) banner + loud message |

While the room is at MODERATE or LOUD, the device beeps through its speaker, slowly at the warning level and faster as the room gets louder.

Supported boards: `nm-display-420` (3-color), `nm-epd-420-4c` (4-color), `nm-epd-420-bw` (black/white). The FireBeetle targets have no codec, so the page is not offered there.

## Default screen

The Noise Monitor is the default screen. Its page is enabled out of the box, and the device opens on it at every power-up. Devices that already had a stored page selection have the page turned on once, by a one-time update on the first boot of this firmware. After that, if you turn the page off under **Pages**, it stays off and the device starts on the weather home page instead.

The page is never added to auto-rotation, because its always-on mode keeps the device awake. Use BOOT (next page) or USER (previous page) to move to other pages.

## How alerts work

- **Thresholds.** *Moderate at* and *Loud at* are in dB. Loud must be higher than Moderate. Defaults are 34 dB and 37 dB.
- **Learn from a quiet room.** On the portal's Noise tab (**Learn From Quiet Room**) or in the phone app (**Settings → Learn from a quiet room**), the device listens for 30 s with warning beeps muted. It then saves Moderate 2 dB above the room's quiet level and Loud 4 dB above Moderate. The quiet level is the 90th percentile of the readings, so a cough or a chair scrape doesn't raise it. Keep the room as quiet as it normally is while it listens.
- **Level rule.** The level is judged on the same smoothed, rounded reading that the display, portal and phone app show. For example, with Moderate at 36, a reading of 35 dB is Quiet and 36 dB is Moderate. There is no hysteresis band. Instead, the reading must stay in the new range for the *Sustain* time before the level changes, which stops flickering near a threshold.
- **Sustain (default 3 s).** A level has to hold for this long before the display changes, in either direction. This filters out claps, door slams and coughs. `0` reacts immediately.
- **Cooldown (default 30 s).** This is the minimum time between Loud alerts. While the room stays loud, the alert repeats after each cooldown. `0` alerts once per loud episode.
- **Beep.** When enabled, the device beeps while the level is MODERATE or LOUD, and the louder the room, the faster it beeps:

  | Level | Gap between beeps |
  |---|---|
  | At the Moderate threshold | 3 s |
  | Halfway to Loud | about 1.7 s |
  | At the Loud threshold | 1 s |
  | 10 dB or more above Loud | 0.5 s (fastest) |

  The first beep plays as soon as the screen changes to MODERATE or LOUD, which happens after the sustain time. The rate follows the level averaged over about one second, so a single cough does not change it, and it speeds up right away when the room gets louder. QUIET never beeps. Volume is 0–100 %. The microphone ignores the device's own beep for 0.2 s, so the beep cannot keep the level up by itself. The cooldown only controls how Loud alerts are counted; it does not affect the beeping.
- **Loud message.** This text is shown under the banner while LOUD, up to 32 plain ASCII characters. The default is `PLEASE KEEP IT DOWN`.

The bottom of the page shows peak, average (energy-averaged Leq), the number of Loud alerts, and the time since the last alert. A long press of USER resets these statistics; so does **Reset Stats** in the portal.

## Power modes

### Always-on (USB power): default

While the Noise Monitor page is shown, the device stays awake:

- It samples continuously in 125 ms windows. Measuring continues during e-paper refreshes.
- The panel refreshes:
  - right away when the level reaches **Moderate** or **Loud**;
  - right away when the level returns to **Quiet**;
  - every *Display refresh* seconds otherwise (60–300 s, default 60).
- The black/white panel uses fast partial refresh, with a full refresh now and then to clear ghosting. The 3-color and 4-color panels have no fast partial refresh, so every update flashes the whole panel and takes about 15–30 s (27 s on the 4-color panel). The live dB reading is always available in the portal.
- The web portal stays reachable at the IP shown in the footer. The Noise tab shows a live meter that updates every second, and saved settings apply immediately without a restart.
- After a power cut the device returns straight to the Noise Monitor page.
- **Without WiFi.** Monitoring, the display and the beeper never depend on the network. If the configured WiFi cannot be joined within 40 s, the device starts its own access point and the page keeps running. The access point uses SSID `esp_dashboard_xxxxxx` and key `12345678`, and the portal is at `http://192.168.4.1`. The device keeps retrying the configured network in the background. When it joins, the footer switches to the new address and the access point stays up.

Use BOOT/USER short presses to leave the page. A long press of BOOT opens AP setup, as on every other page.

### Periodic (battery)

The device wakes every *Sample every* minutes (default 5), listens for *Sample length* seconds (default 10), shows the average level for that window, and goes back to deep sleep. The beep and alert still fire during a sample if the sustain time fits inside it. Sounds between samples are not detected, and the portal is only reachable during the normal config window (`PortalSec`).

## Calibration

The reading is an approximate dB SPL: `dB SPL = microphone dBFS + offset`. The offset defaults to 100, an estimate for a typical analog MEMS microphone at +30 dB PGA gain. The firmware does not apply A-weighting, so treat readings as relative unless you calibrate:

1. Put the device on the Noise Monitor page in always-on mode.
2. Hold a sound-level meter (or a phone meter app) next to the device in a steady sound.
3. In the portal, type the reference reading under **Calibration → Reference reads** and click **Match**.
4. Click **Save Noise Settings**.

## Web API

| Method | Path | Purpose |
|---|---|---|
| `GET` | `/api/noise` | Settings, limits, board support, page enabled flag, and live reading |
| `POST` | `/api/noise` | Partial JSON update; values are validated (400 with a message on bad input) and applied live |
| `POST` | `/api/noise/test-beep` | Play the alert tone (409 if the monitor is not running) |
| `POST` | `/api/noise/reset` | Clear peak, average and alert count |

Example:

```json
POST /api/noise
{ "moderateDb": 50, "loudDb": 65, "sustainSec": 5, "cooldownSec": 60,
  "beepEnabled": true, "beepVolume": 40, "mode": "always-on",
  "loudMessage": "QUIET PLEASE - LIBRARY" }
```

## Settings reference

| Setting | NVS key | Default | Range |
|---|---|---|---|
| Mode | `NoiseMode` | always-on | `always-on` / `periodic` |
| Moderate at | `NoiseModDb` | 34 dB | 30–119 |
| Loud at | `NoiseLoudDb` | 37 dB | 31–120, above Moderate |
| Sustain | `NoiseSustain` | 3 s | 0–60 |
| Cooldown | `NoiseCool` | 30 s | 0–3600 |
| Beep | `NoiseBeep` | on | on / off |
| Beep volume | `NoiseVol` | 60 % | 0–100 |
| Calibration offset | `NoiseCal` | 100 dB | 40–160 |
| Sample every (periodic) | `NoisePerMin` | 5 min | 1–120 |
| Sample length (periodic) | `NoisePerSec` | 10 s | 3–60 |
| Display refresh (always-on) | `NoiseRefSec` | 60 s | 60–300 |
| Loud message | `NoiseLoudMsg` | `PLEASE KEEP IT DOWN` | ≤ 32 ASCII chars |

## Implementation map

- `src/app/noise/noise_monitor_model.*`: pure logic covering classification, sustain/cooldown, statistics and the refresh policy. Unit tests are in `test/test_noise_monitor`.
- `src/app/noise/noise_monitor_service.*`: the sampling FreeRTOS task (core 0), live status and beep requests.
- `src/drivers/audio/es8311_audio.*`: ES8311 setup (I2S slave, 16 kHz/16-bit, analog mic, PGA +30 dB), RMS capture and tone output.
- `src/ui/layouts/epd_400x300/render_noise.*`: the e-paper page. Render tests are in `test/test_noise_render`.
- `src/app/dashboardApp.cpp`: `_runNoiseMonitorSession` (always-on) and `_measureNoiseOnce` (periodic).

## Hardware notes and limits

- The ES8311 register setup follows Espressif's esp-bsp driver. It has been compile-verified but **not yet verified on hardware**. If the reading stays at the floor (around 0–20 dB) on a working board, check the serial log for `ES8311` messages first.
- Always-on mode draws tens of mA with WiFi associated. Use USB power; on battery, choose periodic mode.

## Phone App (Bluetooth)

While the always-on Noise Monitor page is shown, the Android app in `mobile/noise_monitor_app` can show the live level and change every setting on this page over Bluetooth LE, without Wi-Fi. Changing settings or silencing beeps from the app requires pairing with the `BT PIN` shown at the bottom of the page. See [ble-protocol.md](ble-protocol.md).
