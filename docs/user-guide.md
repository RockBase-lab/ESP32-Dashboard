# NM-EPD-420 Dashboard User Guide

## First Setup

1. Flash the complete image with `pio run -e nm-display-420 -t upload_all`.
2. If WiFi is not configured or cannot be joined within 40 s, the device starts its own access point, `esp_dashboard_xxxxxx` with key `12345678`. The display keeps running and the Noise Monitor, the default screen, keeps working. A long press of BOOT opens the full-screen AP setup page, which shows the SSID and key.
3. Connect to that access point.
4. Open `http://192.168.4.1`.
5. Set the WiFi SSID/password and device preferences.
6. Save Device and restart.

## Daily Use

- Page 0 is the legacy `PageWeather400x300::draw()` weather home.
- Managed pages are configured in the Web portal under Pages.
- BOOT short press moves to the next page while awake.
- USER short press moves to the previous page while awake.
- Focus Clock uses USER long press to start/stop the focus session.
- Noise Monitor (opt-in page) shows the sound level as QUIET / MODERATE / LOUD; USER long press resets its statistics. Thresholds and power mode are on the portal's Noise tab. See [noise-monitor.md](noise-monitor.md).
- The lower-left footer shows the current device IP when WiFi is connected.

## Web Portal

- Open `http://<device-ip>` while the device is awake or during the configured `PortalSec` window.
- Configuration changes are available directly from the device AP or local network.
- Only expose the configuration page on a trusted network.
- Save Pages updates enabled pages, order, and rotation metadata.
- Save Source updates only that source group.
- Save Device updates WiFi, units, time/date formats, and schedule.

## Power Mode

The **Power** setting in the device Schedule panel controls what the device does between refreshes:

| Mode | Behavior |
| --- | --- |
| **Auto** (default) | Stays awake while a computer is connected to the USB port, and deep sleeps otherwise. If the computer is disconnected while the device is waiting, it deep sleeps for the rest of the interval after 10 seconds. |
| **Always on** | Never sleeps. Use this when the device runs from a USB wall charger or power bank. |
| **Battery** | Deep sleeps between refreshes, as in earlier versions. Uses the least power. |

- Auto can only detect a computer, not a wall charger or power bank, because the board has no USB-power sense pin. On a charger, choose **Always on**.
- While awake, the USB serial port stays connected, so serial logs are not interrupted.
- While awake, a BOOT press is treated the same as waking from sleep with BOOT.
- Do not use **Always on** on battery power. The battery drains in hours instead of weeks.

## Notes

- Weather uses Open-Meteo by default and does not require an API key.
- Calendar requires direct ICS/iCal links; OAuth and cloud relay are intentionally not used.
- Portfolio positions are sensitive and are not returned by GET APIs.
- Cached Calendar, News, Finance, and Economic data may be shown as stale when the latest fetch fails.
