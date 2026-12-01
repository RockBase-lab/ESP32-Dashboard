#include "dashboardApp.h"
#include "bsp/IBoard.h"
#include "app/cache/cache_store.h"
#include "app/display/display_page_state.h"
#include "app/calendar/calendar_page_adapter.h"
#include "app/calendar/ics_parser.h"
#include "app/calendar/recurrence_engine.h"
#include "app/calendar/timezone_resolver.h"
#include "app/finance/economic_feed_provider.h"
#include "app/finance/portfolio_store.h"
#include "app/finance/stooq_csv_provider.h"
#include "app/input/button_controller.h"
#include "app/net/secure_http_client.h"
#include "app/news/rss_atom_provider.h"
#include "app/page/page_manager.h"
#include "app/power/wake_coordinator.h"
#include "app/render/render_coordinator.h"
#include "app/scheduler/sync_scheduler.h"
#include "app/security/secret_store.h"
#include "app/source/source_runtime_cache.h"
#include "app/time/focus_clock_controller.h"
#include "app/time/focus_clock_model.h"
#include "app/noise/noise_monitor_model.h"
#include "app/noise/noise_ble_service.h"
#include "app/noise/noise_monitor_service.h"
#include "ui/layouts/epd_400x300/render_noise.h"
#include "ui/ui_layout.h"
#include "ui/components/calm_grid.h"
#if defined(UI_LAYOUT_EPD_400x300)
#include "ui/canvas/gfx_surface.h"
#include "ui/layouts/epd_400x300/render_agenda.h"
#include "ui/layouts/epd_400x300/render_calendar.h"
#include "ui/layouts/epd_400x300/render_finance.h"
#include "ui/layouts/epd_400x300/render_home_weather.h"
#include "ui/layouts/epd_400x300/render_news.h"
#include "ui/layouts/epd_400x300/render_overview.h"
#include "ui/layouts/epd_400x300/render_time.h"
#include "ui/layouts/epd_400x300/render_weather.h"
#include "app/weather/weather_page_adapter.h"
#include "app/weather/home_weather_snapshot.h"
#endif
#include "app/config/app_config.h"
#include "app/power/power_mode.h"
#include <esp_timer.h>
#include "app/memory/capacity_profile.h"
#include "app/weather/weather.h"
#include "app/wifi/wifi_manager.h"
#include "app/web/web_server.h"
#include "app/locale/locale_mgr.h"
#include "utils/logger.h"
#include <DNSServer.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <esp_attr.h>
#include <esp_sleep.h>
#include <esp_mac.h>
#include <time.h>
#include <utility>
#include <vector>

static const char *TAG = "DashboardApp";

extern const uint8_t _binary_src_assets_certs_mozilla_crt_bundle_bin_start[]
    asm("_binary_src_assets_certs_mozilla_crt_bundle_bin_start");
extern const uint8_t _binary_src_assets_certs_mozilla_crt_bundle_bin_end[]
    asm("_binary_src_assets_certs_mozilla_crt_bundle_bin_end");

// ── RTC-retained state (survives deep sleep) ───────────────────────────────
RTC_DATA_ATTR uint8_t DashboardApp::_failCount = 0;
RTC_DATA_ATTR bool    DashboardApp::_coldBoot  = true;
RTC_DATA_ATTR bool    DashboardApp::_apMode    = false;
RTC_DATA_ATTR bool    DashboardApp::_restorePersistedPage = false;
RTC_DATA_ATTR ButtonAction DashboardApp::_lastButtonAction = ButtonAction::None;
RTC_DATA_ATTR FocusClockRuntimeState DashboardApp::_focusClockState;
DashboardApp::AwakeWake DashboardApp::_awakeWake = DashboardApp::AwakeWake::None;

namespace {
// SoftAP credentials shared by AP setup mode and the WiFi-failure fallback AP.
constexpr const char *kApPassword = "12345678";
void apSsidForThisDevice(char *out, size_t len) {
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, len, "esp_dashboard_%02x%02x%02x", mac[3], mac[4], mac[5]);
}
// True while the WiFi-failure fallback SoftAP is up (display keeps running).
bool fallbackApActive() {
    return (WiFi.getMode() & WIFI_AP) != 0;
}
// Wake cause of the current cycle (real, or substituted after an awake wait).
esp_sleep_wakeup_cause_t gCycleWakeCause = ESP_SLEEP_WAKEUP_UNDEFINED;
// Auto power mode: how long the USB host may be absent before the device
// gives up waiting awake and deep sleeps (rides out a brief re-enumeration).
constexpr uint64_t kUsbHostLostGraceUs = 10ULL * 1000000ULL;
#if defined(UI_LAYOUT_EPD_400x300)
FinancePageSnapshot gFinanceSnapshot;
NewsPageSnapshot gNewsSnapshot;
#endif
// Latest noise-monitor snapshot, rendered by the NoiseMonitor page.
NoisePageSnapshot gNoiseSnapshot;
// Periodic mode wakes from deep sleep for every sample; remember the last
// Loud alert so the page can say "LAST ALERT 25 MIN AGO" across wakes.
RTC_DATA_ATTR int64_t gNoiseLastAlertUtc = 0;
RTC_DATA_ATTR uint32_t gNoisePeriodicAlerts = 0;
// Full refresh after this many consecutive partial refreshes (BW panel) to
// clear partial-update ghosting during a long always-on session.
constexpr uint32_t kNoiseMaxConsecutivePartials = 20;

constexpr uint32_t kFocusButtonPollSleepMs = 500UL;

const char *buttonActionName(ButtonAction action) {
    switch (action) {
    case ButtonAction::NextPage: return "NextPage";
    case ButtonAction::PreviousPage: return "PreviousPage";
    case ButtonAction::SyncCurrent: return "SyncCurrent";
    case ButtonAction::OpenConfig: return "OpenConfig";
    case ButtonAction::RecoveryAp: return "RecoveryAp";
    case ButtonAction::None:
    default:
        return "None";
    }
}

uint32_t fnv1aAdd(uint32_t hash, uint32_t value) {
    for (uint8_t i = 0; i < 4; ++i) {
        hash ^= static_cast<uint8_t>((value >> (i * 8)) & 0xFF);
        hash *= 16777619UL;
    }
    return hash;
}

uint32_t fnv1aAddString(uint32_t hash, const String &value) {
    for (size_t i = 0; i < value.length(); ++i) {
        hash ^= static_cast<uint8_t>(value[i]);
        hash *= 16777619UL;
    }
    return hash;
}

uint32_t scaledFloatHash(float value, float scale) {
    if (isnan(value)) {
        return 0xFFFFFFFFUL;
    }
    return static_cast<uint32_t>(static_cast<int32_t>(value * scale));
}

#if defined(UI_LAYOUT_EPD_400x300)
std::string asciiUpper(std::string value) {
    for (char &ch : value) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return value;
}

std::string trimAsciiCopy(const std::string &value) {
    size_t begin = 0;
    while (begin < value.size() && std::isspace(static_cast<unsigned char>(value[begin]))) {
        ++begin;
    }
    size_t end = value.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1]))) {
        --end;
    }
    return value.substr(begin, end - begin);
}

struct WeatherLocationParts {
    std::string city;
    std::string region;
    std::string country;
};

WeatherLocationParts splitWeatherLocation(const String &value) {
    WeatherLocationParts parts;
    std::string raw = asciiUpper(value.c_str());
    raw = trimAsciiCopy(raw);
    if (raw.empty()) {
        return parts;
    }

    const size_t firstComma = raw.find(',');
    if (firstComma == std::string::npos) {
        parts.city = raw;
        return parts;
    }

    parts.city = trimAsciiCopy(raw.substr(0, firstComma));
    const size_t secondComma = raw.find(',', firstComma + 1);
    if (secondComma == std::string::npos) {
        parts.region = trimAsciiCopy(raw.substr(firstComma + 1));
        return parts;
    }

    parts.region = trimAsciiCopy(raw.substr(firstComma + 1, secondComma - firstComma - 1));
    parts.country = trimAsciiCopy(raw.substr(secondComma + 1));
    return parts;
}

std::string weatherConditionFromCode(int code, bool isDay) {
    if (code == 0) return isDay ? "Sunny" : "Clear";
    if (code == 1) return isDay ? "Mostly Sunny" : "Mostly Clear";
    if (code == 2) return "Partly Cloudy";
    if (code == 3) return "Cloudy";
    if (code == 45 || code == 48) return "Fog";
    if (code >= 51 && code <= 57) return "Drizzle";
    if (code >= 61 && code <= 67) return "Rain";
    if (code >= 71 && code <= 77) return "Snow";
    if (code >= 80 && code <= 82) return "Showers";
    if (code >= 95) return "Storm";
    return "Weather";
}

std::string formatIsoDateLabel(const String &isoDate, const char *format) {
    int year = 0, month = 0, day = 0;
    if (std::sscanf(isoDate.c_str(), "%d-%d-%d", &year, &month, &day) != 3) {
        return isoDate.c_str();
    }
    tm value = {};
    value.tm_year = year - 1900;
    value.tm_mon = month - 1;
    value.tm_mday = day;
    value.tm_isdst = -1;
    if (mktime(&value) == static_cast<time_t>(-1)) {
        return isoDate.c_str();
    }
    char buffer[32] = {};
    strftime(buffer, sizeof(buffer), format, &value);
    return asciiUpper(buffer);
}

std::string isoHourLabel(const String &isoDateTime) {
    const int tPos = isoDateTime.indexOf('T');
    if (tPos >= 0 && isoDateTime.length() >= static_cast<size_t>(tPos + 3)) {
        return isoDateTime.substring(tPos + 1, tPos + 3).c_str();
    }
    if (isoDateTime.length() >= 2) {
        return isoDateTime.substring(0, 2).c_str();
    }
    return isoDateTime.c_str();
}

int isoHourValue(const String &isoDateTime) {
    const std::string label = isoHourLabel(isoDateTime);
    if (label.size() < 2 || label[0] < '0' || label[0] > '9' ||
        label[1] < '0' || label[1] > '9') {
        return -1;
    }
    return (label[0] - '0') * 10 + (label[1] - '0');
}

bool isoDateMatches(const String &isoDateTime, const String &date) {
    return date.length() > 0 && isoDateTime.startsWith(date);
}

float toDisplayWindKph(float kph, const AppConfig &cfg) {
    if (cfg.unitsSpeed == "ms") return kph / 3.6f;
    if (cfg.unitsSpeed == "mph") return kph * 0.621371f;
    if (cfg.unitsSpeed == "kn") return kph * 0.539957f;
    return kph;
}

float toDisplayPressureHpa(float hpa, const AppConfig &cfg) {
    if (cfg.unitsPres == "inHg") return hpa * 0.02953f;
    if (cfg.unitsPres == "mmHg") return hpa * 0.750062f;
    return hpa;
}

float toDisplayDistanceKm(float km, const AppConfig &cfg) {
    if (cfg.unitsDist == "mi") return km * 0.621371f;
    return km;
}

WeatherPageSnapshot buildWeatherPageSnapshot(const WeatherClass &weather, const AppConfig &cfg) {
    if (!weather.weather().valid) {
        const WeatherLocationParts location = splitWeatherLocation(cfg.city);
        TimezoneResolver resolver;
        const int64_t localEpoch = resolver.fromUtc(cfg.timeZoneId.c_str(),
                                                    static_cast<int64_t>(time(nullptr)));
        return weatherFallbackPageSnapshot(
            location.city.empty() ? "WEATHER" : location.city,
            location.region,
            location.country,
            cfg.unitsTemp == "F" ? "F" : "C",
            localEpoch);
    }

    const WeatherData &data = weather.weather();
    WeatherPageSnapshot snapshot;
    const WeatherLocationParts location = splitWeatherLocation(cfg.city);
    snapshot.city = location.city.empty() ? "WEATHER" : location.city;
    snapshot.region = location.region;
    snapshot.country = location.country;
    snapshot.updated = "Updated";
    snapshot.currentCondition = weatherConditionFromCode(data.current.weather_code, data.current.is_day);
    snapshot.tempUnit = cfg.unitsTemp == "F" ? "F" : "C";
    snapshot.currentTempC = static_cast<int>(std::round(data.current.temperature));
    snapshot.feelsLikeC = static_cast<int>(std::round(data.current.apparent_temperature));
    snapshot.humidityPct = static_cast<int>(std::round(data.current.humidity));
    snapshot.windKph = static_cast<int>(std::round(toDisplayWindKph(data.current.wind_speed, cfg)));
    snapshot.rainPct = 0;
    snapshot.pressureHpa = static_cast<int>(std::round(toDisplayPressureHpa(data.current.pressure, cfg)));
    snapshot.visibilityKm = static_cast<int>(std::round(toDisplayDistanceKm(data.current.visibility / 1000.0f, cfg)));
    snapshot.indoorTempC = snapshot.currentTempC;
    snapshot.indoorHumidityPct = snapshot.humidityPct;

    const size_t dailyCount = std::min<size_t>(7, data.daily.size());
    snapshot.weekly.reserve(dailyCount);
    for (size_t i = 0; i < dailyCount; ++i) {
        const WeatherDaily &day = data.daily[i];
        snapshot.weekly.push_back(WeatherDayCell{
            asciiUpper(formatIsoDateLabel(day.date, "%a")).substr(0, 3),
            day.weather_code,
            static_cast<int>(std::round(day.temp_max)),
            static_cast<int>(std::round(day.temp_min)),
            formatIsoDateLabel(day.date, "%b %d"),
            i == 0,
        });
    }

    const String todayDate = data.daily.empty() ? String() : data.daily.front().date;
    snapshot.hourly.reserve(8);
    for (size_t i = 0; i < data.hourly.size() && snapshot.hourly.size() < 8; ++i) {
        const WeatherHourly &hour = data.hourly[i];
        const int hourValue = isoHourValue(hour.time);
        if (!isoDateMatches(hour.time, todayDate) || hourValue < 0 || hourValue % 3 != 0) {
            continue;
        }
        snapshot.hourly.push_back(WeatherHourCell{
            isoHourLabel(hour.time),
            static_cast<int>(std::round(hour.temperature)),
            hour.precipitation_probability,
        });
    }
    for (size_t i = 0; snapshot.hourly.empty() && i < data.hourly.size() && snapshot.hourly.size() < 8;
         i += 3) {
        const WeatherHourly &hour = data.hourly[i];
        snapshot.hourly.push_back(WeatherHourCell{
            isoHourLabel(hour.time),
            static_cast<int>(std::round(hour.temperature)),
            hour.precipitation_probability,
        });
    }

    return snapshot;
}
#endif

