#pragma once

// NoiseBleService — BLE GATT server for the Android noise app.
//
// Runs only during the always-on Noise Monitor session. Anyone in range can
// read the live level, the settings and their limits. Changing settings and
// sending commands (silence, reset stats, test beep) needs a bonded link:
// Android asks for the 6-digit passkey shown on the e-paper Noise page.
//
// GATT callbacks run in the NimBLE host task, which has a small stack, so
// they only queue work; a worker task applies settings (NVS) and commands
// and sends the 1 Hz live notifications. Protocol: docs/ble-protocol.md.

#include <stdint.h>

class NoiseBleService {
public:
    // Start advertising as `deviceName`. Call after WiFi is set up (WiFi
    // modem sleep must be on while BLE runs). Returns false on failure; the
    // noise monitor keeps working without BLE.
    bool start(const char *deviceName);

    // Disconnect, stop the worker and release the BLE stack. Idempotent.
    void stop();

    bool isRunning() const;

    // Diagnostics (updated every 2 s by the worker).
    uint8_t connections() const;
    bool isAdvertising() const;
    uint32_t advertisingRestarts() const;  // times the watchdog had to restart it

    // Per-device pairing passkey (100000-999999). Generated once and kept in
    // NVS so a paired phone stays paired across restarts.
    static uint32_t passkey();
};

NoiseBleService &noiseBleService();
