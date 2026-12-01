#pragma once

#include <stdint.h>

#include "app/input/button_controller.h"
#include "app/page/page_catalog.h"
#include "app/power/power_mode.h"
#include "app/time/focus_clock_model.h"

// Forward declarations for private method parameters.
class  IBoard;
class  WifiManager;
class  WeatherClass;
class  PageManager;
class  DisplayPageState;
struct AppConfig;
struct CalendarPageSnapshot;
struct CapacityProfile;
struct PageSyncRequirements;
class  String;
namespace calm_grid { struct ChromeContext; }

// DashboardApp — top-level application controller.
//
// run() orchestrates the complete wake cycle:
//   0. Detect wakeup cause and classify boot-button press
//   1. Initialize board hardware and load config
//   2a. Long press  → AP config mode (never returns, restarts after timeout)
//   2b. Normal flow → loading → connect → fetch → render → sleep
class DashboardApp {
public:
    // One wake cycle. Ends in deep sleep, or — when the power mode keeps the
    // device awake — returns after the refresh interval so the caller can
    // run the next cycle.
    static void run();

private:
    // ── Tuning constants ───────────────────────────────────────────────────
    static constexpr uint32_t kSerialSettleMs  =  2000;            // ms after board.init()
    static constexpr uint32_t kLongPressMs     =  2000;            // long-press threshold
    static constexpr uint32_t kApTimeoutMs     = 360 * 1000;       // AP mode auto-exit (360 s)
    static constexpr uint32_t kInteractiveIdleSec = 30;            // deep-sleep entry threshold
    static constexpr int      kMaxFetchRetries =  3;               // failures before error page

    // ── RTC-retained state (survives deep sleep) ───────────────────────────
    static uint8_t _failCount;  // consecutive fetch failures
    static bool    _coldBoot;   // true only on first power-on
    static bool    _apMode;     // long press:  AP config mode
    static bool    _restorePersistedPage; // true after deep-sleep wake
    static ButtonAction _lastButtonAction;
    static FocusClockRuntimeState _focusClockState;

    // Set when a cycle waited awake instead of deep sleeping (PowerMode);
    // the next run() treats it as the matching deep-sleep wake cause. Plain
    // RAM: a real deep-sleep wake never follows an awake wait.
    enum class AwakeWake : uint8_t { None, Timer, Boot };
    static AwakeWake _awakeWake;

    // ── Phase helpers (called in order from run()) ─────────────────────────

    // 0. Read wakeup cause; classify boot-button press.
    //    Updates _apMode / _coldBoot / _failCount.
    static void _detectWakeup();

    // 1. Init EPD and optional on-board sensors.
    static void _initHardware(IBoard &board, bool coldBoot);

    // 2a. SoftAP config portal — starts AP + web server, restarts after timeout.
    static void _enterApMode(IBoard &board);

    // 2b-i. Draw a splash on the EPD (cold boot / button wake).
    static void _showLoadingPage(IBoard &board, const char *status = "Connecting...");

    // 2b-ii. Connect WiFi + sync SNTP. Returns false on failure.
    static bool _connectAndSync(IBoard &board, WifiManager &wifi, const AppConfig &cfg);

    // 2b-iii. Fetch weather + AQI; capture local IP before disconnect.
    //         Returns false on failure.
    static bool _fetchData(IBoard &board, WeatherClass &weather,
                          const AppConfig &cfg, String &outLocalIP,
                          bool fetchWeather);

    // 2b-iv. Render the weather page on the EPD.
    static void _renderWeather(IBoard &board, WeatherClass &weather,
                               const AppConfig &cfg, const String &localIP);

    // Open the on-board temperature/humidity sensor, take a single reading, and
    // power it straight back down. Returns false (leaving temp/humidity NaN)
    // when no sensor is fitted, it fails to power up, or the read fails. The
    // sensor is off on every exit path — it is never left energised.
    static bool _readIndoorSensor(IBoard &board, float &temp, float &humidity);