uint32_t dashboardContentHash(PageId page, const WeatherClass &weather,
                              const AppConfig &cfg, const String &localIP,
                              int64_t nowUtc, uint32_t batteryMv) {
    uint32_t hash = 2166136261UL;
    hash = fnv1aAdd(hash, static_cast<uint32_t>(page));
    hash = fnv1aAdd(hash, static_cast<uint32_t>(nowUtc / 60LL));
    hash = fnv1aAdd(hash, batteryMv);
    hash = fnv1aAddString(hash, cfg.timeZoneId);
    hash = fnv1aAddString(hash, cfg.timeFormat);
    const bool homeWeatherTheme = page == PageId::HomeRhythm ||
                                  page == PageId::HomeAtlas ||
                                  page == PageId::HomePrint;
    if (page == PageId::WeatherToday || page == PageId::WeeklyWeather ||
        page == PageId::IndoorClimate || homeWeatherTheme) {
        const WeatherData &data = weather.weather();
        const AirQualityData &aqi = weather.airQuality();
        hash = fnv1aAddString(hash, cfg.city);
        hash = fnv1aAddString(hash, cfg.unitsTemp);
        hash = fnv1aAddString(hash, cfg.unitsSpeed);
        hash = fnv1aAddString(hash, cfg.unitsPres);
        hash = fnv1aAddString(hash, cfg.unitsDist);
        hash = fnv1aAddString(hash, cfg.unitsPrecip);
        hash = fnv1aAdd(hash, data.valid ? 1 : 0);
        hash = fnv1aAdd(hash, scaledFloatHash(data.current.temperature, 10.0f));
        hash = fnv1aAdd(hash, scaledFloatHash(data.current.apparent_temperature, 10.0f));
        hash = fnv1aAdd(hash, scaledFloatHash(data.current.humidity, 1.0f));
        hash = fnv1aAdd(hash, static_cast<uint32_t>(data.current.weather_code));
        hash = fnv1aAdd(hash, static_cast<uint32_t>(data.daily.size()));
        hash = fnv1aAdd(hash, static_cast<uint32_t>(data.hourly.size()));
        hash = fnv1aAdd(hash, aqi.valid ? 1 : 0);
        hash = fnv1aAdd(hash, static_cast<uint32_t>(aqi.us_aqi));
        hash = fnv1aAddString(hash, localIP);
        if (homeWeatherTheme) {
            hash = fnv1aAddString(hash, data.current.time);
            hash = fnv1aAdd(hash, scaledFloatHash(data.current.cloud_cover, 1.0f));
            hash = fnv1aAdd(hash, scaledFloatHash(data.current.precipitation, 100.0f));
            hash = fnv1aAdd(hash, scaledFloatHash(data.current.wind_speed, 10.0f));
            hash = fnv1aAdd(hash, data.current.is_day ? 1 : 0);
            const size_t hourCount = std::min<size_t>(12, data.hourly.size());
            for (size_t index = 0; index < hourCount; ++index) {
                hash = fnv1aAddString(hash, data.hourly[index].time);
                hash = fnv1aAdd(hash, scaledFloatHash(data.hourly[index].temperature, 10.0f));
                hash = fnv1aAdd(hash, scaledFloatHash(data.hourly[index].precipitation, 100.0f));
            }
        }
    } else if (page == PageId::NoiseMonitor) {
        hash = fnv1aAdd(hash, gNoiseSnapshot.micOk ? 1 : 0);
        hash = fnv1aAdd(hash, gNoiseSnapshot.hasReading ? 1 : 0);
        hash = fnv1aAdd(hash, static_cast<uint32_t>(gNoiseSnapshot.level));
        hash = fnv1aAdd(hash, scaledFloatHash(gNoiseSnapshot.currentDb, 1.0f));
        hash = fnv1aAdd(hash, scaledFloatHash(gNoiseSnapshot.peakDb, 1.0f));
        hash = fnv1aAdd(hash, gNoiseSnapshot.alertCount);
        hash = fnv1aAdd(hash, static_cast<uint32_t>(gNoiseSnapshot.moderateDb));
        hash = fnv1aAdd(hash, static_cast<uint32_t>(gNoiseSnapshot.loudDb));
        hash = fnv1aAddString(hash, String(gNoiseSnapshot.lastAlertText.c_str()));
    } else if (page == PageId::FocusClock) {
        hash = fnv1aAddString(hash, cfg.focusLabel);
        hash = fnv1aAdd(hash, cfg.focusMinutes);
        hash = fnv1aAdd(hash, cfg.focusBreakMinutes);
        hash = fnv1aAdd(hash, cfg.focusSessionCount);
    }
    return hash == 0 ? 1 : hash;
}

PageId renderCoordinatorPageId(DisplayPageState page) {
    return page.isHomeWeather() ? static_cast<PageId>(0xFF) : page.managedPage();
}

uint32_t displayContentHash(DisplayPageState page, const WeatherClass &weather,
                            const AppConfig &cfg, const String &localIP,
                            int64_t nowUtc, uint32_t batteryMv) {
    const PageId hashPage = page.isHomeWeather() ? PageId::WeatherToday : page.managedPage();
    uint32_t hash = dashboardContentHash(hashPage, weather, cfg, localIP, nowUtc, batteryMv);
    if (page.isHomeWeather()) {
        hash = fnv1aAdd(hash, 0x484F4D45UL);
    }
    return hash == 0 ? 1 : hash;
}

bool isFocusDisplayPage(DisplayPageState page) {
    return !page.isHomeWeather() && page.managedPage() == PageId::FocusClock;
}

bool isNoiseDisplayPage(DisplayPageState page) {
    return !page.isHomeWeather() && page.managedPage() == PageId::NoiseMonitor;
}

// Noise settings can change from the web page while the device is awake, so
// mode decisions always read the stored values rather than the boot-time copy.
NoiseConfig storedNoiseConfig() {
    AppConfig fresh;
    loadAppConfig(fresh);
    return noiseConfigFromAppConfig(fresh);
}

std::string noiseAgoText(uint32_t seconds) {
    if (seconds < 60) {
        return "JUST NOW";
    }
    if (seconds < 3600) {
        return std::to_string(seconds / 60) + " MIN AGO";
    }
    if (seconds < 48UL * 3600UL) {
        return std::to_string(seconds / 3600) + " H AGO";
    }
    return std::to_string(seconds / 86400UL) + " DAYS AGO";
}

// Build the page snapshot from a live service status.
//   periodic = true: the reading is the Leq of the sample window and the level
//   is classified from it (a window that raised an alert always shows LOUD).
NoisePageSnapshot buildNoiseSnapshot(const NoiseLiveStatus &live, const NoiseConfig &noise,
                                     bool micOk, bool distinctHighlight, bool periodic,
                                     int64_t nowUtc) {
    NoisePageSnapshot snapshot;
    snapshot.micOk = micOk;
    snapshot.hasReading = micOk && live.sampleCount > 0;
    snapshot.moderateDb = noise.moderateDb;
    snapshot.loudDb = noise.loudDb;
    snapshot.loudMessage = noise.loudMessage;
    snapshot.distinctHighlight = distinctHighlight;
    snapshot.peakDb = live.peakDb;
    snapshot.averageDb = live.averageDb;
    if (periodic) {
        snapshot.currentDb = live.averageDb;
        snapshot.level = live.alertCount > 0
            ? NoiseLevel::Loud
            : classifyNoiseLevel(live.averageDb, noise, NoiseLevel::Quiet);
        snapshot.alertCount = gNoisePeriodicAlerts;
        snapshot.modeText = "SAMPLED " + std::to_string(noise.periodicSampleSec) + " S EVERY " +
                            std::to_string(noise.periodicMinutes) + " MIN";
    } else {
        // Show the ~1 s smoothed level: a single 125 ms window is too jumpy
        // for a reading that may stay on an e-paper panel for minutes.
        snapshot.currentDb = live.sampleCount > 0 ? live.smoothedDb : live.currentDb;
        snapshot.level = live.level;
        snapshot.alertCount = live.alertCount;
        snapshot.modeText = "LIVE, ALERT AFTER " + std::to_string(noise.sustainSec) + " S";
    }
    if (!periodic && live.hasAlerted) {
        snapshot.lastAlertText = "LAST ALERT " + noiseAgoText(live.secondsSinceAlert);
    } else if (gNoiseLastAlertUtc > 0 && nowUtc >= gNoiseLastAlertUtc) {
        snapshot.lastAlertText =
            "LAST ALERT " + noiseAgoText(static_cast<uint32_t>(nowUtc - gNoiseLastAlertUtc));
    } else {
        snapshot.lastAlertText = "NO ALERTS";
    }
    return snapshot;
}

bool ensureRuntimeCacheFsMounted() {
    static bool attempted = false;
    static bool mounted = false;
    if (!attempted) {
        attempted = true;
        mounted = LittleFS.begin(false, "/littlefs", 3, kWebAssetsPartitionLabel);
        if (!mounted) {
            log_w(TAG, "LittleFS cache unavailable; source stale fallback disabled");
        }
    }
    return mounted;
}

std::string chromeIpText(const String &localIP) {
    if (localIP.length() == 0 || localIP == "0.0.0.0") {
        return "IP: --";
    }
    return std::string("IP: ") + localIP.c_str();
}

bool isTwentyFourHourFormat(const String &timeFormat) {
    return timeFormat.indexOf("%I") < 0 && timeFormat.indexOf("%p") < 0;
}

FocusClockConfig focusClockConfigFromAppConfig(const AppConfig &cfg) {
    FocusClockConfig focus;
    focus.label = cfg.focusLabel.c_str();
    focus.focusMinutes = cfg.focusMinutes;
    focus.breakMinutes = cfg.focusBreakMinutes;
    focus.sessionCount = cfg.focusSessionCount;
    return normalizeFocusClockConfig(focus);
}

// Battery gauge calibration.
//
// Empty and full terminal voltages for a 1S Li-ion cell. BATT_MAX_MV is the
// charger's constant-voltage setpoint, so a fully charged pack lands on 100%.
// Do NOT widen this to 4500 mV even though the official NM-EPD-420 config.h
// uses 2500..4500 — that range assumes a wider hardware tolerance and leaves a
// healthy 4.2 V cell reading ~85%, which is what we were seeing.
static constexpr uint32_t BATT_EMPTY_MV = 3300;
static constexpr uint32_t BATT_FULL_MV  = 4200;

// A 1 mV hysteresis band under BATT_FULL_MV.
//
// The ADC path rounds twice (cell mV -> divider mV -> integer code -> mV), and
// the two roundings do not cancel: a genuine 4200 mV cell converts to a
// reported 4199 mV. Without a band that reads 99%, so a fully charged pack
// would never show 100% — exactly the bug being fixed here. Treating the top
// 1 mV as full absorbs the rounding residue without meaningfully shifting the
// gauge curve.
static constexpr uint32_t BATT_FULL_TOLERANCE_MV = 1;

int batteryPercentFromMv(uint32_t batteryMv) {
    if (batteryMv <= BATT_EMPTY_MV) {
        return 0;
    }
    if (batteryMv + BATT_FULL_TOLERANCE_MV >= BATT_FULL_MV) {
        return 100;
    }
    return static_cast<int>((batteryMv - BATT_EMPTY_MV) * 100U /
                            (BATT_FULL_MV - BATT_EMPTY_MV));
}

calm_grid::ChromeContext buildChromeContext(const AppConfig &cfg, int64_t nowUtc,
                                            const String &localIP, uint32_t batteryMv) {
    calm_grid::ChromeContext chrome;
    chrome.timeText = formatWorldClockChromeTimeLabel(nowUtc, cfg.timeZoneId.c_str(),
                                                     isTwentyFourHourFormat(cfg.timeFormat));
    chrome.ipText = chromeIpText(localIP);
    chrome.batteryText = batteryMv == 0
        ? "--"
        : std::to_string(batteryPercentFromMv(batteryMv)) + "%";
    return chrome;
}

std::string calendarSourceIdForIndex(uint8_t index) {
    char buffer[12];
    std::snprintf(buffer, sizeof(buffer), "cal%02u", static_cast<unsigned>(index));
    return std::string(buffer);
}

const char *calendarBoolText(bool value) {
    return value ? "yes" : "no";
}

class CalendarVectorSink final : public IcsEventSink {
public:
    explicit CalendarVectorSink(std::string sourceLabel) : _sourceLabel(std::move(sourceLabel)) {}

    bool onEvent(const CalendarEvent &event) override {
        CalendarEvent copy = event;
        if (!_sourceLabel.empty()) {
            copy.sourceId = _sourceLabel;
        }
        events.push_back(std::move(copy));
        return true;
    }

    std::vector<CalendarEvent> events;

private:
    std::string _sourceLabel;
};

