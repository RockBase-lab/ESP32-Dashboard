#pragma once

// Noise settings as JSON, shared by the web portal (/api/noise) and the BLE
// app (config characteristic) so both accept and validate exactly the same
// fields.

#include <Arduino.h>
#include <ArduinoJson.h>

#include "app/noise/noise_monitor_model.h"

// All twelve noise settings, e.g. {"mode":"always-on","moderateDb":55,...}.
void noiseConfigToJson(JsonObject obj, const NoiseConfig &noise);

// Allowed ranges for each setting (what the clients validate against).
void noiseLimitsToJson(JsonObject obj);

// Applies a JSON patch (any subset of the fields) on top of the stored noise
// settings. On success persists the normalized config, hands it to a running
// monitor, bumps the settings generation and returns it in `out`. Returns
// false with a user-facing `error` for malformed or out-of-range input; then
// nothing is saved.
bool applyNoiseConfigPatch(const char *json, NoiseConfig &out, String &error);
