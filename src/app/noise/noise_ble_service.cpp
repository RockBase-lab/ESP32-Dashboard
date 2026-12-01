#include "noise_ble_service.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <NimBLEDevice.h>
#include <WiFi.h>
#include <esp_coexist.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <cmath>
#include <string>

#include "app/config/nvs_table.h"
#include "app/config/settings.h"
#include "app/noise/noise_ble_protocol.h"
#include "app/noise/noise_config_api.h"
#include "app/noise/noise_monitor_service.h"
#include "utils/logger.h"

static const char *TAG = "NoiseBLE";

namespace {
constexpr uint8_t kMaxConnections = 2;
constexpr uint32_t kLiveIntervalMs = 1000;
constexpr uint32_t kWorkerTickMs = 50;
constexpr uint32_t kAdvCheckMs = 2000;
constexpr size_t kMaxConfigBytes = 512;

struct BleState {
    SemaphoreHandle_t lock = nullptr;
    TaskHandle_t worker = nullptr;
    volatile bool running = false;
    volatile bool stopRequested = false;
    volatile bool workerDone = true;
    // Work queued by GATT callbacks (host task) for the worker.
    bool configPending = false;
    std::string configPatch;
    uint8_t commandPending = 0;  // NoiseBleCommand, 0 = none
    uint32_t resultSeq = 0;
    volatile uint8_t connections = 0;   // diagnostics for /api/noise
    volatile bool advertising = false;
    volatile uint32_t advRestarts = 0;
    NimBLECharacteristic *live = nullptr;
    NimBLECharacteristic *config = nullptr;
    NimBLECharacteristic *limits = nullptr;
    NimBLECharacteristic *command = nullptr;
    NimBLECharacteristic *result = nullptr;
};
BleState g;

class Lock {
public:
    Lock() { xSemaphoreTake(g.lock, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(g.lock); }
};

std::string configJson(const NoiseConfig &noise) {
    JsonDocument doc;
    noiseConfigToJson(doc.to<JsonObject>(), noise);
    std::string out;
    serializeJson(doc, out);
    return out;
}

std::string limitsJson() {
    JsonDocument doc;
    noiseLimitsToJson(doc.to<JsonObject>());
    std::string out;
    serializeJson(doc, out);
    return out;
}

void publishResult(const char *op, bool ok, const String &error) {
    JsonDocument doc;
    doc["seq"] = ++g.resultSeq;
    doc["op"] = op;
    doc["ok"] = ok;
    if (!ok) {
        doc["error"] = error.c_str();
    }
    std::string out;
    serializeJson(doc, out);
    g.result->setValue(out);
    g.result->notify();
}

void publishLive(bool notify) {
    const NoiseLiveStatus live = noiseMonitorService().status();
    const NoiseConfig cfg = noiseMonitorService().config();
    NoiseBleLiveInput in;
    in.running = live.running;
    in.micOk = live.micOk;
    in.hasReading = live.sampleCount > 0;
    in.beeping = live.beeping;
    in.silenced = live.silenced;
    in.hasAlerted = live.hasAlerted;
    in.level = live.level;
    in.currentDb = live.currentDb;
    in.smoothedDb = live.smoothedDb;
    in.peakDb = live.peakDb;
    in.averageDb = live.averageDb;
    in.alertCount = live.alertCount;
    in.secondsSinceAlert = live.secondsSinceAlert;
    in.moderateDb = cfg.moderateDb;
    in.loudDb = cfg.loudDb;
    in.learnState = static_cast<uint8_t>(live.learnState);
    in.learnSecondsLeft = live.learnSecondsLeft;
    uint8_t packet[kNoiseBleLiveSize];
    const size_t len = encodeNoiseBleLive(in, packet, sizeof(packet));
    g.live->setValue(packet, len);
    if (notify) {
        g.live->notify();
    }
}

void runCommand(uint8_t command) {
    NoiseMonitorService &service = noiseMonitorService();
    switch (static_cast<NoiseBleCommand>(command)) {
        case NoiseBleCommand::Silence:
            service.requestSilence();
            log_i(TAG, "App silenced the warning beeps");
            publishResult("silence", true, "");
            return;
        case NoiseBleCommand::ResetStats:
            service.requestStatsReset();
            publishResult("reset", true, "");
            return;
        case NoiseBleCommand::LearnQuiet:
            if (service.requestLearnQuiet()) {
                publishResult("learn-start", true, "");
            } else {
                publishResult("learn-start", false,
                              "Cannot start: the monitor is not running or is already listening.");
            }
            return;
        case NoiseBleCommand::TestBeep:
            if (service.requestTestBeep()) {
                publishResult("test-beep", true, "");
            } else {
                publishResult("test-beep", false, "The noise monitor is not running.");
            }
            return;
    }
    publishResult("command", false, "Unknown command");
}

void workerTask(void *) {
    uint32_t lastLiveMs = 0;
    uint32_t lastAdvCheckMs = 0;
    uint32_t seenGeneration = NoiseMonitorService::settingsGeneration();
    uint32_t seenLearnSeq = noiseMonitorService().status().learnSeq;
    NimBLEServer *server = NimBLEDevice::getServer();
    while (!g.stopRequested) {
        bool hasConfig = false;
        std::string patch;
        uint8_t command = 0;
        {
            Lock lock;
            if (g.configPending) {
                hasConfig = true;
                patch.swap(g.configPatch);
                g.configPending = false;
            }
            command = g.commandPending;
            g.commandPending = 0;
        }

        if (hasConfig) {
            NoiseConfig saved;
            String error;
            const bool ok = applyNoiseConfigPatch(patch.c_str(), saved, error);
            log_i(TAG, "App settings write: %s", ok ? "saved" : error.c_str());
            publishResult("config", ok, error);
        }
        if (command != 0) {
            runCommand(command);
        }

        // A quiet-room learn finished: tell the app what it set.
        {
            const NoiseLiveStatus live = noiseMonitorService().status();
            if (live.learnSeq != seenLearnSeq) {
                seenLearnSeq = live.learnSeq;
                JsonDocument doc;
                doc["seq"] = ++g.resultSeq;
                doc["op"] = "learn";
                doc["ok"] = live.learnState == NoiseLearnState::Done;
                if (live.learnState == NoiseLearnState::Done) {
                    doc["baselineDb"] = std::round(live.learnBaselineDb * 10.0f) / 10.0f;
                    doc["moderateDb"] = live.learnModerateDb;
                    doc["loudDb"] = live.learnLoudDb;
                } else {
                    doc["error"] = "Too few readings. Try again.";
                }
                std::string out;
                serializeJson(doc, out);
                g.result->setValue(out);
                g.result->notify();
            }
        }

        // Keep the readable settings in step with saves from any source
        // (web portal, this app). The session reloads its copy the same way.
        const uint32_t generation = NoiseMonitorService::settingsGeneration();
        if (generation != seenGeneration || hasConfig) {
            seenGeneration = generation;
            g.config->setValue(configJson(noiseMonitorService().config()));
        }

        const uint32_t now = millis();
        // Advertising must run whenever a connection slot is free. NimBLE's
        // restart-on-disconnect can miss (e.g. a link that died during an
        // Android GATT 133 retry), leaving the board invisible until reboot.
        if (now - lastAdvCheckMs >= kAdvCheckMs) {
            lastAdvCheckMs = now;
            const uint8_t connected = server != nullptr ? server->getConnectedCount() : 0;
            g.connections = connected;
            NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
            g.advertising = adv->isAdvertising();
            if (connected < kMaxConnections && !g.advertising) {
                const bool ok = NimBLEDevice::startAdvertising();
                g.advertising = ok;
                ++g.advRestarts;
                log_w(TAG, "Advertising was off with %u connection(s); restart %s", connected,
                      ok ? "ok" : "failed");
            }
        }
        if (now - lastLiveMs >= kLiveIntervalMs) {
            lastLiveMs = now;
            // Keep the readable value fresh even with nobody subscribed, so
            // a phone's first read right after connecting is current.
            publishLive(server != nullptr && server->getConnectedCount() > 0);
        }
        vTaskDelay(pdMS_TO_TICKS(kWorkerTickMs));
    }
    g.workerDone = true;
    vTaskDelete(nullptr);
}

class ServerCallbacks : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer *server, NimBLEConnInfo &info) override {
        log_i(TAG, "Phone connected: %s", info.getAddress().toString().c_str());
        // 30-50 ms interval, 6 s supervision timeout: WiFi shares the radio,
        // so ride out runs of missed connection events instead of dropping.
        server->updateConnParams(info.getConnHandle(), 24, 40, 0, 600);
        if (server->getConnectedCount() < kMaxConnections) {
            NimBLEDevice::startAdvertising();
        }
    }
    void onDisconnect(NimBLEServer *, NimBLEConnInfo &info, int reason) override {
        log_i(TAG, "Phone disconnected: %s reason=%d", info.getAddress().toString().c_str(),
              reason);
        // advertiseOnDisconnect (on by default) restarts advertising.
    }
    uint32_t onPassKeyDisplay() override {
        log_i(TAG, "Pairing request: enter the PIN shown on the Noise page");
        return NoiseBleService::passkey();
    }
    void onAuthenticationComplete(NimBLEConnInfo &info) override {
        if (!info.isEncrypted() || !info.isAuthenticated()) {
            log_w(TAG, "Pairing failed or not authenticated");
        } else {
            log_i(TAG, "Phone paired: %s", info.getAddress().toString().c_str());
        }
    }
};