CalendarPageSnapshot syncCalendarPageSnapshot(const AppConfig &cfg, int64_t nowUtc,
                                              const CapacityProfile &capacity) {
    NvsSecretBackend backend;
    CalendarSecretStore store(backend);
    const auto certStart = _binary_src_assets_certs_mozilla_crt_bundle_bin_start;
    const auto certEnd = _binary_src_assets_certs_mozilla_crt_bundle_bin_end;
    SecureHttpClient http(certStart, static_cast<size_t>(certEnd - certStart));
    IcsParser parser;
    IcsParserOptions parserOptions;
    parserOptions.defaultTimezoneId = cfg.timeZoneId.c_str();
    LittleFsCacheBackend cacheBackend;
    CacheStore cache(cacheBackend, "/cache");
    const bool cacheReady = ensureRuntimeCacheFsMounted();

    std::vector<CalendarEvent> rawEvents;
    uint8_t enabledSources = 0;
    bool usedStaleCalendar = false;
    log_i(TAG,
          "Calendar sync begin: nowUtc=%lld tz=%s slots=%u maxBytes=%u cacheReady=%s",
          static_cast<long long>(nowUtc), cfg.timeZoneId.c_str(),
          static_cast<unsigned>(capacity.calendarSlots),
          static_cast<unsigned>(capacity.maxSourceBytes),
          calendarBoolText(cacheReady));
    for (uint8_t i = 0; i < capacity.calendarSlots && i < CALENDAR_SOURCE_MAX_COUNT; ++i) {
        CalendarSourceSecrets source;
        if (!store.loadSourceForDownload(i, source)) {
            log_d(TAG, "Calendar source slot=%u skipped: not configured or invalid",
                  static_cast<unsigned>(i));
            continue;
        }
        if (!source.enabled) {
            log_i(TAG, "Calendar source slot=%u skipped: disabled label=%s urlHash=0x%08lx",
                  static_cast<unsigned>(i),
                  calendarSourceDiagnosticLabel(source.url).c_str(),
                  static_cast<unsigned long>(calendarSourceDiagnosticHash(source.url)));
            continue;
        }
        ++enabledSources;
        const std::string sourceId = calendarSourceIdForIndex(i);

        SecureHttpRequest request;
        request.url = source.url;
        request.maxBytes = capacity.maxSourceBytes;
        backend.getString(calendarSourceEtagKey(i), request.etag);
        backend.getString(calendarSourceLastModifiedKey(i), request.lastModified);
        log_i(TAG,
              "Calendar source %u fetch begin: id=%s label=%s urlHash=0x%08lx maxBytes=%u etag=%s lastModified=%s",
              static_cast<unsigned>(i), sourceId.c_str(),
              calendarSourceDiagnosticLabel(source.url).c_str(),
              static_cast<unsigned long>(calendarSourceDiagnosticHash(source.url)),
              static_cast<unsigned>(request.maxBytes),
              calendarBoolText(!request.etag.empty()),
              calendarBoolText(!request.lastModified.empty()));
        const SecureHttpResponse response = http.get(request);
        log_i(TAG,
              "Calendar source %u HTTP result: state=%s status=%d bytes=%u declared=%ld stream=%ld complete=%s transfer=%s encoding=%s type=%s notModified=%s etag=%s lastModified=%s",
              static_cast<unsigned>(i), sourceStateName(response.state),
              response.statusCode, static_cast<unsigned>(response.bytesRead),
              static_cast<long>(response.declaredSize),
              static_cast<long>(response.streamResult),
              calendarBoolText(response.complete),
              response.transferEncoding.empty() ? "identity" : response.transferEncoding.c_str(),
              response.contentEncoding.empty() ? "identity" : response.contentEncoding.c_str(),
              response.contentType.empty() ? "unknown" : response.contentType.c_str(),
              calendarBoolText(response.notModified),
              calendarBoolText(!response.etag.empty()),
              calendarBoolText(!response.lastModified.empty()));
        RuntimeSourcePayload runtimePayload;
        const std::string cacheCategory = std::string("calendar/") + sourceId;
        if (response.state == SourceState::Ok && !response.payload.empty()) {
            runtimePayload.status.state = SourceState::Ok;
            runtimePayload.status.sourceId = cacheCategory;
            runtimePayload.status.lastAttemptUtc = nowUtc;
            runtimePayload.status.lastSuccessUtc = nowUtc;
            runtimePayload.status.itemCount = static_cast<uint32_t>(response.payload.size());
            runtimePayload.payload = response.payload;
            runtimePayload.message = "Live data pending validation";
        } else if (response.notModified && cacheReady) {
            const CacheReadResult cached = cache.read(cacheCategory);
            if (cached.ok) {
                runtimePayload.status.state = SourceState::Ok;
                runtimePayload.status.sourceId = cacheCategory;
                runtimePayload.status.lastAttemptUtc = nowUtc;
                runtimePayload.status.lastSuccessUtc = cached.updatedUtc;
                runtimePayload.status.itemCount = static_cast<uint32_t>(cached.payload.size());
                runtimePayload.payload = cached.payload;
                runtimePayload.fromCache = true;
                runtimePayload.message = "Not modified; using validated cache";
            } else {
                runtimePayload.status.state = SourceState::Stale;
                runtimePayload.empty = true;
                runtimePayload.message = "Calendar returned not-modified but cache is unavailable";
            }
        } else if (cacheReady) {
            runtimePayload = resolveRuntimeSourcePayload(
                cache, cacheCategory, response, nowUtc,
                "Calendar source has no live data and no cache");
        } else {
            runtimePayload.status.state = response.state;
            runtimePayload.payload = response.payload;
            runtimePayload.empty = response.state != SourceState::Ok || response.payload.empty();
            runtimePayload.message = "Calendar cache unavailable";
        }
        log_i(TAG,
              "Calendar source %u payload: state=%s fromCache=%s empty=%s payload=%u message=%s",
              static_cast<unsigned>(i), sourceStateName(runtimePayload.status.state),
              calendarBoolText(runtimePayload.fromCache),
              calendarBoolText(runtimePayload.empty),
              static_cast<unsigned>(runtimePayload.payload.size()),
              runtimePayload.message.c_str());
        if (runtimePayload.empty || runtimePayload.payload.empty()) {
            backend.setString(calendarSourceErrorKey(i),
                              std::to_string(static_cast<int>(runtimePayload.status.state)));
            backend.commit();
            log_w(TAG, "Calendar source %u fetch failed: state=%s status=%d bytes=%u payload=%u",
                  static_cast<unsigned>(i), sourceStateName(runtimePayload.status.state),
                  response.statusCode, static_cast<unsigned>(response.bytesRead),
                  static_cast<unsigned>(runtimePayload.payload.size()));
            continue;
        }

        const std::string sourceLabel = source.alias.empty() ? sourceId : source.alias;
        usedStaleCalendar = usedStaleCalendar ||
                            runtimePayload.status.state == SourceState::Stale;
        StringIcsByteReader reader(std::string(runtimePayload.payload.begin(),
                                               runtimePayload.payload.end()));
        CalendarVectorSink sink(sourceLabel);
        const IcsParseResult parsed = parser.parse(sourceId, reader, sink, parserOptions);
        if (parsed.state != SourceState::Ok) {
            backend.setString(calendarSourceErrorKey(i),
                              std::to_string(static_cast<int>(SourceState::Parse)));
            backend.commit();
            log_w(TAG, "Calendar source %u parse failed: state=%s reason=%s bytes=%u lines=%u events=%u skipped=%u",
                  static_cast<unsigned>(i), sourceStateName(parsed.state),
                  icsParseErrorName(parsed.error),
                  static_cast<unsigned>(parsed.byteCount),
                  static_cast<unsigned>(parsed.lineCount),
                  static_cast<unsigned>(parsed.eventCount),
                  static_cast<unsigned>(parsed.skippedCount));
            continue;
        }

        bool cacheSaved = false;
        if (!runtimePayload.fromCache && cacheReady) {
            cacheSaved = cache.write(cacheCategory, runtimePayload.payload, nowUtc);
            log_i(TAG, "Calendar source %u validated cache write: ok=%s bytes=%u",
                  static_cast<unsigned>(i), calendarBoolText(cacheSaved),
                  static_cast<unsigned>(runtimePayload.payload.size()));
        }
        if (!runtimePayload.fromCache) {
            backend.setString(calendarSourceEtagKey(i), response.etag);
            backend.setString(calendarSourceLastModifiedKey(i), response.lastModified);
            if (cacheSaved) {
                backend.setString(calendarSourceCacheMarkerKey(i), "1");
            }
            backend.remove(calendarSourceErrorKey(i));
        } else if (response.notModified) {
            backend.remove(calendarSourceErrorKey(i));
        } else {
            backend.setString(calendarSourceErrorKey(i), "stale");
        }
        backend.commit();
        rawEvents.insert(rawEvents.end(), sink.events.begin(), sink.events.end());
        log_i(TAG, "Calendar source %u %s: bytes=%u parsed=%u accepted=%u skipped=%u totalRaw=%u",
              static_cast<unsigned>(i), runtimePayload.fromCache ? "STALE" : "OK",
              static_cast<unsigned>(runtimePayload.payload.size()),
              static_cast<unsigned>(parsed.eventCount),
              static_cast<unsigned>(sink.events.size()),
              static_cast<unsigned>(parsed.skippedCount),
              static_cast<unsigned>(rawEvents.size()));
    }

    if (enabledSources == 0) {
        log_w(TAG, "Calendar sync result: no enabled calendar sources");
        return calendarEmptyStateSnapshot(CalendarEmptyStateKind::SetupRequired, nowUtc,
                                          cfg.timeZoneId.c_str(),
                                          isTwentyFourHourFormat(cfg.timeFormat));
    }
    if (rawEvents.empty()) {
        log_w(TAG, "Calendar sync result: enabledSources=%u but no parsed events",
              static_cast<unsigned>(enabledSources));
        return calendarEmptyStateSnapshot(CalendarEmptyStateKind::NoUsableData, nowUtc,
                                          cfg.timeZoneId.c_str(),
                                          isTwentyFourHourFormat(cfg.timeFormat));
    }

    SourceState recurrenceState = SourceState::Ok;
    RecurrenceEngine recurrence;
    RecurrenceWindow window;
    window.startUtc = nowUtc - 7LL * 86400LL;
    window.endUtc = nowUtc + 35LL * 86400LL;
    window.seedUtc = nowUtc;
    window.capacity = capacity.maxExpandedEvents;
    std::vector<CalendarEvent> events = recurrence.expand(rawEvents, window,
                                                          cfg.timeZoneId.c_str(),
                                                          recurrenceState);
    log_i(TAG,
          "Calendar recurrence: raw=%u expanded=%u window=[%lld,%lld] capacity=%u state=%s",
          static_cast<unsigned>(rawEvents.size()),
          static_cast<unsigned>(events.size()),
          static_cast<long long>(window.startUtc),
          static_cast<long long>(window.endUtc),
          static_cast<unsigned>(window.capacity),
          sourceStateName(recurrenceState));
    if (recurrenceState != SourceState::Ok) {
        log_w(TAG, "Calendar recurrence expansion state=%u, using parsed events",
              static_cast<unsigned>(recurrenceState));
        events = rawEvents;
    }

    CalendarPageSnapshot snapshot =
        calendarPageSnapshotFromEvents(events, nowUtc, cfg.timeZoneId.c_str(),
                                       isTwentyFourHourFormat(cfg.timeFormat));
    log_i(TAG,
          "Calendar snapshot: overview=%u timeline=%u agenda=%u weekCells=%u stale=%s subtitle=%s",
          static_cast<unsigned>(snapshot.overviewItems.size()),
          static_cast<unsigned>(snapshot.timelineItems.size()),
          static_cast<unsigned>(snapshot.agendaItems.size()),
          static_cast<unsigned>(snapshot.weekCells.size()),
          calendarBoolText(usedStaleCalendar),
          snapshot.subtitle.c_str());
    if (usedStaleCalendar) {
        snapshot.subtitle = "Calendar stale";
        if (!snapshot.notes.empty()) {
            snapshot.notes[0] = "Showing cached calendar";
        }
        if (!snapshot.milestones.empty()) {
            snapshot.milestones[0] = "Latest sync failed";
        }
    }
    return snapshot;
}

#if defined(UI_LAYOUT_EPD_400x300)
std::vector<std::string> splitDashboardSourceList(const String &text) {
    std::vector<std::string> items;
    std::string token;
    auto flush = [&]() {
        token = trimAsciiCopy(token);
        if (!token.empty()) {
            items.push_back(token);
        }
        token.clear();
    };
    for (int i = 0; i < text.length(); ++i) {
        const char c = text.charAt(i);
        if (c == ',' || c == '\n' || c == '\r' || c == ';') {
            flush();
        } else {
            token.push_back(c);
        }
    }
    flush();
    return items;
}

bool isHttpsOrWebcalUrl(const std::string &value) {
    const std::string lower = asciiUpper(value);
    return lower.rfind("HTTPS://", 0) == 0 || lower.rfind("WEBCAL://", 0) == 0;
}

std::string hostLabelForUrl(const std::string &url, const char *fallback) {
    const auto normalized = normalizeCalendarSourceUrl(url);
    if (!normalized.ok || normalized.host.empty()) {
        return fallback;
    }
    std::string host = normalized.host;
    if (host.rfind("www.", 0) == 0) {
        host = host.substr(4);
    }
    const size_t dot = host.find('.');
    if (dot != std::string::npos && dot > 0) {
        host = host.substr(0, dot);
    }
    return asciiUpper(host);
}

std::string formatSyncTimeText(int64_t nowUtc) {
    time_t value = static_cast<time_t>(nowUtc);
    tm local = {};
#if defined(ESP_PLATFORM)
    localtime_r(&value, &local);
#else
    local = *std::localtime(&value);
#endif
    char buffer[12] = {};
    strftime(buffer, sizeof(buffer), "%H:%M", &local);
    return buffer;
}

SecureHttpResponse fetchDashboardText(SecureHttpClient &http, const std::string &url,
                                      uint32_t maxBytes) {
    SecureHttpRequest request;
    request.url = url;
    request.maxBytes = maxBytes;
    request.redirectLimit = CALENDAR_REDIRECT_MAX_HOPS;
    return http.get(request);
}

RuntimeSourcePayload fetchDashboardTextCached(SecureHttpClient &http, CacheStore &cache,
                                              const std::string &category,
                                              const std::string &url, uint32_t maxBytes,
                                              int64_t nowUtc,
                                              const std::string &emptyMessage) {
    const SecureHttpResponse response = fetchDashboardText(http, url, maxBytes);
    return resolveRuntimeSourcePayload(cache, category, response, nowUtc, emptyMessage);
}

RuntimeSourcePayload fetchDashboardTextRuntime(SecureHttpClient &http, CacheStore &cache,
                                               bool cacheReady, const std::string &category,
                                               const std::string &url, uint32_t maxBytes,
                                               int64_t nowUtc,
                                               const std::string &emptyMessage) {
    if (cacheReady) {
        return fetchDashboardTextCached(http, cache, category, url, maxBytes, nowUtc,
                                        emptyMessage);
    }
    const SecureHttpResponse response = fetchDashboardText(http, url, maxBytes);
    RuntimeSourcePayload result;
    result.status.sourceId = category;
    result.status.state = response.state;
    result.status.lastAttemptUtc = nowUtc;
    result.payload = response.payload;
    result.empty = response.state != SourceState::Ok || response.payload.empty();
    result.message = result.empty ? emptyMessage : "Live data";
    return result;
}

FinancePageSnapshot syncFinancePageSnapshot(const AppConfig &cfg, int64_t nowUtc,
                                            const CapacityProfile &capacity) {
    FinancePageSnapshot snapshot;
    snapshot.updatedText = formatSyncTimeText(nowUtc);

    const auto certStart = _binary_src_assets_certs_mozilla_crt_bundle_bin_start;
    const auto certEnd = _binary_src_assets_certs_mozilla_crt_bundle_bin_end;
    SecureHttpClient http(certStart, static_cast<size_t>(certEnd - certStart));
    LittleFsCacheBackend cacheBackend;
    CacheStore cache(cacheBackend, "/cache");
    const bool cacheReady = ensureRuntimeCacheFsMounted();
    bool usedStaleEconomic = false;

    const std::array<std::string, 2> stockUrls = {
        buildStooqCsvUrl(cfg.stockSymbols.c_str()),
        buildStooqCsvUrlForHost("stooq.pl", cfg.stockSymbols.c_str()),
    };
    for (const std::string &stockUrl : stockUrls) {
        if (stockUrl.empty() || !snapshot.quotes.empty()) {
            continue;
        }
        const RuntimeSourcePayload payload = fetchDashboardTextRuntime(
            http, cache, cacheReady, "finance/stooq", stockUrl, 64U * 1024U, nowUtc,
            "Add Stooq symbols such as AAPL.US");
        if (!payload.empty && !payload.payload.empty()) {
            const FinanceQuoteSet parsed = parseStooqCsvQuotes(
                std::string(payload.payload.begin(), payload.payload.end()), "Stooq", nowUtc);
            snapshot.quotes = parsed.quotes;
            if (payload.fromCache) {
                snapshot.updatedText = "STALE " + snapshot.updatedText;
            }
            log_i(TAG, "Stooq quotes %s: items=%u rejected=%u partial=%d",
                  payload.fromCache ? "STALE" : "OK",
                  static_cast<unsigned>(snapshot.quotes.size()),
                  static_cast<unsigned>(parsed.rejectedRows), parsed.partialFailure ? 1 : 0);
        } else {
            log_w(TAG, "Stooq unavailable: %s", payload.message.c_str());
        }
    }

    PortfolioSnapshot portfolioInput;
    portfolioInput.positions = parsePortfolioPositionsText(cfg.portfolioPositions.c_str());
    portfolioInput.quotes = snapshot.quotes;
    snapshot.portfolio = calculatePortfolioSummary(portfolioInput);

    for (const std::string &feed : splitDashboardSourceList(cfg.economicFeeds)) {
        if (!isHttpsOrWebcalUrl(feed)) {
            log_w(TAG, "Economic feed skipped because it is not a URL: %s", feed.c_str());
            continue;
        }
        const std::string source = hostLabelForUrl(feed, "ECON");
        const RuntimeSourcePayload payload = fetchDashboardTextRuntime(
            http, cache, cacheReady, std::string("economic/") + source, feed,
            std::min<uint32_t>(capacity.maxSourceBytes, 96U * 1024U),
            nowUtc, "Add a real economic RSS or ICS feed");
        if (payload.empty || payload.payload.empty()) {
            log_w(TAG, "Economic feed unavailable: source=%s message=%s",
                  source.c_str(), payload.message.c_str());
            continue;
        }
        const std::string body(payload.payload.begin(), payload.payload.end());
        usedStaleEconomic = usedStaleEconomic || payload.fromCache;
        EconomicEventSet parsed = body.find("BEGIN:VCALENDAR") != std::string::npos
            ? parseEconomicIcsFeed(body, source, 8)
            : parseEconomicRssFeed(body, source, 8);
        snapshot.events.insert(snapshot.events.end(), parsed.events.begin(), parsed.events.end());
        log_i(TAG, "Economic feed %s: source=%s events=%u rejected=%u",
              payload.fromCache ? "STALE" : "OK", source.c_str(),
              static_cast<unsigned>(parsed.events.size()),
              static_cast<unsigned>(parsed.rejectedItems));
        if (snapshot.events.size() >= 8) {
            break;
        }
    }
    std::sort(snapshot.events.begin(), snapshot.events.end(),
              [](const EconomicEvent &lhs, const EconomicEvent &rhs) {
                  return lhs.startsAtUtc < rhs.startsAtUtc;
              });
    if (snapshot.events.size() > 8) {
        snapshot.events.resize(8);
    }
    if (usedStaleEconomic && snapshot.updatedText.rfind("STALE ", 0) != 0) {
        snapshot.updatedText = "STALE " + snapshot.updatedText;
    }
    return snapshot;
}

