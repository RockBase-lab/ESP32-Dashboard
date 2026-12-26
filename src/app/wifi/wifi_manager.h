#pragma once

#include <Arduino.h>

// WifiManager — connect to an AP, sync time via SNTP, and disconnect.
class WifiManager {
public:
    // Connect to the given SSID. Returns true when an IP is obtained.
    // Blocks until connected or a timeout (~15 s) is reached.
    bool connect(const String &ssid, const String &password);

    // Synchronize the system clock via SNTP.
    // posixTz is a POSIX TZ string, e.g. "CET-1CEST,M3.5.0/2,M10.5.0/3".
    // Falls back to HTTP time sources when all NTP (UDP) servers fail.
    void syncTime(const char *posixTz);

    // HTTP-based time sync for networks that block UDP/NTP.
    // Tries JSON time APIs first, then plain-HTTP Date headers.
    bool syncTimeHttp(const char *posixTz);

    // Disconnect WiFi and power down the radio.
    void disconnect();

    // Switch to SoftAP mode with the given SSID (open network, no password).
    // Default IP: 192.168.4.1. Call webServer.start() after this.
    void startAP(const String &ssid, const String &password = "");
};
