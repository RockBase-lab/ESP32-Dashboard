# Noise Monitor BLE Protocol

This is the GATT interface between the dashboard firmware and the Android app in `mobile/noise_monitor_app`.

| Side | Code |
| --- | --- |
| Firmware | `src/app/noise/noise_ble_protocol.*` (packet format), `src/app/noise/noise_ble_service.*` (GATT server) |
| App | `lib/ble/protocol.dart` (decoder and models), `lib/ble/noise_device.dart` (connection) |

Both sides test the same packet bytes (`test/test_noise_ble`, `test/live_packet_test.dart`). Change both together.

## When BLE is on

BLE runs only while the always-on Noise Monitor page is active. It stops when the device leaves the page, goes into AP setup, or is switched to periodic (battery) mode.

The device advertises the service UUID, and its name `NoiseMon-xxxxxx` is in the scan response. The suffix is the last three bytes of the Wi-Fi MAC, the same as the fallback AP's SSID. Up to two phones can connect at once.

## Security

| Operation | Pairing |
| --- | --- |
| Read live, config, limits and result | None. Anyone within about 10 m can read the level and settings. |
| Write config or command | Bonded, encrypted and authenticated (MITM). |

Pairing uses passkey entry. The device displays a 6-digit PIN, and the phone types it in.

- The PIN is generated once per device, stored in NVS under `BlePin`, and kept across restarts and reflashes. It appears on the e-paper Noise page as `BT PIN nnnnnn` and in a banner on the portal's Noise tab.
- To change the PIN, erase NVS. Paired phones then need to be removed in Android's Bluetooth settings and paired again.

## Service `7a1e0001-5c3b-4f2a-9d1e-6b8c4e2f9a10`

| UUID suffix | Name | Properties | Value |
| --- | --- | --- | --- |
| `7a1e0002-…` | Live | Read, Notify (1 Hz while connected) | 19-byte packet (below) |
| `7a1e0003-…` | Config | Read, Write (paired) | JSON (below) |
| `7a1e0004-…` | Limits | Read | JSON with the allowed ranges, the same as `limits` in `GET /api/noise` |
| `7a1e0005-…` | Command | Write (paired) | 1 byte: `1` silence, `2` reset statistics, `3` test beep, `4` learn thresholds from a quiet room |
| `7a1e0006-…` | Result | Read, Notify | JSON reply to each config write or command |

All UUIDs share the suffix `-5c3b-4f2a-9d1e-6b8c4e2f9a10`.

### Live packet (version 1, little-endian)

| Offset | Type | Field |
| --- | --- | --- |
| 0 | u8 | Version, `1`. Clients reject other versions and accept longer packets. |
| 1 | u8 | Level: 0 Quiet, 1 Moderate, 2 Loud |
| 2 | u8 | Flags (below) |
| 3 | u8 | Moderate threshold, dB |
| 4 | u8 | Loud threshold, dB |
| 5 | i16 | Current dB × 10 (one 125 ms window) |
| 7 | i16 | Smoothed dB × 10 (about 1 s, the value the display shows) |
| 9 | i16 | Peak dB × 10 |
| 11 | i16 | Average (Leq) dB × 10 |
| 13 | u16 | Loud alert count (saturates at 65535) |
| 15 | u16 | Seconds since the last alert. `0xFFFF` means none; larger values saturate at `0xFFFE`. |
| 17 | u8 | Quiet-room learn state: 0 idle, 1 listening, 2 done, 3 failed |
| 18 | u8 | Learn: seconds left while listening |

The flags in byte 2 are:

| Bit | Meaning |
| --- | --- |
| 0 | Running |
| 1 | Mic OK |
| 2 | Has reading |
| 3 | Beeping |
| 4 | Silenced |
| 5 | Has alerted |

The packet is 19 bytes, so it fits in one notification at the default 23-byte MTU. Bytes 17–18 were added after the first release without changing the version: the first release sent 17 bytes, and clients treat missing learn bytes as idle.

### Config JSON

The config uses the same fields and validation as the web portal's `/api/noise` config. Both use `applyNoiseConfigPatch` in `src/app/noise/noise_config_api.cpp`.

```json
{"mode":"always-on","moderateDb":39,"loudDb":47,"sustainSec":3,"cooldownSec":30,
 "beepEnabled":true,"beepVolume":60,"calibrationDb":100,"periodicMinutes":5,
 "periodicSampleSec":10,"refreshSec":60,"loudMessage":"PLEASE KEEP IT DOWN"}
```

- **Writing:** a write may contain any subset of the fields. Values above the MTU need a long (prepared) write; the app requests a 512-byte MTU and uses long writes.
- **Saving:** a valid write is saved to NVS and applied live. The display session reloads it, and the Config value updates.
- **Mode change:** setting `mode` to `periodic` ends the live session, so BLE turns off.

### Result JSON

```json
{"seq":12,"op":"config","ok":true}
{"seq":13,"op":"config","ok":false,"error":"Loud threshold must be higher than the Moderate threshold"}
```

`op` is one of `config`, `silence`, `reset`, `test-beep`, `learn-start`, `learn` or `command`. `seq` increases with each result.

A learn command first returns `learn-start`. About 30 s later the device sends `learn` with the result, then saves the thresholds (the Config value updates too):

```json
{"seq":14,"op":"learn","ok":true,"baselineDb":33.7,"moderateDb":36,"loudDb":40}
```

## Implementation notes

- **Host task:** GATT callbacks run in the NimBLE host task, which has a small stack. They only queue the write. A worker task (8 KB stack) saves settings, runs commands, and sends notifications.
- **Radio sharing:** Wi-Fi and BLE share the radio, and ESP-IDF requires Wi-Fi modem sleep while both run. `NoiseBleService::start` turns it on and sets the coexistence preference to BLE. It is set back to balanced on stop. With a weak Wi-Fi signal, BLE otherwise gets too little airtime: connections take 20–30 s and pairing times out.
- **Failed connections:** a phone connection that fails to establish (Android GATT error 133) ends advertising with no connect event. An advertising-complete callback restarts advertising at once, and the worker checks it every 2 s as a backstop. `/api/noise` reports `ble.advRestarts`, the number of times that backstop had to act.
- **Link timeout:** on connect, the device asks for a 30–50 ms connection interval and a 6 s supervision timeout, so short runs of missed radio slots don't drop the link.