NewsPageSnapshot syncNewsPageSnapshot(const AppConfig &cfg, const CapacityProfile &capacity) {
    NewsPageSnapshot snapshot;
    snapshot.title = "HEADLINES";
    snapshot.subtitle = "RSS";
    snapshot.history = {
        {"--", "Today in History", "Configure a history RSS source to replace this empty state.", true},
    };

    const auto certStart = _binary_src_assets_certs_mozilla_crt_bundle_bin_start;
    const auto certEnd = _binary_src_assets_certs_mozilla_crt_bundle_bin_end;
    SecureHttpClient http(certStart, static_cast<size_t>(certEnd - certStart));
    LittleFsCacheBackend cacheBackend;
    CacheStore cache(cacheBackend, "/cache");
    const bool cacheReady = ensureRuntimeCacheFsMounted();
    bool usedStaleNews = false;

    for (const std::string &feed : splitDashboardSourceList(cfg.newsFeeds)) {
        if (!isHttpsOrWebcalUrl(feed)) {
            continue;
        }
        const std::string fallbackSource = hostLabelForUrl(feed, "RSS");
        const RuntimeSourcePayload payload = fetchDashboardTextRuntime(
            http, cache, cacheReady, std::string("news/") + fallbackSource, feed,
            std::min<uint32_t>(capacity.maxSourceBytes, 96U * 1024U),
            static_cast<int64_t>(time(nullptr)), "Add at least one RSS or Atom feed");
        if (payload.empty || payload.payload.empty()) {
            log_w(TAG, "News feed unavailable: source=%s message=%s",
                  fallbackSource.c_str(), payload.message.c_str());
            continue;
        }
        usedStaleNews = usedStaleNews || payload.fromCache;
        const RssAtomFeed parsed = parseRssAtomTitles(
            std::string(payload.payload.begin(), payload.payload.end()), 8, 150);
        for (const RssAtomItem &item : parsed.items) {
            NewsItemCell cell;
            cell.title = item.title;
            cell.source = item.source.empty() ? fallbackSource : item.source;
            cell.detail = item.link;
            cell.accent = snapshot.headlines.empty();
            snapshot.headlines.push_back(cell);
            if (snapshot.headlines.size() >= 6) {
                break;
            }
        }
        log_i(TAG, "News feed %s: source=%s items=%u total=%u",
              payload.fromCache ? "STALE" : "OK", fallbackSource.c_str(),
              static_cast<unsigned>(parsed.items.size()),
              static_cast<unsigned>(snapshot.headlines.size()));
        if (snapshot.headlines.size() >= 6) {
            break;
        }
    }
    if (snapshot.headlines.empty()) {
        snapshot.headlines.push_back({"No headlines available", "RSS",
                                      "Check Data Sources > News or cached feed state.", true});
    }
    if (usedStaleNews) {
        snapshot.subtitle = "STALE RSS";
        snapshot.history = {
            {"STALE", "Cached feed", "Latest RSS fetch failed; showing cached headlines.", true},
        };
    } else if (snapshot.headlines.size() == 1 &&
               snapshot.headlines.front().title == "No headlines available") {
        snapshot.subtitle = "RSS SETUP";
    }

    return snapshot;
}
#endif

RtcPageState snapshotDisplayRtcState(PageManager &pageManager, DisplayPageState page,
                                     int64_t lastFullRefreshUtc, uint32_t lastContentHash) {
    RtcPageState state = pageManager.snapshotRtcState(lastFullRefreshUtc, lastContentHash);
    state.currentPage = renderCoordinatorPageId(page);
    return state;
}

PageSettings pageSettingsFromConfig(const AppConfig &cfg) {
    PageSettings settings = defaultPageSettings();
    settings.configVersion = cfg.configVersion;
    settings.enabledMask = cfg.pageEnabledMask;
    settings.autoRotateMask = cfg.pageAutoRotateMask;
    settings.orderCount = cfg.pageOrderCount;
    for (size_t i = 0; i < settings.orderCount && i < settings.order.size(); ++i) {
        settings.order[i] = static_cast<PageId>(cfg.pageOrder[i]);
    }
    settings.templateId = static_cast<PageTemplateId>(cfg.pageTemplateId);
    settings.rotationIntervalMinutes = cfg.rotationIntervalMinutes;
    settings.timeZoneId = cfg.timeZoneId.c_str();
    return sanitizePageSettings(settings);
}

bool isPressedPin(uint8_t pin) {
    return pin != 0xFF && digitalRead(pin) == LOW;
}

void configureButtonInput(uint8_t pin) {
    if (pin != 0xFF) {
        pinMode(pin, INPUT_PULLUP);
    }
}

struct FocusHoldState {
    uint32_t pressedSinceMs = 0;
    bool handled = false;
};

ButtonAction pollFocusUserHold(DisplayPageState page, bool userPressed,
                               uint32_t nowMs, FocusHoldState &state) {
    if (!isFocusDisplayPage(page)) {
        state = FocusHoldState();
        return ButtonAction::None;
    }
    if (!userPressed) {
        state = FocusHoldState();
        return ButtonAction::None;
    }
    if (state.pressedSinceMs == 0) {
        state.pressedSinceMs = nowMs == 0 ? 1 : nowMs;
    }
    const uint32_t heldMs = nowMs - state.pressedSinceMs;
    const ButtonAction action = focusClockActionFromAwakeHold(page.managedPage(), true,
                                                              heldMs, state.handled);
    if (action != ButtonAction::None) {
        state.handled = true;
    }
    return action;
}

void waitForButtonRelease(uint8_t pin, uint32_t maxMs) {
    if (pin == 0xFF) {
        return;
    }
    const uint32_t startMs = millis();
    while (isPressedPin(pin) && millis() - startMs < maxMs) {
        delay(20);
    }
}

}  // namespace