class ConfigCallbacks : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic *chr, NimBLEConnInfo &) override {
        const NimBLEAttValue &value = chr->getValue();
        Lock lock;
        g.configPatch.assign(reinterpret_cast<const char *>(value.data()), value.size());
        g.configPending = true;
    }
};

class CommandCallbacks : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic *chr, NimBLEConnInfo &) override {
        const NimBLEAttValue &value = chr->getValue();
        if (value.size() < 1) {
            return;
        }
        Lock lock;
        g.commandPending = value.data()[0];
    }
};

ServerCallbacks gServerCallbacks;
ConfigCallbacks gConfigCallbacks;
CommandCallbacks gCommandCallbacks;
}  // namespace

uint32_t NoiseBleService::passkey() {
    static uint32_t cached = 0;
    if (cached != 0) {
        return cached;
    }
    Settings settings(NVS_NAMESPACE_WEATHER, true);
    int32_t stored = settings.GetI32(NVS_KEY_BLE_PASSKEY, 0);
    if (stored < 100000 || stored > 999999) {
        stored = static_cast<int32_t>(noiseBlePasskeyFromRandom(esp_random()));
        settings.SetI32(NVS_KEY_BLE_PASSKEY, stored);
        settings.Commit();
        log_i(TAG, "Generated a new BLE pairing PIN");
    }
    cached = static_cast<uint32_t>(stored);
    return cached;
}

