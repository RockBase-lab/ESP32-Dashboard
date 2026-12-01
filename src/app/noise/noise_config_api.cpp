#include "noise_config_api.h"

#include <mutex>

#include "app/config/app_config.h"
#include "app/noise/noise_monitor_service.h"
#include "utils/logger.h"

static const char *TAG = "NoiseCfg";

void noiseConfigToJson(JsonObject obj, const NoiseConfig &noise) {
    obj["mode"] = noiseModeName(noise.mode);
    obj["moderateDb"] = noise.moderateDb;
    obj["loudDb"] = noise.loudDb;
    obj["sustainSec"] = noise.sustainSec;
    obj["cooldownSec"] = noise.cooldownSec;
    obj["beepEnabled"] = noise.beepEnabled;
    obj["beepVolume"] = noise.beepVolume;
    obj["calibrationDb"] = noise.calibrationDb;
    obj["periodicMinutes"] = noise.periodicMinutes;
    obj["periodicSampleSec"] = noise.periodicSampleSec;
    obj["refreshSec"] = noise.refreshSec;
    obj["loudMessage"] = noise.loudMessage.c_str();
}

void noiseLimitsToJson(JsonObject obj) {
    obj["dbMin"] = kNoiseDbMin;
    obj["dbMax"] = kNoiseDbMax;
    obj["sustainMax"] = kNoiseMaxSustainSec;
    obj["cooldownMax"] = kNoiseMaxCooldownSec;
    obj["calibrationMin"] = kNoiseMinCalibrationDb;
    obj["calibrationMax"] = kNoiseMaxCalibrationDb;
    obj["periodicMinutesMax"] = kNoiseMaxPeriodicMinutes;
    obj["sampleSecMin"] = kNoiseMinPeriodicSampleSec;
    obj["sampleSecMax"] = kNoiseMaxPeriodicSampleSec;
    obj["refreshSecMin"] = kNoiseMinRefreshSec;
    obj["refreshSecMax"] = kNoiseMaxRefreshSec;
    obj["messageMax"] = static_cast<int>(kNoiseMaxMessageLength);
    obj["hysteresisDb"] = kNoiseHysteresisDb;
}

bool applyNoiseConfigPatch(const char *json, NoiseConfig &out, String &error) {
    // The web server and the BLE worker can both save; serialize the
    // load-modify-save so one patch cannot overwrite the other.
    static std::mutex patchMutex;
    std::lock_guard<std::mutex> lock(patchMutex);
    JsonDocument doc;
    if (deserializeJson(doc, json ? json : "") != DeserializationError::Ok || !doc.is<JsonObject>()) {
        error = "invalid JSON";
        return false;
    }
    JsonObjectConst obj = doc.as<JsonObjectConst>();
    AppConfig cfg;
    loadAppConfig(cfg);
    NoiseConfig noise = noiseConfigFromAppConfig(cfg);

    bool ok = true;
    auto readInt = [&](const char *key, int lo, int hi, int &field) {
        JsonVariantConst v = obj[key];
        if (v.isNull()) {
            return;
        }
        if (!v.is<int>() || v.as<int>() < lo || v.as<int>() > hi) {
            error = String(key) + " must be a whole number from " + lo + " to " + hi;
            ok = false;
            return;
        }
        field = v.as<int>();
    };
    auto readU16 = [&](const char *key, int lo, int hi, uint16_t &field) {
        int value = field;
        readInt(key, lo, hi, value);
        field = static_cast<uint16_t>(value);
    };

    JsonVariantConst modeVar = obj["mode"];
    if (!modeVar.isNull()) {
        NoiseMode mode;
        if (!modeVar.is<const char *>() || !parseNoiseMode(modeVar.as<const char *>(), mode)) {
            error = "mode must be \"always-on\" or \"periodic\"";
            return false;
        }
        noise.mode = mode;
    }
    readInt("moderateDb", kNoiseDbMin, kNoiseDbMax - 1, noise.moderateDb);
    readInt("loudDb", kNoiseDbMin + 1, kNoiseDbMax, noise.loudDb);
    readU16("sustainSec", 0, kNoiseMaxSustainSec, noise.sustainSec);
    readU16("cooldownSec", 0, kNoiseMaxCooldownSec, noise.cooldownSec);
    int volume = noise.beepVolume;
    readInt("beepVolume", 0, 100, volume);
    noise.beepVolume = static_cast<uint8_t>(volume);
    readInt("calibrationDb", kNoiseMinCalibrationDb, kNoiseMaxCalibrationDb, noise.calibrationDb);
    readU16("periodicMinutes", 1, kNoiseMaxPeriodicMinutes, noise.periodicMinutes);
    readU16("periodicSampleSec", kNoiseMinPeriodicSampleSec, kNoiseMaxPeriodicSampleSec,
            noise.periodicSampleSec);
    readU16("refreshSec", kNoiseMinRefreshSec, kNoiseMaxRefreshSec, noise.refreshSec);
    if (!ok) {
        return false;
    }
    JsonVariantConst beepVar = obj["beepEnabled"];
    if (!beepVar.isNull()) {
        if (!beepVar.is<bool>()) {
            error = "beepEnabled must be true or false";
            return false;
        }
        noise.beepEnabled = beepVar.as<bool>();
    }
    JsonVariantConst msgVar = obj["loudMessage"];
    if (!msgVar.isNull()) {
        if (!msgVar.is<const char *>()) {
            error = "loudMessage must be text";
            return false;
        }
        noise.loudMessage = msgVar.as<const char *>();
    }
    if (noise.loudDb <= noise.moderateDb) {
        error = "Loud threshold must be higher than the Moderate threshold";
        return false;
    }

    out = normalizeNoiseConfig(noise);
    applyNoiseConfigToAppConfig(cfg, out);
    saveAppConfig(cfg);
    NoiseMonitorService::bumpSettingsGeneration();
    if (noiseMonitorService().isRunning()) {
        noiseMonitorService().applyConfig(out);
    }
    log_i(TAG, "Noise settings saved: mode=%s moderate=%d loud=%d sustain=%u cooldown=%u beep=%d",
          noiseModeName(out.mode), out.moderateDb, out.loudDb,
          static_cast<unsigned>(out.sustainSec), static_cast<unsigned>(out.cooldownSec),
          out.beepEnabled ? 1 : 0);
    return true;
}
