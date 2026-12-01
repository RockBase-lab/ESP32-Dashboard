#pragma once

#include <stdint.h>

#include <string>
#include <vector>

enum class PageId : uint8_t {
    Overview,
    TodayAgenda,
    WeeklyTimeline,
    MonthlyOverview,
    LocalNotes,
    WeatherToday,
    WeeklyWeather,
    IndoorClimate,
    WorldClock,
    FocusClock,
    StockInfo,
    PortfolioSummary,
    EconomicCalendar,
    Headlines,
    TodayInHistory,
    ImportantMilestones,
    HomeRhythm,
    HomeAtlas,
    HomePrint,
    NoiseMonitor,
};

enum class PageCategory : uint8_t {
    Calendar,
    Weather,
    Time,
    Finance,
    News,
    Notes,
    Sound,
};

enum class PagePriority : uint8_t {
    P0,
    P1,
    P2,
};

struct PageDescriptor {
    PageId id;
    const char *name;
    PageCategory category;
    PagePriority priority;
    std::vector<std::string> requiredProviders;
    bool homeDefault;
    bool officeDefault;
    // Opt-in pages are never enabled or auto-rotated by default. Used for the
    // noise monitor, whose always-on mode keeps the device awake.
    bool optIn = false;
};

constexpr uint8_t kPageCount = 20;
constexpr uint32_t kDashboardConfigVersion = 5;

bool isValidPageId(PageId id);
uint32_t pageMask(PageId id);
const std::vector<PageDescriptor> &pageCatalog();
const PageDescriptor *findPage(PageId id);
uint32_t defaultHomePageMask();
uint32_t defaultOfficePageMask();
uint32_t defaultAutoRotateMask();
