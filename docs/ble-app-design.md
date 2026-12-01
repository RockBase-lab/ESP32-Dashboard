# BLE Live Noise App (Android, Flutter): Design Proposal

Status: implemented (v1). App: `mobile/noise_monitor_app`. Protocol: [ble-protocol.md](ble-protocol.md).

Decisions: reading needs no pairing; the app edits all noise settings (pairing required); foreground only; distributed as a sideloaded APK.

## Goal

An Android app that connects to the dashboard over Bluetooth Low Energy and shows the noise level in real time. It works without Wi-Fi, so it works when the device is on its fallback access point or has no network at all.

## Scope

**Version 1:**
- Scan for nearby dashboards and connect to one.
- Live meter: smoothed dB, level (Quiet / Moderate / Loud), peak, average, alert count, beeping and silenced state. Updates about once per second.
- **Silence** button (same as BOOT) and **Reset stats** button.
- Reconnect automatically when the device comes back in range.

**Later:**
- Edit thresholds, sustain, cooldown and beep volume from the app.
- A rolling 10-minute chart.
- An Android notification when the level reaches Loud while the app is in the background.

**Out of scope:** iOS (Flutter makes it possible later), internet or cloud relay, and Wi-Fi setup over BLE.

## Firmware side

The ESP32-S3 supports BLE and Wi-Fi at the same time, sharing one radio. The NimBLE stack (`h2zero/NimBLE-Arduino` 2.x, compatible with Arduino-ESP32 3.x) uses about half the flash and RAM of the default Bluedroid stack, so it is the recommended choice. The 16 MB OTA partitions have plenty of room.

- **When it runs:** advertising starts with the always-on Noise Monitor session and stops when the session ends. BLE is never on during deep sleep or in periodic (battery) mode.
- **Device name:** `NoiseMon-xxxxxx`, the same suffix as the fallback AP SSID.

### GATT service

| Characteristic | Properties | Contents |
| --- | --- | --- |
| Live status | Read, Notify (1 Hz) | Packed little-endian struct, version byte first: smoothed dB ×10 (int16), current dB ×10, peak ×10, average ×10, level (u8), flags (beeping, silenced, mic OK), alert count (u16), Moderate and Loud thresholds (u8 each). About 16 bytes, so it fits in one packet without MTU negotiation. |
| Command | Write (bonded) | 1 = silence, 2 = reset stats. |
| Config (later) | Read, Write (bonded) | The same JSON as `GET/POST /api/noise`, validated by the same code. |

All UUIDs share one random 128-bit base.

### Security

- Reading the live level needs no pairing. A noise reading is low-sensitivity data, but anyone within about 10 m can read it.
- Commands and config writes require a bonded, encrypted link. Pairing uses passkey entry: the device shows a 6-digit code on the e-paper screen and the user types it in the app. This blocks nearby strangers from silencing alerts or changing thresholds.
- The device stores at most a few bonds. A "Forget phones" button in the portal clears them.

### Cost on the device

- About 100–150 KB of flash and 30–50 KB of RAM with NimBLE.
- Advertising and one connection add a few milliamps. This only matters on battery, where BLE is already off.
- Coexistence can add latency to Wi-Fi traffic, but the portal and BLE both stay usable at these data rates.

## Android app (Flutter)

- **Packages:** `flutter_blue_plus` for BLE, `permission_handler` for permissions, and a light state-management package (`provider` or `riverpod`).
- **Android:** minSdk 23. Android 12 and later need the `BLUETOOTH_SCAN` permission (with `neverForLocation`) and `BLUETOOTH_CONNECT`. Older versions need location permission to scan.
- **Screens:**
  1. *Devices:* a scan list filtered by the service UUID, with the signal strength of each device.
  2. *Live:* a large dB number, a colored level band (green, amber or red) with threshold markers, peak/average/alerts, a beeping indicator, and Silence and Reset buttons.
  3. *Settings (later):* threshold editing.
- **Location:** `mobile/noise_monitor_app/` in this repository, so the GATT layout and firmware change together. A shared `docs/ble-protocol.md` holds the byte layout.
- **Testing:** unit tests for packet decoding against fixed byte arrays, and firmware unit tests for packet encoding against the same arrays.

## Plan

1. Firmware: write the packet encoder and its native unit test.
2. Firmware: add the NimBLE service with live status and commands, without bonding. Verify with nRF Connect.
3. Flutter app: build the Devices and Live screens, and add the decoder test.
4. Firmware and app: add passkey bonding for commands.
5. Later: config editing, a chart and background alerts.

Steps 1–3 deliver a working live view.