    // 2b-iv-b. Render a configured dashboard page.
    static void _renderDashboardPage(IBoard &board, PageManager &pageManager, PageId page,
                                     int64_t nowUtc, WeatherClass &weather,
                                     const CalendarPageSnapshot &calendarSnapshot,
                                     const AppConfig &cfg, const String &localIP,
                                     const calm_grid::ChromeContext &chrome,
                                     bool preferPartial = false);
    static void _renderDisplayPage(IBoard &board, PageManager &pageManager,
                                   DisplayPageState page, int64_t nowUtc,
                                   WeatherClass &weather,
                                   const CalendarPageSnapshot &calendarSnapshot,
                                   const AppConfig &cfg,
                                   const String &localIP,
                                   const calm_grid::ChromeContext &chrome,
                                   bool preferPartial = false);
    static void _ensurePageData(IBoard &board, DisplayPageState page,
                                WeatherClass &weather,
                                CalendarPageSnapshot &calendarSnapshot,
                                PageSyncRequirements &completedRequirements,
                                const AppConfig &cfg,
                                String &localIP,
                                const CapacityProfile &capacity,
                                bool networkAvailable);

    // 2b-vi. Awake interactive window; BOOT=next, USER=previous.
    static DisplayPageState _runInteractiveWindow(IBoard &board, PageManager &pageManager,
                                                  DisplayPageState currentPage,
                                                  WeatherClass &weather,
                                                  CalendarPageSnapshot &calendarSnapshot,
                                                  PageSyncRequirements &completedRequirements,
                                                  const AppConfig &cfg,
                                                  String &localIP,
                                                  const CapacityProfile &capacity,
                                                  bool networkAvailable);

    // 2b-vii. Power-on config window (PortalSec > 0): web portal + buttons.
    static DisplayPageState _runConfigWindow(IBoard &board, PageManager &pageManager,
                                             DisplayPageState currentPage,
                                             WeatherClass &weather,
                                             CalendarPageSnapshot &calendarSnapshot,
                                             PageSyncRequirements &completedRequirements,
                                             const AppConfig &cfg,
                                             String &localIP,
                                             const CapacityProfile &capacity);
    static DisplayPageState _runFocusClockSession(IBoard &board, PageManager &pageManager,
                                                  DisplayPageState currentPage,
                                                  WeatherClass &weather,
                                                  const CalendarPageSnapshot &calendarSnapshot,
                                                  const AppConfig &cfg,
                                                  const String &localIP);

    // Noise monitor, periodic mode: sample the microphone once and leave the
    // result in the page snapshot for the next render.
    static void _measureNoiseOnce(IBoard &board);

    // Noise monitor, always-on mode: stay awake sampling, redraw on level
    // changes, keep the web portal up. Returns the page selected when the user
    // navigates away (already rendered), or the noise page if the mode changed.
    static DisplayPageState _runNoiseMonitorSession(IBoard &board, PageManager &pageManager,
                                                    DisplayPageState currentPage,
                                                    WeatherClass &weather,
                                                    CalendarPageSnapshot &calendarSnapshot,
                                                    PageSyncRequirements &completedRequirements,
                                                    const AppConfig &cfg,
                                                    String &localIP,
                                                    const CapacityProfile &capacity);

    // Utility: draw a full-screen error message on the EPD.
    static void _showErrorPage(IBoard &board, const char *title, const char *msg);

    // Utility: persist current page, shut radios/peripherals down, then enter
    // deep sleep — or, when cfg.powerMode says to stay awake, wait awake for
    // the same interval and return.
    static void _enterScheduledSleep(IBoard &board, uint64_t deepSleepUs,
                                     DisplayPageState currentPage, const AppConfig &cfg);

    // Awake stand-in for deep sleep: returns after waitUs (0 = no timer) or a
    // BOOT press, setting _awakeWake. In Auto mode, deep sleeps for the rest of
    // the interval if the USB host disappears.
    static void _waitAwake(IBoard &board, uint64_t waitUs, PowerMode mode);

    // WiFi failed: bring up the SoftAP (same SSID/key as AP setup) for the web
    // portal without blocking, keep retrying the configured network in the
    // background, and set localIP to the AP address. The display carries on.
    static void _startFallbackAp(const AppConfig &cfg, String &localIP);

    // True when the configured power mode keeps the device out of sleep now.
    static bool _stayAwakeNow(IBoard &board, const AppConfig &cfg);
};