// ═════════════════════════════════════════════════════════════════════════════
// Phase 0 — Wakeup detection
// ═════════════════════════════════════════════════════════════════════════════
// Called before board.init() on EXT0 wakeup for accurate button timing.
// External pull-up: normal = HIGH, pressed = LOW.
// Held < 2 s → SHORT_PRESS (stay-awake); held ≥ 2 s → LONG_PRESS (AP mode).
void DashboardApp::_detectWakeup() {
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (_awakeWake != AwakeWake::None) {
        // The previous cycle stayed awake (power mode): behave exactly like
        // the deep-sleep wake it replaced.
        cause = _awakeWake == AwakeWake::Boot ? ESP_SLEEP_WAKEUP_EXT0 : ESP_SLEEP_WAKEUP_TIMER;
        _awakeWake = AwakeWake::None;
    }
    gCycleWakeCause = cause;
    bool isBootWake = (cause == ESP_SLEEP_WAKEUP_EXT0);

    _lastButtonAction = ButtonAction::None;
    _restorePersistedPage = (cause != ESP_SLEEP_WAKEUP_UNDEFINED);
    if (isBootWake) {
        uint8_t pin = getBoard().bootButtonPin();
        configureButtonInput(pin);
        unsigned long start = millis();
        while (digitalRead(pin) == LOW && millis() - start < 6500UL) {
            delay(10);
        }
        const uint32_t heldMs = static_cast<uint32_t>(millis() - start);
        if (digitalRead(pin) == LOW || heldMs >= 6000UL) {
            _lastButtonAction = ButtonAction::RecoveryAp;
        } else if (heldMs >= kLongPressMs) {
            _lastButtonAction = ButtonAction::OpenConfig;
        } else {
            _lastButtonAction = ButtonAction::None;
        }

        if (_lastButtonAction == ButtonAction::OpenConfig ||
            _lastButtonAction == ButtonAction::RecoveryAp) {
            _apMode = true;
        }
    }

    if (cause == ESP_SLEEP_WAKEUP_UNDEFINED) {
        _coldBoot  = true;
        _failCount = 0;
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// Phase 1 — Hardware init
// ═════════════════════════════════════════════════════════════════════════════
void DashboardApp::_initHardware(IBoard &board, bool coldBoot) {
    log_i(TAG, "Initializing board hardware");
    // Pass initialPowerOn=true only on cold boot; timer wake skips the EPD
    // power-on sequence to avoid a blank flash and speed up the refresh.
    board.epd().init(/*initialPowerOn=*/coldBoot);
    log_i(TAG, "EPD init done (%dx%d)", board.dispWidth(), board.dispHeight());

    // NOTE: on-board sensors are deliberately NOT initialized here. An AHT20/BME280
    // draws hundreds of microamps while powered, which is a large fraction of the
    // sub-milliamp deep-sleep budget, and most pages never consume indoor data.
    // Sensors are opened on demand by _readIndoorSensor() and closed immediately
    // after the reading is taken. The sensor must also be already off when this
    // function returns false or the wake cycle aborts into AP mode.
    board.shutdownSensors();
}

// ═════════════════════════════════════════════════════════════════════════════
// Phase 2a — AP config mode (long press)
// ═════════════════════════════════════════════════════════════════════════════
// Starts a SoftAP + web portal, blocks for kApTimeoutMs, then restarts.
void DashboardApp::_enterApMode(IBoard &board) {
    char apSsid[32];
    apSsidForThisDevice(apSsid, sizeof(apSsid));
    const char *apPassword = kApPassword;

    log_i(TAG, "Entering AP config mode: SSID=%s", apSsid);
    WifiManager apWifi;
    apWifi.startAP(apSsid, apPassword);

    // Draw AP info after softAP starts so we can show the real IP.
    char apStatus[112];
    snprintf(apStatus, sizeof(apStatus), "AP: %s\nKey: %s\nOpen 192.168.4.1",
             apSsid, apPassword);
    (void)WiFi.softAPIP(); // IP is always 192.168.4.1 by default
    PageLoading apPage;
    apPage.create(board.gfx(), board.dispWidth(), board.dispHeight(),
                  board.colorAccent(), board.hasAccentColor());
    apPage.setStatus(apStatus);
    // Model line: yellow on the 4C panel (highlight pigment), red otherwise.
    apPage.setModel(board.boardName(),
                    board.hasHighlightColor() ? board.colorHighlight()
                                              : board.colorAccent());
    board.epd().firstPage();
    do { apPage.draw(); } while (board.epd().nextPage());

    WebServer apWebServer;
    apWebServer.start();
    DNSServer dnsServer;
    const bool dnsStarted = dnsServer.start(53, "*", WiFi.softAPIP());
    log_i(TAG, "AP captive DNS: started=%d ip=%s",
          dnsStarted ? 1 : 0, WiFi.softAPIP().toString().c_str());

    unsigned long start = millis();
    while (millis() - start < kApTimeoutMs) {
        dnsServer.processNextRequest();
        delay(20);
    }

    log_i(TAG, "AP mode timeout — restarting");
    _apMode = false;
    ESP.restart();
}

// ═════════════════════════════════════════════════════════════════════════════
// Phase 2b-i — Loading splash
// ═════════════════════════════════════════════════════════════════════════════
void DashboardApp::_showLoadingPage(IBoard &board, const char *status) {
    log_i(TAG, "Drawing loading page: %s", status);
    PageLoading loading;
    loading.create(board.gfx(), board.dispWidth(), board.dispHeight(),
                   board.colorAccent(), board.hasAccentColor());
    loading.setStatus(status);
    board.epd().firstPage();
    do { loading.draw(); } while (board.epd().nextPage());
}

// ═════════════════════════════════════════════════════════════════════════════
// Phase 2b-ii — WiFi connect + SNTP sync
// ═════════════════════════════════════════════════════════════════════════════
bool DashboardApp::_connectAndSync(IBoard &board, WifiManager &wifi, const AppConfig &cfg) {
    if (cfg.wifiSsid.length() == 0) {
        log_w(TAG, "WiFi SSID is not configured");
        _showErrorPage(board, "Setup Required", "Open AP setup and add WiFi.");
        return false;
    }
    log_i(TAG, "Connecting WiFi: %s", cfg.wifiSsid.c_str());
    if (!wifi.connect(cfg.wifiSsid, cfg.wifiPassword)) {
        // No error page: the caller brings up the fallback AP and keeps the
        // current page on screen.
        log_e(TAG, "WiFi connection failed — will retry on next wake");
        return false;
    }
    log_i(TAG, "WiFi connected, syncing time (UTC%+d)", cfg.utcOffset);
    wifi.syncTime(cfg.utcOffset);
    return true;
}

// ═════════════════════════════════════════════════════════════════════════════
// Phase 2b-iii — Weather + AQI fetch
// ═════════════════════════════════════════════════════════════════════════════
bool DashboardApp::_fetchData(IBoard &board, WeatherClass &weather,
                              const AppConfig &cfg, String &outLocalIP,
                              bool fetchWeather) {
    outLocalIP = WiFi.localIP().toString();
    log_i(TAG, "Local IP: %s", outLocalIP.c_str());
    if (!fetchWeather) {
        log_i(TAG, "Weather fetch skipped for current page");
        _failCount = 0;
        return true;
    }

    double lat = cfg.lat.toDouble();
    double lon = cfg.lon.toDouble();
    log_i(TAG, "Fetching weather: lat=%.4f lon=%.4f", lat, lon);

    bool weatherOk = weather.fetchWeather(lat, lon);
    log_i(TAG, "Weather fetch: %s", weatherOk ? "OK" : "FAILED");

    if (weatherOk) {
        log_i(TAG, "Fetching AQI");
        bool aqiOk = weather.fetchAirQuality(lat, lon);
        log_i(TAG, "AQI fetch: %s", aqiOk ? "OK" : "FAILED");
    }

    if (!weatherOk) {
        if (++_failCount >= kMaxFetchRetries) {
            _failCount = 0;
            _showErrorPage(board, "Weather Error", "Failed to fetch weather data.");
        }
        log_w(TAG, "Fail %d/%d — will retry on next wake", _failCount, kMaxFetchRetries);
        return false;
    }

    _failCount = 0;
    return true;
}

// ═════════════════════════════════════════════════════════════════════════════
// Phase 2b-iv — Weather page render
// ═════════════════════════════════════════════════════════════════════════════
void DashboardApp::_renderWeather(IBoard &board, WeatherClass &weather,
                                  const AppConfig &cfg, const String &localIP) {
    log_i(TAG, "Rendering weather page (locale=%s)", cfg.language.c_str());
    const LocaleData &loc = getLocale(cfg.language.c_str());
    PageWeather page;
    page.create(board.gfx(), board.dispWidth(), board.dispHeight(),
                board.colorAccent(), board.hasAccentColor());
    page.setHighlightColor(board.colorHighlight(), board.hasHighlightColor());
    page.setWeatherData(weather.weather(), weather.airQuality(), loc, cfg);
    page.setLocalIP(localIP);

    // The weather page is the only consumer of indoor temperature/humidity.
    // When disabled, do not power or probe the sensor. When enabled, open it
    // just for this reading and close it again immediately.
    //
    // The three outcomes are logged distinctly on purpose: "disabled" means the
    // user turned Indoor Climate off in the web config, while "read failed"
    // means the sensor was probed and did not answer. Both render as "--", so
    // without these lines the two are indistinguishable from the panel alone.
    float indoorTemp = NAN, indoorHumi = NAN;
    if (!cfg.indoorSensorEnabled) {
        log_i(TAG, "Indoor: skipped (Indoor Climate disabled in config)");
    } else if (_readIndoorSensor(board, indoorTemp, indoorHumi)) {
        log_i(TAG, "Indoor: %.1fdegC  %.0f%%", indoorTemp, indoorHumi);
        page.setIndoorData(indoorTemp, indoorHumi);
    } else {
        log_e(TAG, "Indoor: unavailable (sensor absent or read failed)");
    }

    board.epd().firstPage();
    do { page.draw(); } while (board.epd().nextPage());
    log_i(TAG, "Render complete");
}

// ═════════════════════════════════════════════════════════════════════════════
// On-demand indoor sensor access (AHT20 / BME280)
// ═════════════════════════════════════════════════════════════════════════════
// Powers the sensor on, takes a single reading, and powers it straight back
// down — the sensor is never left energised across the wake cycle. Returns
// false (leaving the outputs NAN) when there is no sensor, it fails to come up,
// or the read fails. The sensor is guaranteed to be off on every exit path.
bool DashboardApp::_readIndoorSensor(IBoard &board, float &temp, float &humidity) {
    temp     = NAN;
    humidity = NAN;

    ISensor *sensor = board.getTempSensor();
    if (!sensor) {
        return false;
    }

    if (!sensor->begin()) {
        log_e(TAG, "Sensor %s power-up failed", sensor->typeName());
        return false; // begin() already powered the sensor back down
    }

    float pressure = NAN;
    const bool ok = sensor->read(temp, humidity, pressure);
    sensor->end(); // always power down, even if the read failed
    if (!ok) {
        log_e(TAG, "Indoor sensor read failed");
        return false;
    }
    return true;
}

void DashboardApp::_renderDashboardPage(IBoard &board, PageManager &pageManager, PageId page,
                                        int64_t nowUtc, WeatherClass &weather,
                                        const CalendarPageSnapshot &calendarSnapshot,
                                        const AppConfig &cfg, const String &localIP,
                                        const calm_grid::ChromeContext &chrome,
                                        bool preferPartial) {
    const PageDescriptor *descriptor = findPage(page);
    log_i(TAG, "Rendering dashboard page: %s (%u)",
          descriptor ? descriptor->name : "Unknown", static_cast<unsigned>(page));
#if defined(UI_LAYOUT_EPD_400x300)
    GfxSurface surface(board.gfx());
    // Map logical accent/highlight onto pigments this panel actually has.
    // BW panels get black for both, so accent content stays visible.
    const uint16_t surfaceAccent =
        board.hasAccentColor() ? board.colorAccent() : board.colorBlack();
    const uint16_t surfaceHighlight =
        board.hasHighlightColor() ? board.colorHighlight() : surfaceAccent;
    surface.setPaletteColors(surfaceAccent, surfaceHighlight);
    const size_t pageNumber = pageManager.pageNumber(page);
    const size_t pageCount = pageManager.pageCount();
    const HomeWeatherSnapshot homeWeatherSnapshot =
        buildHomeWeatherSnapshot(weather.weather(), cfg);
    const HomeWeatherPalette homeWeatherPalette{
        board.colorWhite(), board.colorBlack(), board.colorAccent(),
        board.colorHighlight(), board.hasHighlightColor()};

    // Partial (fast-waveform) refresh path: BW panels draw the whole page into
    // the full framebuffer once, then push it with the partial waveform — no
    // full-screen flash. Only valid outside the paged drawing loop.
    const bool usePartial = preferPartial && board.epd().supportsPartialRefresh();

    auto drawPageContent = [&]() {
        switch (page) {
            case PageId::WeatherToday:
                renderWeatherTodayPage(surface, buildWeatherPageSnapshot(weather, cfg),
                                       pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::Overview:
                renderOverviewPage(surface, calendarSnapshot, pageNumber, pageCount,
                                   chrome.ipText, chrome);
                break;
            case PageId::TodayAgenda:
                renderTodayAgendaPage(surface, calendarSnapshot, pageNumber, pageCount,
                                      chrome.ipText, chrome);
                break;
            case PageId::WeeklyTimeline:
                renderWeeklyTimelinePage(surface, calendarSnapshot, pageNumber,
                                         pageCount, chrome.ipText, chrome);
                break;
            case PageId::MonthlyOverview:
                renderMonthlyOverviewPage(surface, calendarSnapshot, pageNumber,
                                          pageCount, chrome.ipText, chrome);
                break;
            case PageId::LocalNotes:
                renderLocalNotesPage(surface, calendarSnapshot, pageNumber, pageCount,
                                     chrome.ipText, chrome);
                break;
            case PageId::WeeklyWeather:
                renderWeeklyWeatherPage(surface, buildWeatherPageSnapshot(weather, cfg),
                                        pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::IndoorClimate:
                renderIndoorClimatePage(surface, buildWeatherPageSnapshot(weather, cfg),
                                        pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::WorldClock:
                renderWorldClockPage(surface,
                                      worldClockPageSnapshotAt(nowUtc, cfg.timeZoneId.c_str(),
                                                               pageNumber, pageCount,
                                                               worldClockConfigFromZonesText(
                                                                   cfg.worldClockZones.c_str(),
                                                                   cfg.focusLabel.c_str(),
                                                                   isTwentyFourHourFormat(cfg.timeFormat))),
                                      pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::FocusClock:
                renderFocusClockPage(surface,
                                     focusClockPageSnapshotAt(nowUtc, cfg.timeZoneId.c_str(),
                                                              pageNumber, pageCount,
                                                              focusClockConfigFromAppConfig(cfg),
                                                              _focusClockState,
                                                              isTwentyFourHourFormat(cfg.timeFormat)),
                                     pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::StockInfo:
                renderStockInfoPage(surface, gFinanceSnapshot, pageNumber, pageCount,
                                    chrome.ipText, chrome);
                break;
            case PageId::PortfolioSummary:
                renderPortfolioSummaryPage(surface, gFinanceSnapshot,
                                           pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::EconomicCalendar:
                renderEconomicCalendarPage(surface, gFinanceSnapshot,
                                           pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::Headlines:
                renderHeadlinesPage(surface, gNewsSnapshot, pageNumber, pageCount,
                                    chrome.ipText, chrome);
                break;
            case PageId::TodayInHistory:
                renderTodayInHistoryPage(surface, gNewsSnapshot,
                                         pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::ImportantMilestones:
                renderImportantMilestonesPage(surface, calendarSnapshot,
                                              pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::HomeRhythm:
                renderHomeRhythmPage(surface, homeWeatherSnapshot, homeWeatherPalette,
                                     pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::HomeAtlas:
                renderHomeAtlasPage(surface, homeWeatherSnapshot, homeWeatherPalette,
                                    pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::HomePrint:
                renderHomePrintPage(surface, homeWeatherSnapshot, homeWeatherPalette,
                                    pageNumber, pageCount, chrome.ipText, chrome);
                break;
            case PageId::NoiseMonitor:
                renderNoiseMonitorPage(surface, gNoiseSnapshot, pageNumber, pageCount,
                                       chrome.ipText, chrome);
                break;
            default:
                break;
        }
    };

    if (usePartial) {
        drawPageContent();
        board.epd().refreshWindowPartial(0, 0, board.dispWidth(), board.dispHeight());
        log_i(TAG, "Render complete (partial refresh)");
    } else {
        board.epd().firstPage();
        do { drawPageContent(); } while (board.epd().nextPage());
        log_i(TAG, "Render complete");
    }
#else
    _renderWeather(board, weather, cfg, localIP);
#endif
}

void DashboardApp::_renderDisplayPage(IBoard &board, PageManager &pageManager,
                                      DisplayPageState page, int64_t nowUtc,
                                      WeatherClass &weather,
                                      const CalendarPageSnapshot &calendarSnapshot,
                                      const AppConfig &cfg, const String &localIP,
                                      const calm_grid::ChromeContext &chrome,
                                      bool preferPartial) {
    if (page.isHomeWeather()) {
        _renderWeather(board, weather, cfg, localIP);
        return;
    }
    _renderDashboardPage(board, pageManager, page.managedPage(),
                         nowUtc, weather, calendarSnapshot, cfg, localIP, chrome,
                         preferPartial);
}

// ═════════════════════════════════════════════════════════════════════════════
// Utility — error page
// ═════════════════════════════════════════════════════════════════════════════
void DashboardApp::_ensurePageData(IBoard &board, DisplayPageState page,
                                   WeatherClass &weather,
                                   CalendarPageSnapshot &calendarSnapshot,
                                   PageSyncRequirements &completedRequirements,
                                   const AppConfig &cfg,
                                   String &localIP,
                                   const CapacityProfile &capacity,
                                   bool networkAvailable) {
    const PageSyncRequirements required =
        syncRequirementsForDisplayPage(page.isHomeWeather(), page.managedPage());
    const PageSyncRequirements missing =
        missingSyncRequirements(required, completedRequirements);
    const PageDescriptor *descriptor = page.isHomeWeather() ? nullptr : findPage(page.managedPage());
    log_i(TAG,
          "Page data check: page=%ld name=%s required[w=%d c=%d f=%d n=%d] completed[w=%d c=%d f=%d n=%d] missing[w=%d c=%d f=%d n=%d]",
          static_cast<long>(storedValueForDisplayPage(page)),
          page.isHomeWeather() ? "PageWeather400x300" : (descriptor ? descriptor->name : "Unknown"),
          required.weather ? 1 : 0, required.calendar ? 1 : 0,
          required.finance ? 1 : 0, required.news ? 1 : 0,
          completedRequirements.weather ? 1 : 0,
          completedRequirements.calendar ? 1 : 0,
          completedRequirements.finance ? 1 : 0,
          completedRequirements.news ? 1 : 0,
          missing.weather ? 1 : 0, missing.calendar ? 1 : 0,
          missing.finance ? 1 : 0, missing.news ? 1 : 0);
    if (!hasSyncRequirements(missing)) {
        return;
    }

    log_i(TAG,
          "On-demand sync before render: page=%ld network=%d missing weather=%d calendar=%d finance=%d news=%d",
          static_cast<long>(storedValueForDisplayPage(page)),
          networkAvailable ? 1 : 0,
          missing.weather ? 1 : 0, missing.calendar ? 1 : 0,
          missing.finance ? 1 : 0, missing.news ? 1 : 0);
    if (!networkAvailable) {
        log_w(TAG, "On-demand sync skipped because network is unavailable");
        return;
    }

    PageSyncRequirements finished;
    const int64_t nowUtc = static_cast<int64_t>(time(nullptr));
    if (missing.weather && _fetchData(board, weather, cfg, localIP, true)) {
        finished.weather = true;
    }
    if (missing.calendar) {
        calendarSnapshot = syncCalendarPageSnapshot(cfg, nowUtc, capacity);
        finished.calendar = true;
    }
#if defined(UI_LAYOUT_EPD_400x300)
    if (missing.finance) {
        gFinanceSnapshot = syncFinancePageSnapshot(cfg, nowUtc, capacity);
        finished.finance = true;
    }
    if (missing.news) {
        gNewsSnapshot = syncNewsPageSnapshot(cfg, capacity);
        finished.news = true;
    }
#endif
    markSyncRequirementsCompleted(completedRequirements, finished);
}

DisplayPageState DashboardApp::_runFocusClockSession(IBoard &board, PageManager &pageManager,
                                                     DisplayPageState currentPage,
                                                     WeatherClass &weather,
                                                     const CalendarPageSnapshot &calendarSnapshot,
                                                     const AppConfig &cfg,
                                                     const String &localIP) {
    if (!isFocusDisplayPage(currentPage)) {
        return currentPage;
    }

    const FocusClockConfig focusConfig = focusClockConfigFromAppConfig(cfg);
    if (!focusClockSessionIsActive(focusConfig, _focusClockState,
                                   static_cast<int64_t>(time(nullptr)))) {
        return currentPage;
    }

    const bool storedFocusPage = savePersistedDisplayPage(currentPage);
    log_i(TAG, "Focus Clock active page persisted: page=%ld stored=%d",
          static_cast<long>(storedValueForDisplayPage(currentPage)),
          storedFocusPage ? 1 : 0);

    configureButtonInput(board.bootButtonPin());
    configureButtonInput(board.apButtonPin());
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    log_i(TAG, "Focus Clock active: WiFi off, entering timer-only light-sleep loop");

    FocusHoldState focusHold;
    int64_t nextRefreshUtc =
        focusClockNextRefreshUtc(focusConfig, _focusClockState,
                                 static_cast<int64_t>(time(nullptr)));
    while (isFocusDisplayPage(currentPage)) {
        const int64_t nowUtc = static_cast<int64_t>(time(nullptr));
        if (!focusClockSessionIsActive(focusConfig, _focusClockState, nowUtc)) {
            const uint32_t batteryMv = board.readBatteryMv();
            const auto chrome = buildChromeContext(cfg, nowUtc, localIP, batteryMv);
            _renderDisplayPage(board, pageManager, currentPage, nowUtc, weather,
                               calendarSnapshot, cfg, localIP, chrome);
            const uint32_t contentHash = displayContentHash(currentPage, weather, cfg, localIP,
                                                            nowUtc, batteryMv);
            gDashboardRtcPageState = snapshotDisplayRtcState(pageManager, currentPage,
                                                             nowUtc, contentHash);
            log_i(TAG, "Focus Clock complete");
            break;
        }

        if (nextRefreshUtc <= 0) {
            continue;
        }

        const int64_t secondsUntilRefresh = nextRefreshUtc - nowUtc;
        const uint32_t sleepMs = secondsUntilRefresh > 0
            ? std::min<uint32_t>(static_cast<uint32_t>(secondsUntilRefresh * 1000LL),
                                 kFocusButtonPollSleepMs)
            : 1UL;
        // Light sleep also drops the native USB port; skip it when the
        // power mode keeps the device awake.
        LightWake wake = LightWake::Timeout;
        if (_stayAwakeNow(board, cfg)) {
            delay(sleepMs);
        } else {
            wake = board.timerOnlyLightSleepMs(sleepMs);
        }
        const int64_t wakeUtc = static_cast<int64_t>(time(nullptr));
        const uint32_t wakeMs = millis();
        const bool userPressed = isPressedPin(board.apButtonPin());
        const ButtonAction focusAction = pollFocusUserHold(currentPage, userPressed,
                                                           wakeMs, focusHold);
        if (focusAction == ButtonAction::SyncCurrent &&
            applyFocusClockButtonAction(currentPage.managedPage(), focusAction, focusConfig,
                                        _focusClockState, wakeUtc)) {
            _lastButtonAction = focusAction;
            const uint32_t batteryMv = board.readBatteryMv();
            const auto chrome = buildChromeContext(cfg, wakeUtc, localIP, batteryMv);
            _renderDisplayPage(board, pageManager, currentPage, wakeUtc, weather,
                               calendarSnapshot, cfg, localIP, chrome);
            const uint32_t contentHash = displayContentHash(currentPage, weather, cfg, localIP,
                                                            wakeUtc, batteryMv);
            gDashboardRtcPageState = snapshotDisplayRtcState(pageManager, currentPage,
                                                             wakeUtc, contentHash);
            log_i(TAG, "Focus Clock stopped by USER timer-polled long press");
            waitForButtonRelease(board.apButtonPin(), 3000UL);
            break;
        }

        if (isPressedPin(board.bootButtonPin())) {
            waitForButtonRelease(board.bootButtonPin(), 3000UL);
            log_i(TAG, "Focus Clock active: suppressed BOOT press");
            continue;
        }

        if (wakeUtc < nextRefreshUtc) {
            continue;
        }

        log_i(TAG, "Focus Clock refresh wake: wake=%d nextRefreshUtc=%lld",
              static_cast<int>(wake), static_cast<long long>(nextRefreshUtc));

        const uint32_t batteryMv = board.readBatteryMv();
        const auto chrome = buildChromeContext(cfg, wakeUtc, localIP, batteryMv);
        // Periodic focus-mode re-render: prefer the partial (fast-waveform)
        // refresh on panels that support it (NM-EPD-420-BW) to avoid a
        // full-screen flash every refresh interval.
        _renderDisplayPage(board, pageManager, currentPage, wakeUtc, weather,
                           calendarSnapshot, cfg, localIP, chrome,
                           /*preferPartial=*/true);
        const uint32_t contentHash = displayContentHash(currentPage, weather, cfg, localIP,
                                                        wakeUtc, batteryMv);
        gDashboardRtcPageState = snapshotDisplayRtcState(pageManager, currentPage,
                                                         wakeUtc, contentHash);
        nextRefreshUtc = focusClockNextRefreshUtc(focusConfig, _focusClockState, wakeUtc);
    }

    return currentPage;
}

// ═════════════════════════════════════════════════════════════════════════════
// Noise monitor — periodic sample (battery mode)
// ═════════════════════════════════════════════════════════════════════════════
// Samples the microphone for periodicSampleSec, leaves the result in
// gNoiseSnapshot for the next render and powers the codec back down. Sustain /
// cooldown alerts (and the beep) fire live during the window.
void DashboardApp::_measureNoiseOnce(IBoard &board) {
    const NoiseConfig noise = storedNoiseConfig();
    NoiseMonitorService &service = noiseMonitorService();
    const bool started = service.start(board.getAudioCodec(), noise);
    const int64_t startUtc = static_cast<int64_t>(time(nullptr));
    NoiseLiveStatus live;
    if (started) {
        log_i(TAG, "Noise periodic sample: %u s", static_cast<unsigned>(noise.periodicSampleSec));
        const uint32_t startMs = millis();
        while (millis() - startMs < static_cast<uint32_t>(noise.periodicSampleSec) * 1000UL) {
            delay(50);
        }
        live = service.status();
        service.stop();
        if (live.alertCount > 0) {
            gNoisePeriodicAlerts += live.alertCount;
            gNoiseLastAlertUtc = startUtc + static_cast<int64_t>(live.uptimeSec) -
                                 static_cast<int64_t>(live.secondsSinceAlert);
        }
        log_i(TAG, "Noise periodic result: leq=%.1f peak=%.1f alerts=%lu samples=%lu",
              live.averageDb, live.peakDb, static_cast<unsigned long>(live.alertCount),
              static_cast<unsigned long>(live.sampleCount));
    }
    gNoiseSnapshot = buildNoiseSnapshot(live, noise, started, board.hasHighlightColor(),
                                        /*periodic=*/true, static_cast<int64_t>(time(nullptr)));
}

// ═════════════════════════════════════════════════════════════════════════════
// Noise monitor — always-on session (USB power)
// ═════════════════════════════════════════════════════════════════════════════
// Keeps the device awake on the Noise page: the sampling task measures
// continuously, the panel redraws on level changes and every refreshSec
// (60-300 s), and the web portal stays reachable so thresholds can be
// tuned live. BOOT/USER short presses leave the page (the newly selected page
// is rendered before returning), USER long press clears the statistics, BOOT
// long press opens AP setup. Also returns when the mode is switched to
// periodic from the web page, so the caller can fall through to deep sleep.
DisplayPageState DashboardApp::_runNoiseMonitorSession(IBoard &board, PageManager &pageManager,
                                                       DisplayPageState currentPage,
                                                       WeatherClass &weather,
                                                       CalendarPageSnapshot &calendarSnapshot,
                                                       PageSyncRequirements &completedRequirements,
                                                       const AppConfig &cfg,
                                                       String &localIP,
                                                       const CapacityProfile &capacity) {
    if (!isNoiseDisplayPage(currentPage)) {
        return currentPage;
    }
    AppConfig liveCfg = cfg;
    NoiseConfig noise = storedNoiseConfig();
    applyNoiseConfigToAppConfig(liveCfg, noise);
    if (noise.mode != NoiseMode::AlwaysOn) {
        return currentPage;
    }

    savePersistedDisplayPage(currentPage);  // power loss → come back here
    NoiseMonitorService &service = noiseMonitorService();
    const bool micOk = service.start(board.getAudioCodec(), noise);

    // Keep the settings page reachable for the whole session: on the
    // configured network when possible, otherwise on the fallback SoftAP.
    // Monitoring and the display never wait on the network.
    bool connectedHere = false;
    if (WiFi.status() != WL_CONNECTED && !fallbackApActive()) {
        if (liveCfg.wifiSsid.length() > 0) {
            WifiManager sessionWifi;
            connectedHere = sessionWifi.connect(liveCfg.wifiSsid, liveCfg.wifiPassword);
        }
        if (!connectedHere) {
            log_w(TAG, "Noise session: WiFi unavailable, starting fallback AP");
            _startFallbackAp(liveCfg, localIP);
        }
    }
    if (WiFi.status() == WL_CONNECTED) {
        localIP = WiFi.localIP().toString();
        if (!fallbackApActive()) {
            WiFi.setSleep(true);
        }
    }
    const bool networkUp = WiFi.status() == WL_CONNECTED || fallbackApActive();
    WebServer webServer;
    const bool ownsWebServer = networkUp && !webServer.isRunning();
    if (ownsWebServer) {
        webServer.start();
    }
    // BLE for the Android app: live level without WiFi, settings and
    // commands after pairing with the PIN shown on the page.
    char bleName[24];
    {
        uint8_t mac[6];
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(bleName, sizeof(bleName), "NoiseMon-%02x%02x%02x", mac[3], mac[4], mac[5]);
    }
    const bool bleOk = micOk && noiseBleService().start(bleName);
    log_i(TAG, "Noise session: mic=%d web=%s http://%s/ ble=%s", micOk ? 1 : 0,
          networkUp ? "on" : "off", localIP.c_str(), bleOk ? bleName : "off");

    auto finish = [&]() {
        noiseBleService().stop();
        service.setSilenceButtonPin(-1);
        service.stop();
        if (ownsWebServer) {
            webServer.stop();
        }
        if (connectedHere) {
            WiFi.disconnect(true);
            WiFi.mode(WIFI_OFF);
        }
    };

    const bool partialPanel = board.epd().supportsPartialRefresh();
    uint32_t batteryMv = board.readBatteryMv();
    uint32_t lastBatteryMs = millis();

    auto renderNoise = [&](const NoiseLiveStatus &live, bool preferPartial) {
        const int64_t nowUtc = static_cast<int64_t>(time(nullptr));
        if (millis() - lastBatteryMs > 60000UL) {
            batteryMv = board.readBatteryMv();
            lastBatteryMs = millis();
        }
        gNoiseSnapshot = buildNoiseSnapshot(live, noise, micOk, board.hasHighlightColor(),
                                            /*periodic=*/false, nowUtc);
        if (bleOk) {
            gNoiseSnapshot.pairingText = "BT PIN " + std::to_string(NoiseBleService::passkey());
        }
        const auto chrome = buildChromeContext(liveCfg, nowUtc, localIP, batteryMv);
        _renderDisplayPage(board, pageManager, currentPage, nowUtc, weather, calendarSnapshot,
                           liveCfg, localIP, chrome, preferPartial);
        gDashboardRtcPageState = snapshotDisplayRtcState(
            pageManager, currentPage, nowUtc,
            displayContentHash(currentPage, weather, liveCfg, localIP, nowUtc, batteryMv));
    };

    if (!micOk) {
        // Show the failure once and hand control back; looping here would keep
        // the device awake for nothing.
        renderNoise(NoiseLiveStatus(), false);
        finish();
        return currentPage;
    }

    // Let the microphone settle before the first render: the first windows
    // after codec power-up read near silence (a bogus "2 dB" stayed on the
    // 4-color panel). ~1 s of readings, capped at 4 s.
    const uint32_t waitStart = millis();
    while (service.status().sampleCount < 8 && millis() - waitStart < 4000UL) {
        delay(25);
    }

    const uint8_t bootPin = board.bootButtonPin();
    const uint8_t userPin = board.apButtonPin();
    configureButtonInput(bootPin);
    configureButtonInput(userPin);
    waitForButtonRelease(bootPin, 3000UL);
    waitForButtonRelease(userPin, 3000UL);

    // BOOT silences warning beeps; the sampling task polls it so a press is
    // caught even during a long e-paper refresh.
    service.setSilenceButtonPin(bootPin == 0xFF ? -1 : static_cast<int>(bootPin));

    ButtonController buttons;
    uint32_t seenGeneration = NoiseMonitorService::settingsGeneration();
    // Redraw when the level changes (alert reached / back to normal) and
    // every refreshSec (60-300 s) otherwise.
    NoiseRenderInputs view;
    uint32_t consecutivePartials = 0;
    bool forceRender = true;

    while (true) {
        // Settings saved from the web page: reload thresholds (the service was
        // already updated by the API handler) and redraw the scale.
        if (NoiseMonitorService::settingsGeneration() != seenGeneration) {
            seenGeneration = NoiseMonitorService::settingsGeneration();
            noise = storedNoiseConfig();
            applyNoiseConfigToAppConfig(liveCfg, noise);
            service.applyConfig(noise);
            if (noise.mode != NoiseMode::AlwaysOn) {
                log_i(TAG, "Noise session: switched to periodic mode, leaving session");
                finish();
                return currentPage;
            }
            forceRender = true;
        }

        // On the fallback AP the station keeps retrying the configured
        // network in the background; pick up the new address when it joins.
        if (fallbackApActive() && WiFi.status() == WL_CONNECTED &&
            localIP != WiFi.localIP().toString()) {
            localIP = WiFi.localIP().toString();
            log_i(TAG, "Noise session: joined %s in the background, IP=%s (AP stays up)",
                  liveCfg.wifiSsid.c_str(), localIP.c_str());
            forceRender = true;  // show the new address in the footer
        }

        const NoiseLiveStatus live = service.status();
        view.level = live.level;
        view.nowMs = millis();
        view.refreshSec = noise.refreshSec;
        view.force = forceRender;
        if (noiseShouldRender(view)) {
            const bool usePartial = view.hasRendered && partialPanel &&
                                    consecutivePartials < kNoiseMaxConsecutivePartials;
            renderNoise(live, usePartial);
            consecutivePartials = usePartial ? consecutivePartials + 1 : 0;
            view.hasRendered = true;
            view.shownLevel = live.level;
            view.lastRenderMs = millis();
            forceRender = false;
        }

        const uint32_t nowMs = millis();
        ButtonAction action = ButtonAction::None;
        if (bootPin != 0xFF) {
            action = buttons.update(ButtonId::Boot, isPressedPin(bootPin), nowMs);
        }
        if (action == ButtonAction::None && userPin != 0xFF) {
            action = buttons.update(ButtonId::User, isPressedPin(userPin), nowMs);
        }
        if (action == ButtonAction::None) {
            delay(20);
            continue;
        }
        // BOOT short press while warning beeps play (or just silenced by the
        // sampling task) silences them instead of changing the page.
        if (action == ButtonAction::NextPage) {
            const uint32_t silencedAt = NoiseMonitorService::lastSilenceMs();
            if (service.status().beeping ||
                (silencedAt != 0 && millis() - silencedAt < 5000UL)) {
                service.requestSilence();
                log_i(TAG, "Noise session: BOOT silenced the warning beeps");
                continue;
            }
        }
        _lastButtonAction = action;
        log_i(TAG, "Noise session button action: %s", buttonActionName(action));

        if (action == ButtonAction::OpenConfig || action == ButtonAction::RecoveryAp) {
            finish();
            _apMode = true;
            _enterApMode(board);  // never returns
            return currentPage;
        }
        if (action == ButtonAction::SyncCurrent) {
            service.requestStatsReset();
            delay(200);  // let the task apply it before the redraw
            forceRender = true;
            continue;
        }
        if (action == ButtonAction::NextPage || action == ButtonAction::PreviousPage) {
            const DisplayPageState selectedPage =
                applyButtonDisplayPageAction(pageManager, currentPage, action);
            if (isNoiseDisplayPage(selectedPage)) {
                continue;  // only one enabled page
            }
            finish();
            const bool online = WiFi.status() == WL_CONNECTED;
            _ensurePageData(board, selectedPage, weather, calendarSnapshot,
                            completedRequirements, liveCfg, localIP, capacity, online);
            const int64_t nowUtc = static_cast<int64_t>(time(nullptr));
            batteryMv = board.readBatteryMv();
            const auto chrome = buildChromeContext(liveCfg, nowUtc, localIP, batteryMv);
            _renderDisplayPage(board, pageManager, selectedPage, nowUtc, weather,
                               calendarSnapshot, liveCfg, localIP, chrome);
            gDashboardRtcPageState = snapshotDisplayRtcState(
                pageManager, selectedPage, nowUtc,
                displayContentHash(selectedPage, weather, liveCfg, localIP, nowUtc, batteryMv));
            return selectedPage;
        }
    }
}

void DashboardApp::_showErrorPage(IBoard &board, const char *title, const char *msg) {
    PageError errorPage;
    errorPage.create(board.gfx(), board.dispWidth(), board.dispHeight(),
                     board.colorAccent(), board.hasAccentColor());
    errorPage.setMessage(title, msg);
    board.epd().firstPage();
    do { errorPage.draw(); } while (board.epd().nextPage());
}

DisplayPageState DashboardApp::_runInteractiveWindow(IBoard &board, PageManager &pageManager,
                                                     DisplayPageState currentPage,
                                                     WeatherClass &weather,
                                                     CalendarPageSnapshot &calendarSnapshot,
                                                     PageSyncRequirements &completedRequirements,
                                                     const AppConfig &cfg,
                                                     String &localIP,
                                                     const CapacityProfile &capacity,
                                                     bool networkAvailable) {
    const uint8_t bootPin = board.bootButtonPin();
    const uint8_t userPin = board.apButtonPin();
    configureButtonInput(bootPin);
    configureButtonInput(userPin);

    const uint32_t releaseStart = millis();
    while ((isPressedPin(bootPin) || isPressedPin(userPin)) &&
           millis() - releaseStart < 3000UL) {
        delay(20);
    }

    uint32_t lastActivityMs = millis();
    ButtonController buttons;
    FocusHoldState focusHold;
    WakeCoordinator wakeCoordinator;
    while (true) {
        const uint32_t nowMs = millis();
        WakeInputs wakeInput;
        wakeInput.currentState = PowerState::Interactive;
        wakeInput.signal = WakeSignal::Inactivity;
        wakeInput.secondsSinceActivity = (nowMs - lastActivityMs) / 1000UL;
        wakeInput.interactiveIdleSeconds = kInteractiveIdleSec;
        if (wakeCoordinator.decide(wakeInput).nextState == PowerState::DeepSleep) {
            break;
        }

        ButtonAction action = ButtonAction::None;
        const bool userPressed = isPressedPin(userPin);
        action = pollFocusUserHold(currentPage, userPressed, nowMs, focusHold);
        if (action == ButtonAction::None && bootPin != 0xFF) {
            action = buttons.update(ButtonId::Boot, isPressedPin(bootPin), nowMs);
        }
        if (action == ButtonAction::None) {
            const FocusClockConfig pollFocusConfig = focusClockConfigFromAppConfig(cfg);
            const bool focusActiveForPolling =
                isFocusDisplayPage(currentPage) &&
                focusClockSessionIsActive(pollFocusConfig, _focusClockState,
                                          static_cast<int64_t>(time(nullptr)));
            if (userPin != 0xFF && !focusActiveForPolling) {
                action = buttons.update(ButtonId::User, userPressed, nowMs);
            }
        }
        if (action == ButtonAction::None) {
            delay(20);
            continue;
        }

        _lastButtonAction = action;
        log_i(TAG, "Interactive button action: %s", buttonActionName(action));

        if (action == ButtonAction::OpenConfig || action == ButtonAction::RecoveryAp) {
            _apMode = true;
            _enterApMode(board);
            return currentPage;
        }

        const int64_t actionUtc = static_cast<int64_t>(time(nullptr));
        const uint32_t actionBatteryMv = board.readBatteryMv();
        const FocusClockConfig focusConfig = focusClockConfigFromAppConfig(cfg);
        if (isFocusDisplayPage(currentPage) &&
            applyFocusClockButtonAction(currentPage.managedPage(), action, focusConfig,
                                        _focusClockState, actionUtc)) {
            const auto chrome = buildChromeContext(cfg, actionUtc, localIP, actionBatteryMv);
            _renderDisplayPage(board, pageManager, currentPage, actionUtc, weather,
                               calendarSnapshot, cfg, localIP, chrome);
            const uint32_t contentHash = displayContentHash(currentPage, weather, cfg, localIP,
                                                            actionUtc, actionBatteryMv);
            gDashboardRtcPageState = snapshotDisplayRtcState(pageManager, currentPage,
                                                             actionUtc, contentHash);
            lastActivityMs = millis();
            if (focusClockSessionIsActive(focusConfig, _focusClockState, actionUtc)) {
                currentPage = _runFocusClockSession(board, pageManager, currentPage, weather,
                                                    calendarSnapshot, cfg, localIP);
                lastActivityMs = millis();
            }
            continue;
        }

        if (isFocusDisplayPage(currentPage) &&
            focusClockBlocksButtonAction(currentPage.managedPage(), action, focusConfig,
                                         _focusClockState, actionUtc)) {
            log_i(TAG, "Focus Clock active: blocked button action %s",
                  buttonActionName(action));
            lastActivityMs = millis();
            continue;
        }

        const DisplayPageState selectedPage = applyButtonDisplayPageAction(pageManager, currentPage, action);
        if (action == ButtonAction::NextPage || action == ButtonAction::PreviousPage) {
            currentPage = selectedPage;
            if (isNoiseDisplayPage(selectedPage)) {
                if (storedNoiseConfig().mode == NoiseMode::AlwaysOn) {
                    currentPage = _runNoiseMonitorSession(board, pageManager, selectedPage,
                                                          weather, calendarSnapshot,
                                                          completedRequirements, cfg, localIP,
                                                          capacity);
                    lastActivityMs = millis();
                    continue;
                }
                _measureNoiseOnce(board);
            }
            _ensurePageData(board, selectedPage, weather, calendarSnapshot,
                            completedRequirements, cfg, localIP, capacity,
                            networkAvailable);
            const int64_t nowUtc = static_cast<int64_t>(time(nullptr));
            const uint32_t batteryMv = board.readBatteryMv();
            const auto chrome = buildChromeContext(cfg, nowUtc, localIP, batteryMv);
            _renderDisplayPage(board, pageManager, selectedPage, nowUtc, weather,
                               calendarSnapshot, cfg, localIP, chrome);
            const uint32_t contentHash = displayContentHash(selectedPage, weather, cfg, localIP,
                                                            nowUtc, batteryMv);
            gDashboardRtcPageState = snapshotDisplayRtcState(pageManager, selectedPage, nowUtc, contentHash);
        }
        // Reset the inactivity budget AFTER processing so the render time does
        // not eat into the user's 30 s.
        lastActivityMs = millis();
    }

    return currentPage;
}

// ═════════════════════════════════════════════════════════════════════════════
// Phase 2b-vii — Power-on config window (PortalSec > 0)
// ═════════════════════════════════════════════════════════════════════════════
// Keeps WiFi associated (modem sleep is enabled by the caller) and serves the
// web portal while buttons stay active. Button actions and web requests both
// refresh the inactivity budget; a hard cap bounds the total on-time.
DisplayPageState DashboardApp::_runConfigWindow(IBoard &board, PageManager &pageManager,
                                                DisplayPageState currentPage,
                                                WeatherClass &weather,
                                                CalendarPageSnapshot &calendarSnapshot,
                                                PageSyncRequirements &completedRequirements,
                                                const AppConfig &cfg,
                                                String &localIP,
                                                const CapacityProfile &capacity) {
    const uint8_t bootPin = board.bootButtonPin();
    const uint8_t userPin = board.apButtonPin();
    configureButtonInput(bootPin);
    configureButtonInput(userPin);

    WebServer webServer;
    webServer.start();
    log_i(TAG, "Config window: %u s — portal at http://%s/",
          static_cast<unsigned>(cfg.portalWindowSec), localIP.c_str());

    ButtonController buttons;
    const uint32_t budgetMs      = static_cast<uint32_t>(cfg.portalWindowSec) * 1000UL;
    const uint32_t hardCapMs     = 10UL * 60UL * 1000UL;
    const uint32_t windowStartMs = millis();
    uint32_t lastActivityMs      = windowStartMs;
    FocusHoldState focusHold;

    while (millis() - lastActivityMs < budgetMs &&
           millis() - windowStartMs < hardCapMs) {
        const uint32_t nowMs = millis();
        // Active browsing extends the window (wrap-safe comparison).
        const uint32_t webMs = webServer.lastActivityMs();
        if (static_cast<int32_t>(webMs - lastActivityMs) > 0) {
            lastActivityMs = webMs;
        }

        // Edge-based button polling: actions fire once, on release.
        ButtonAction action = ButtonAction::None;
        const bool userPressed = isPressedPin(userPin);
        action = pollFocusUserHold(currentPage, userPressed, nowMs, focusHold);
        if (action == ButtonAction::None && bootPin != 0xFF) {
            action = buttons.update(ButtonId::Boot, isPressedPin(bootPin), nowMs);
        }
        if (action == ButtonAction::None && userPin != 0xFF) {
            const FocusClockConfig pollFocusConfig = focusClockConfigFromAppConfig(cfg);
            const bool focusActiveForPolling =
                isFocusDisplayPage(currentPage) &&
                focusClockSessionIsActive(pollFocusConfig, _focusClockState,
                                          static_cast<int64_t>(time(nullptr)));
            if (!focusActiveForPolling) {
                action = buttons.update(ButtonId::User, userPressed, nowMs);
            }
        }
        if (action == ButtonAction::None) {
            delay(20);
            continue;
        }

        _lastButtonAction = action;
        lastActivityMs = millis();
        log_i(TAG, "Config-window button action: %s", buttonActionName(action));

        if (action == ButtonAction::OpenConfig || action == ButtonAction::RecoveryAp) {
            webServer.stop();
            _apMode = true;
            _enterApMode(board);  // never returns
            return currentPage;
        }

        const int64_t actionUtc = static_cast<int64_t>(time(nullptr));
        const uint32_t actionBatteryMv = board.readBatteryMv();
        const FocusClockConfig focusConfig = focusClockConfigFromAppConfig(cfg);
        if (isFocusDisplayPage(currentPage) &&
            applyFocusClockButtonAction(currentPage.managedPage(), action, focusConfig,
                                        _focusClockState, actionUtc)) {
            const auto chrome = buildChromeContext(cfg, actionUtc, localIP, actionBatteryMv);
            _renderDisplayPage(board, pageManager, currentPage, actionUtc, weather,
                               calendarSnapshot, cfg, localIP, chrome);
            const uint32_t contentHash = displayContentHash(currentPage, weather, cfg, localIP,
                                                            actionUtc, actionBatteryMv);
            gDashboardRtcPageState = snapshotDisplayRtcState(pageManager, currentPage,
                                                             actionUtc, contentHash);
            lastActivityMs = millis();
            if (focusClockSessionIsActive(focusConfig, _focusClockState, actionUtc)) {
                webServer.stop();
                currentPage = _runFocusClockSession(board, pageManager, currentPage, weather,
                                                    calendarSnapshot, cfg, localIP);
                return _runInteractiveWindow(board, pageManager, currentPage, weather,
                                             calendarSnapshot, completedRequirements,
                                             cfg, localIP, capacity, false);
            }
            delay(20);
            continue;
        }

        if (isFocusDisplayPage(currentPage) &&
            focusClockBlocksButtonAction(currentPage.managedPage(), action, focusConfig,
                                         _focusClockState, actionUtc)) {
            log_i(TAG, "Focus Clock active: blocked config-window button action %s",
                  buttonActionName(action));
            delay(20);
            continue;
        }

        const DisplayPageState selectedPage = applyButtonDisplayPageAction(pageManager, currentPage, action);
        if (action == ButtonAction::NextPage || action == ButtonAction::PreviousPage) {
            currentPage = selectedPage;
            if (isNoiseDisplayPage(selectedPage)) {
                if (storedNoiseConfig().mode == NoiseMode::AlwaysOn) {
                    // The config window's web server keeps running inside the
                    // session (it only stops servers it started itself).
                    currentPage = _runNoiseMonitorSession(board, pageManager, selectedPage,
                                                          weather, calendarSnapshot,
                                                          completedRequirements, cfg, localIP,
                                                          capacity);
                    lastActivityMs = millis();
                    delay(20);
                    continue;
                }
                _measureNoiseOnce(board);
            }
            _ensurePageData(board, selectedPage, weather, calendarSnapshot,
                            completedRequirements, cfg, localIP, capacity, true);
            const int64_t nowUtc = static_cast<int64_t>(time(nullptr));
            const uint32_t batteryMv = board.readBatteryMv();
            const auto chrome = buildChromeContext(cfg, nowUtc, localIP, batteryMv);
            _renderDisplayPage(board, pageManager, selectedPage, nowUtc, weather,
                               calendarSnapshot, cfg, localIP, chrome);
            const uint32_t contentHash = displayContentHash(selectedPage, weather, cfg, localIP,
                                                            nowUtc, batteryMv);
            gDashboardRtcPageState = snapshotDisplayRtcState(pageManager, selectedPage, nowUtc, contentHash);
            // Reset the budget AFTER rendering so refresh time is not billed
            // to the user's window.
            lastActivityMs = millis();
        }
        delay(20);
    }

    log_i(TAG, "Config window closed");
    webServer.stop();
    return currentPage;
}

void DashboardApp::_enterScheduledSleep(IBoard &board, uint64_t deepSleepUs,
                                        DisplayPageState currentPage, const AppConfig &cfg) {
    const bool stored = savePersistedDisplayPage(currentPage);
    const PowerMode powerMode = powerModeFromValue(cfg.powerMode);
    const bool usbHost = board.usbHostConnected();
    const bool stayAwake = shouldStayAwake(powerMode, usbHost);
    log_i(TAG, "%s: timer=%llu us currentPage=%ld stored=%d power=%s usbHost=%d",
          stayAwake ? "Waiting awake (no sleep)" : "Entering deep sleep",
          static_cast<unsigned long long>(deepSleepUs),
          static_cast<long>(storedValueForDisplayPage(currentPage)),
          stored, powerModeName(powerMode), usbHost ? 1 : 0);
    board.epd().hibernate();
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    // Belt-and-braces: make sure nothing the render path opened (sensors in
    // particular) is still energised when we go down.
    board.shutdownSensors();
    if (stayAwake) {
        _waitAwake(board, deepSleepUs, powerMode);
        return;
    }
    board.deepSleep(deepSleepUs);
}

void DashboardApp::_startFallbackAp(const AppConfig &cfg, String &localIP) {
    if (fallbackApActive()) {
        localIP = WiFi.softAPIP().toString();
        return;
    }
    char apSsid[32];
    apSsidForThisDevice(apSsid, sizeof(apSsid));
    // AP+STA: serve the portal on our own network while the station keeps
    // retrying the configured one in the background.
    WiFi.disconnect();
    WiFi.mode(WIFI_AP_STA);
    const IPAddress apIP(192, 168, 4, 1);
    WiFi.softAPConfig(apIP, apIP, IPAddress(255, 255, 255, 0));
    const bool apOk = WiFi.softAP(apSsid, kApPassword);
    if (cfg.wifiSsid.length() > 0) {
        WiFi.setAutoReconnect(true);
        WiFi.begin(cfg.wifiSsid.c_str(), cfg.wifiPassword.c_str());
    }
    localIP = WiFi.softAPIP().toString();
    log_i(TAG, "Fallback AP %s: SSID=%s key=%s portal=http://%s/ (retrying %s in background)",
          apOk ? "up" : "FAILED", apSsid, kApPassword, localIP.c_str(),
          cfg.wifiSsid.c_str());
}

bool DashboardApp::_stayAwakeNow(IBoard &board, const AppConfig &cfg) {
    return shouldStayAwake(powerModeFromValue(cfg.powerMode), board.usbHostConnected());
}

void DashboardApp::_waitAwake(IBoard &board, uint64_t waitUs, PowerMode mode) {
    const uint8_t bootPin = board.bootButtonPin();
    if (bootPin != 0xFF) {
        configureButtonInput(bootPin);
    }
    const uint64_t startUs = static_cast<uint64_t>(esp_timer_get_time());
    uint64_t usbLostSinceUs = 0;
    for (;;) {
        const uint64_t nowUs = static_cast<uint64_t>(esp_timer_get_time());
        const uint64_t elapsedUs = nowUs - startUs;
        if (waitUs > 0 && elapsedUs >= waitUs) {
            log_i(TAG, "Awake wait done: starting next cycle");
            _awakeWake = AwakeWake::Timer;
            return;
        }
        if (bootPin != 0xFF && digitalRead(bootPin) == LOW) {
            log_i(TAG, "Awake wait: BOOT pressed");
            _awakeWake = AwakeWake::Boot;
            return;
        }
        if (mode == PowerMode::Auto) {
            if (board.usbHostConnected()) {
                usbLostSinceUs = 0;
            } else if (usbLostSinceUs == 0) {
                usbLostSinceUs = nowUs;
            } else if (nowUs - usbLostSinceUs >= kUsbHostLostGraceUs) {
                const uint64_t remainingUs =
                    waitUs == 0 ? 0 : (waitUs > elapsedUs ? waitUs - elapsedUs : 1);
                log_i(TAG, "USB host gone: deep sleeping for the remaining %llu us",
                      static_cast<unsigned long long>(remainingUs));
                board.deepSleep(remainingUs);  // does not return
            }
        }
        delay(50);
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// Entry point
// ═════════════════════════════════════════════════════════════════════════════
void DashboardApp::run() {
    _detectWakeup(); // must be first — times button press before board.init()

    IBoard &board = getBoard();
    board.init();
    delay(kSerialSettleMs);

    log_i(TAG, "=== ESP32-Dashboard starting (cause=%d, cold=%d, fails=%d) ===",
          (int)gCycleWakeCause, _coldBoot, _failCount);
    const bool hasPsram = psramFound();
    const size_t psramBytes = ESP.getPsramSize();
    const CapacityProfile capacity = detectCapacity(hasPsram, psramBytes);
    log_i(TAG,
          "Memory: psram=%s size=%u freePsram=%u heap=%u maxAlloc=%u profile=%s slots=%u events=%u sourceMax=%u",
          hasPsram ? "yes" : "no",
          static_cast<unsigned>(psramBytes),
          static_cast<unsigned>(ESP.getFreePsram()),
          static_cast<unsigned>(ESP.getFreeHeap()),
          static_cast<unsigned>(ESP.getMaxAllocHeap()),
          capacity.extended ? "Extended" : "Safe",
          capacity.calendarSlots,
          capacity.maxExpandedEvents,
          static_cast<unsigned>(capacity.maxSourceBytes));

    AppConfig cfg;
    loadAppConfig(cfg);
    // Create the noise service (and its mutex) on the main task before any
    // web server can reach it from the async TCP task.
    (void)noiseMonitorService();
    const NoiseConfig bootNoise = noiseConfigFromAppConfig(cfg);
    log_i(TAG, "Config: ssid=%s  lat=%s  lon=%s  utcOffset=%+d  lang=%s  sleep=%dmin",
          cfg.wifiSsid.c_str(), cfg.lat.c_str(), cfg.lon.c_str(),
          cfg.utcOffset, cfg.language.c_str(), cfg.sleepDuration);
    const PageSettings settings = pageSettingsFromConfig(cfg);
    PageManager pageManager(settings);
    const DisplayPageState persistedPage = loadPersistedDisplayPage(settings);
    const bool forceFocusRestore =
        _focusClockState.active && isFocusDisplayPage(persistedPage);
    // A wall-mounted always-on noise sign must come back to its page after a
    // power cut, not to the default home page.
    const bool forceNoiseRestore =
        isNoiseDisplayPage(persistedPage) && bootNoise.mode == NoiseMode::AlwaysOn;
    DisplayPageState displayPage = selectStartupDisplayPage(persistedPage, settings,
                                                            _restorePersistedPage,
                                                            forceFocusRestore ||
                                                                forceNoiseRestore);
#if defined(UI_LAYOUT_EPD_400x300)
    // Power-up (not a wake from sleep): the Noise Monitor is the default
    // screen whenever its page is enabled.
    if (!_restorePersistedPage && !forceFocusRestore &&
        (settings.enabledMask & pageMask(PageId::NoiseMonitor)) != 0) {
        displayPage = DisplayPageState::managed(PageId::NoiseMonitor);
    }
#endif
    if (!displayPage.isHomeWeather()) {
        displayPage = DisplayPageState::managed(pageManager.restoreStoredPage(displayPage.managedPage()));
    } else {
        pageManager.restoreStoredPage(pageManager.firstPage());
    }
    const bool focusActiveStartup =
        _focusClockState.active && isFocusDisplayPage(displayPage);
    const bool noiseAlwaysOnStartup =
        isNoiseDisplayPage(displayPage) && bootNoise.mode == NoiseMode::AlwaysOn;
    const bool noisePeriodicStartup =
        isNoiseDisplayPage(displayPage) && bootNoise.mode == NoiseMode::Periodic;
    log_i(TAG, "Startup page: %ld persisted=%ld restore=%d focusRestore=%d",
          static_cast<long>(storedValueForDisplayPage(displayPage)),
          static_cast<long>(storedValueForDisplayPage(persistedPage)),
          _restorePersistedPage ? 1 : 0,
          forceFocusRestore ? 1 : 0);
    const PageSyncRequirements syncReq =
        syncRequirementsForDisplayPage(displayPage.isHomeWeather(), displayPage.managedPage());
    log_i(TAG, "Sync requirements: weather=%d calendar=%d finance=%d news=%d",
          syncReq.weather ? 1 : 0, syncReq.calendar ? 1 : 0,
          syncReq.finance ? 1 : 0, syncReq.news ? 1 : 0);

    _initHardware(board, _coldBoot);

    if (_apMode)   { _enterApMode(board); /* never returns */ }
    const bool forceInitialRender = _coldBoot;
    if (_coldBoot && !focusActiveStartup) {
        char splashBuf[64];
        snprintf(splashBuf, sizeof(splashBuf), "Connecting to\n%s...",
                 cfg.wifiSsid.c_str());
        _showLoadingPage(board, splashBuf);
    }
    _coldBoot = false;

    WeatherClass weather;
    String localIP;
    WifiManager wifi;
    bool dataOk = true;
    if (focusActiveStartup) {
        log_i(TAG, "Focus Clock active startup: skipping WiFi connect and data sync");
    } else {
        if (!_connectAndSync(board, wifi, cfg)) {
            // Never block on the network: bring up the SoftAP for the portal
            // and keep the display running. Pages that need fresh weather
            // keep their last image this cycle; everything else (the noise
            // monitor in particular) carries on offline.
            log_w(TAG, "WiFi failed — fallback AP, display continues");
            _startFallbackAp(cfg, localIP);
            dataOk = noiseAlwaysOnStartup || !syncReq.weather;
        } else {
            dataOk = _fetchData(board, weather, cfg, localIP, syncReq.weather);
        }
    }

    if (!dataOk) {
        if (fallbackApActive() && cfg.portalWindowSec > 0) {
            // Offline with nothing new to draw: still give the portal its
            // window on the fallback AP so WiFi settings can be fixed.
            WebServer apPortal;
            apPortal.start();
            log_i(TAG, "Fallback AP portal open: http://%s/ for %u s",
                  localIP.c_str(), static_cast<unsigned>(cfg.portalWindowSec));
            uint32_t lastActivityMs = millis();
            const uint32_t windowMs = static_cast<uint32_t>(cfg.portalWindowSec) * 1000UL;
            const uint32_t openedMs = millis();
            while (millis() - lastActivityMs < windowMs &&
                   millis() - openedMs < 10UL * 60UL * 1000UL) {
                const uint32_t webMs = apPortal.lastActivityMs();
                if (static_cast<int32_t>(webMs - lastActivityMs) > 0) {
                    lastActivityMs = webMs;
                }
                delay(50);
            }
            apPortal.stop();
        }
        wifi.disconnect();
        log_i(TAG, "WiFi disconnected");
        log_i(TAG, "Sleeping for %d minutes", cfg.sleepDuration);
        _enterScheduledSleep(board,
                             static_cast<uint64_t>(cfg.sleepDuration) * 60ULL * 1000000ULL,
                             displayPage, cfg);
        return;
    }

    const RtcPageState previousRtcPageState = gDashboardRtcPageState;
    const PageId previousPage = previousRtcPageState.currentPage;
    const PageId selectedPage = renderCoordinatorPageId(displayPage);
    const int64_t nowUtc = static_cast<int64_t>(time(nullptr));
    const uint32_t batteryMv = board.readBatteryMv();
    const auto chrome = buildChromeContext(cfg, nowUtc, localIP, batteryMv);
    CalendarPageSnapshot calendarSnapshot = syncReq.calendar
        ? syncCalendarPageSnapshot(cfg, nowUtc, capacity)
        : calendarEmptyStateSnapshot(CalendarEmptyStateKind::SetupRequired, nowUtc,
                                     cfg.timeZoneId.c_str(),
                                     isTwentyFourHourFormat(cfg.timeFormat));
#if defined(UI_LAYOUT_EPD_400x300)
    gFinanceSnapshot = syncReq.finance
        ? syncFinancePageSnapshot(cfg, nowUtc, capacity)
        : sampleFinancePageSnapshot();
    gNewsSnapshot = syncReq.news
        ? syncNewsPageSnapshot(cfg, capacity)
        : sampleNewsPageSnapshot();
#endif
    PageSyncRequirements completedRequirements;
    if (!focusActiveStartup) {
        markSyncRequirementsCompleted(completedRequirements, syncReq);
    }
    if (noisePeriodicStartup) {
        _measureNoiseOnce(board);  // sample first so this wake renders the result
    }
    const uint32_t contentHash = displayContentHash(displayPage, weather, cfg, localIP,
                                                    nowUtc, batteryMv);
    RenderInputs renderInput;
    renderInput.requestedPage = selectedPage;
    renderInput.currentPage = previousPage;
    renderInput.contentHash = contentHash;
    renderInput.lastContentHash = previousRtcPageState.lastContentHash;
    renderInput.nowUtc = nowUtc;
    renderInput.lastFullRefreshUtc = previousRtcPageState.lastFullRefreshUtc;
    renderInput.forceRefresh = forceInitialRender || _lastButtonAction != ButtonAction::None;

    RenderCoordinator renderCoordinator;
    const RenderDecision renderDecision = renderCoordinator.decide(renderInput);
    if (noiseAlwaysOnStartup) {
        // The session renders as soon as the first reading arrives; drawing a
        // placeholder first would cost an extra full refresh on colour panels.
        log_i(TAG, "Initial render deferred to the noise session");
    } else if (renderDecision.shouldRender) {
        _renderDisplayPage(board, pageManager, displayPage, nowUtc, weather, calendarSnapshot,
                           cfg, localIP, chrome);
        gDashboardRtcPageState = snapshotDisplayRtcState(pageManager, displayPage, nowUtc, contentHash);
    } else {
        log_i(TAG, "Render skipped: page=%ld deferred=%d hash=0x%08lx lastHash=0x%08lx",
              static_cast<long>(storedValueForDisplayPage(displayPage)),
              renderDecision.deferred,
              static_cast<unsigned long>(contentHash),
              static_cast<unsigned long>(previousRtcPageState.lastContentHash));
        gDashboardRtcPageState = snapshotDisplayRtcState(pageManager, displayPage,
                                                         previousRtcPageState.lastFullRefreshUtc,
                                                         previousRtcPageState.lastContentHash);
    }
    DisplayPageState finalPage = displayPage;
    if (noiseAlwaysOnStartup) {
        finalPage = _runNoiseMonitorSession(board, pageManager, displayPage, weather,
                                            calendarSnapshot, completedRequirements, cfg,
                                            localIP, capacity);
    }
    if (isFocusDisplayPage(finalPage) &&
        focusClockSessionIsActive(focusClockConfigFromAppConfig(cfg), _focusClockState,
                                  static_cast<int64_t>(time(nullptr)))) {
        finalPage = _runFocusClockSession(board, pageManager, finalPage, weather,
                                          calendarSnapshot, cfg, localIP);
        finalPage = _runInteractiveWindow(board, pageManager, finalPage, weather,
                                          calendarSnapshot, completedRequirements,
                                          cfg, localIP, capacity, false);
    } else if (cfg.portalWindowSec > 0) {
        // Online profile: keep WiFi associated (modem sleep) and serve the
        // web portal for the configured window; buttons stay active too.
        // (Modem sleep is not allowed while the fallback SoftAP is up.)
        if (!fallbackApActive()) {
            WiFi.setSleep(true);
        }
        finalPage = _runConfigWindow(board, pageManager, finalPage, weather,
                                     calendarSnapshot, completedRequirements,
                                     cfg, localIP, capacity);
    } else {
        // Offline profile: radios off, awake button window until idle.
        wifi.disconnect();
        log_i(TAG, "WiFi disconnected");
        finalPage = _runInteractiveWindow(board, pageManager, finalPage, weather,
                                          calendarSnapshot, completedRequirements,
                                          cfg, localIP, capacity, false);
    }
    // The Noise page in periodic mode wakes on its own sample interval.
    int sleepMinutes = cfg.sleepDuration;
    if (isNoiseDisplayPage(finalPage)) {
        const NoiseConfig noise = storedNoiseConfig();
        if (noise.mode == NoiseMode::Periodic) {
            sleepMinutes = noise.periodicMinutes;
        }
    }
    log_i(TAG, "Sleeping for %d minutes", sleepMinutes);
    _enterScheduledSleep(board,
                         static_cast<uint64_t>(sleepMinutes) * 60ULL * 1000000ULL,
                         finalPage, cfg);
}