bool NoiseBleService::isRunning() const {
    return g.running;
}

uint8_t NoiseBleService::connections() const {
    return g.running ? g.connections : 0;
}

bool NoiseBleService::isAdvertising() const {
    return g.running && g.advertising;
}

uint32_t NoiseBleService::advertisingRestarts() const {
    return g.advRestarts;
}

bool NoiseBleService::start(const char *deviceName) {
    if (g.running) {
        return true;
    }
    if (g.lock == nullptr) {
        g.lock = xSemaphoreCreateMutex();
    }
    // WiFi and BLE share the radio; IDF requires WiFi modem sleep while both
    // run (WIFI_PS_NONE + BT aborts in esp_wifi).
    if (WiFi.getMode() != WIFI_OFF) {
        WiFi.setSleep(true);
    }

    if (!NimBLEDevice::init(deviceName)) {
        log_e(TAG, "NimBLE init failed");
        return false;
    }
    NimBLEDevice::setMTU(517);
    // Bonding + MITM + secure connections; the device only displays a PIN.
    NimBLEDevice::setSecurityAuth(true, true, true);
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
    NimBLEDevice::setSecurityPasskey(passkey());

    NimBLEServer *server = NimBLEDevice::createServer();
    server->setCallbacks(&gServerCallbacks, false);
    server->advertiseOnDisconnect(true);

    NimBLEService *svc = server->createService(NOISE_BLE_SERVICE_UUID);
    g.live = svc->createCharacteristic(NOISE_BLE_LIVE_UUID,
                                       NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY,
                                       kNoiseBleLiveSize);
    g.config = svc->createCharacteristic(
        NOISE_BLE_CONFIG_UUID,
        NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC |
            NIMBLE_PROPERTY::WRITE_AUTHEN,
        kMaxConfigBytes);
    g.limits = svc->createCharacteristic(NOISE_BLE_LIMITS_UUID, NIMBLE_PROPERTY::READ,
                                         kMaxConfigBytes);
    g.command = svc->createCharacteristic(
        NOISE_BLE_COMMAND_UUID,
        NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::WRITE_AUTHEN, 4);
    g.result = svc->createCharacteristic(NOISE_BLE_RESULT_UUID,
                                         NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY, 256);
    g.config->setCallbacks(&gConfigCallbacks);
    g.command->setCallbacks(&gCommandCallbacks);

    g.config->setValue(configJson(noiseMonitorService().config()));
    g.limits->setValue(limitsJson());
    g.result->setValue(std::string("{}"));
    publishLive(false);

    NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
    NimBLEAdvertisementData advData;
    advData.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
    advData.addServiceUUID(NOISE_BLE_SERVICE_UUID);
    NimBLEAdvertisementData scanData;
    scanData.setName(deviceName);
    adv->setAdvertisementData(advData);
    adv->setScanResponseData(scanData);
    adv->enableScanResponse(true);
    // A phone connection that fails to establish (Android GATT 133, usually
    // a missed first connection event while WiFi has the radio) ends
    // advertising with no connect event; restart it at once so the phone's
    // retry finds the board.
    adv->setAdvertisingCompleteCallback([](NimBLEAdvertising *a) {
        NimBLEServer *srv = NimBLEDevice::getServer();
        if (g.running && !g.stopRequested && srv != nullptr &&
            srv->getConnectedCount() < kMaxConnections) {
            a->start();
        }
    });
    // Give BLE the larger share of the radio while the app may be in use;
    // WiFi only carries the settings page here.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    esp_coex_preference_set(ESP_COEX_PREFER_BT);
#pragma GCC diagnostic pop
    if (!adv->start()) {
        log_e(TAG, "Advertising failed to start");
        NimBLEDevice::deinit(true);
        return false;
    }

    g.stopRequested = false;
    g.workerDone = false;
    g.configPending = false;
    g.commandPending = 0;
    if (xTaskCreate(workerTask, "noise_ble", 8192, nullptr, 2, &g.worker) != pdPASS) {
        log_e(TAG, "Worker task failed to start");
        g.workerDone = true;
        NimBLEDevice::deinit(true);
        return false;
    }
    g.running = true;
    log_i(TAG, "Advertising as %s (bonds=%d)", deviceName, NimBLEDevice::getNumBonds());
    return true;
}

void NoiseBleService::stop() {
    if (!g.running) {
        return;
    }
    g.stopRequested = true;
    const uint32_t start = millis();
    while (!g.workerDone && millis() - start < 3000UL) {
        delay(10);
    }
    g.worker = nullptr;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    esp_coex_preference_set(ESP_COEX_PREFER_BALANCE);
#pragma GCC diagnostic pop
    NimBLEDevice::deinit(true);
    g.live = g.config = g.limits = g.command = g.result = nullptr;
    g.running = false;
    log_i(TAG, "Stopped");
}

NoiseBleService &noiseBleService() {
    static NoiseBleService service;
    return service;
}
