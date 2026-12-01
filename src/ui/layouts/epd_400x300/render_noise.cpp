#include "render_noise.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr int16_t kLeft = 18;
constexpr int16_t kRight = 382;
constexpr int16_t kContentWidth = kRight - kLeft;

// Big reading (left) and level banner (right).
constexpr int16_t kReadingCenterX = 112;
// Default-font text is anchored at its top-left on the panel; MemoryDrawSurface
// models y as the baseline, so keep y >= text height (64 px) to satisfy both.
constexpr int16_t kReadingY = 66;
constexpr Rect kBanner{224, 60, 158, 72};

// Status message, meter, ticks, stats.
constexpr int16_t kMessageY = 146;
constexpr Rect kMeter{kLeft, 176, kContentWidth, 20};
constexpr int16_t kTickLabelY = 200;
constexpr int16_t kStatsY = 214;
constexpr int16_t kStatsH = 44;
constexpr int16_t kStatusY = 266;

std::string dbText(float db) {
    return std::to_string(static_cast<int>(std::lround(std::max(0.0f, db))));
}

void fillThickRect(IDrawSurface &surface, const Rect &r, int16_t thickness, uint16_t color) {
    for (int16_t i = 0; i < thickness; ++i) {
        surface.drawRect(static_cast<int16_t>(r.x + i), static_cast<int16_t>(r.y + i),
                         static_cast<int16_t>(r.w - 2 * i), static_cast<int16_t>(r.h - 2 * i),
                         color);
    }
}

void hatch(IDrawSurface &surface, const Rect &r, uint16_t color) {
    for (int16_t x = r.x; x < r.x + r.w; x += 3) {
        surface.drawLine(x, r.y, x, static_cast<int16_t>(r.y + r.h - 1), color);
    }
}

const char *levelMessage(const NoisePageSnapshot &snapshot) {
    switch (snapshot.level) {
        case NoiseLevel::Quiet: return "NOISE LEVEL OK";
        case NoiseLevel::Moderate: return "GETTING LOUD";
        case NoiseLevel::Loud:
            return snapshot.loudMessage.empty() ? "TOO LOUD" : snapshot.loudMessage.c_str();
    }
    return "";
}

void drawBanner(IDrawSurface &surface, const NoisePageSnapshot &snapshot) {
    const std::string label = noiseLevelName(snapshot.level);
    const int16_t textY = static_cast<int16_t>(kBanner.y + (kBanner.h - 24) / 2);
    const int16_t textX = static_cast<int16_t>(kBanner.x + kBanner.w / 2);
    // MODERATE is 8 glyphs: size 3 = 144 px, fits the 158 px banner.
    switch (snapshot.level) {
        case NoiseLevel::Quiet:
            fillThickRect(surface, kBanner, 2, kDashboardBlack);
            surface.drawText(textX, textY, label, kDashboardBlack, TextAlign::Center, 3);
            break;
        case NoiseLevel::Moderate:
            if (snapshot.distinctHighlight) {
                surface.fillRect(kBanner.x, kBanner.y, kBanner.w, kBanner.h, kDashboardHighlight);
                fillThickRect(surface, kBanner, 2, kDashboardBlack);
                surface.drawText(textX, textY, label, kDashboardBlack, TextAlign::Center, 3);
            } else {
                fillThickRect(surface, kBanner, 6, kDashboardAccent);
                surface.drawText(textX, textY, label, kDashboardAccent, TextAlign::Center, 3);
            }
            break;
        case NoiseLevel::Loud:
            surface.fillRect(kBanner.x, kBanner.y, kBanner.w, kBanner.h, kDashboardAccent);
            surface.drawText(textX, textY, label, kDashboardWhite, TextAlign::Center, 3);
            break;
    }
}

int16_t meterX(const NoisePageSnapshot &snapshot, float db) {
    const int lo = noiseMeterMinDb(snapshot);
    const int hi = noiseMeterMaxDb(snapshot);
    const float clamped = std::min(std::max(db, static_cast<float>(lo)), static_cast<float>(hi));
    const float t = (clamped - static_cast<float>(lo)) / static_cast<float>(hi - lo);
    return static_cast<int16_t>(kMeter.x + std::lround(t * static_cast<float>(kMeter.w - 1)));
}

void drawMeter(IDrawSurface &surface, const NoisePageSnapshot &snapshot) {
    const int16_t xModerate = meterX(snapshot, static_cast<float>(snapshot.moderateDb));
    const int16_t xLoud = meterX(snapshot, static_cast<float>(snapshot.loudDb));
    const int16_t right = static_cast<int16_t>(kMeter.x + kMeter.w);

    // Moderate zone.
    const Rect moderateZone{xModerate, kMeter.y, static_cast<int16_t>(xLoud - xModerate), kMeter.h};
    if (snapshot.distinctHighlight) {
        surface.fillRect(moderateZone.x, moderateZone.y, moderateZone.w, moderateZone.h,
                         kDashboardHighlight);
    } else {
        hatch(surface, moderateZone, kDashboardAccent);
    }
    // Loud zone.
    surface.fillRect(xLoud, kMeter.y, static_cast<int16_t>(right - xLoud), kMeter.h,
                     kDashboardAccent);
    surface.drawRect(kMeter.x, kMeter.y, kMeter.w, kMeter.h, kDashboardBlack);
    surface.drawLine(xModerate, kMeter.y, xModerate, static_cast<int16_t>(kMeter.y + kMeter.h - 1),
                     kDashboardBlack);
    surface.drawLine(xLoud, kMeter.y, xLoud, static_cast<int16_t>(kMeter.y + kMeter.h - 1),
                     kDashboardBlack);

    // Tick labels: scale ends + both thresholds.
    surface.drawText(kMeter.x, kTickLabelY, std::to_string(noiseMeterMinDb(snapshot)),
                     kDashboardBlack, TextAlign::Left, 1);
    surface.drawText(right, kTickLabelY, std::to_string(noiseMeterMaxDb(snapshot)),
                     kDashboardBlack, TextAlign::Right, 1);
    surface.drawText(xModerate, kTickLabelY, std::to_string(snapshot.moderateDb),
                     kDashboardBlack, TextAlign::Center, 1);
    surface.drawText(xLoud, kTickLabelY, std::to_string(snapshot.loudDb), kDashboardAccent,
                     TextAlign::Center, 1);

    if (!snapshot.micOk || !snapshot.hasReading) {
        return;
    }
    // Needle: black/white/black so it reads on every zone and panel type,
    // with a pointer triangle above the bar.
    const int16_t x = meterX(snapshot, snapshot.currentDb);
    const int16_t needleLeft = std::max<int16_t>(kMeter.x, static_cast<int16_t>(x - 2));
    const int16_t needleRight = std::min<int16_t>(static_cast<int16_t>(right - 1),
                                                  static_cast<int16_t>(x + 2));
    surface.fillRect(needleLeft, static_cast<int16_t>(kMeter.y - 3),
                     static_cast<int16_t>(needleRight - needleLeft + 1),
                     static_cast<int16_t>(kMeter.h + 6), kDashboardBlack);
    surface.drawLine(x, static_cast<int16_t>(kMeter.y - 2), x,
                     static_cast<int16_t>(kMeter.y + kMeter.h + 1), kDashboardWhite);
    for (int16_t row = 0; row < 6; ++row) {
        const int16_t y = static_cast<int16_t>(kMeter.y - 10 + row);
        const int16_t half = static_cast<int16_t>(5 - row);
        const int16_t x0 = std::max<int16_t>(kMeter.x, static_cast<int16_t>(x - half));
        const int16_t x1 = std::min<int16_t>(static_cast<int16_t>(right - 1),
                                             static_cast<int16_t>(x + half));
        surface.drawLine(x0, y, x1, y, kDashboardBlack);
    }
}

void drawStat(IDrawSurface &surface, const Rect &box, const std::string &label,
              const std::string &value, uint16_t valueColor) {
    surface.drawRect(box.x, box.y, box.w, box.h, kDashboardBlack);
    surface.drawText(static_cast<int16_t>(box.x + 8), static_cast<int16_t>(box.y + 7), label,
                     kDashboardBlack, TextAlign::Left, 1);
    surface.drawText(static_cast<int16_t>(box.x + 8), static_cast<int16_t>(box.y + 21),
                     calm_grid::fitText(surface, value, static_cast<int16_t>(box.w - 16), 2),
                     valueColor, TextAlign::Left, 2);
}
}  // namespace

NoisePageSnapshot sampleNoisePageSnapshot() {
    NoisePageSnapshot snapshot;
    snapshot.hasReading = true;
    snapshot.currentDb = 63.0f;
    snapshot.level = NoiseLevel::Moderate;
    snapshot.peakDb = 82.0f;
    snapshot.averageDb = 58.0f;
    snapshot.alertCount = 2;
    snapshot.lastAlertText = "LAST ALERT 4 MIN AGO";
    return snapshot;
}

int noiseMeterMinDb(const NoisePageSnapshot &snapshot) {
    return std::min(kNoiseDbMin, snapshot.moderateDb - 10);
}

int noiseMeterMaxDb(const NoisePageSnapshot &snapshot) {
    return std::min(kNoiseDbMax, std::max(100, snapshot.loudDb + 20));
}

void renderNoiseMonitorPage(IDrawSurface &surface, const NoisePageSnapshot &snapshot,
                            size_t pageNumber, size_t pageCount, const std::string &ipText,
                            calm_grid::ChromeContext chrome) {
    calm_grid::drawPrototypePageChrome(surface, "NOISE MONITOR", calm_grid::PageIconKind::Sound,
                                       pageNumber, pageCount, chrome.timeText,
                                       ipText.empty() ? chrome.ipText : ipText,
                                       chrome.batteryText);

    if (!snapshot.micOk) {
        surface.drawText(200, 92, "NO MICROPHONE", kDashboardAccent, TextAlign::Center, 3);
        surface.drawText(200, 134, "The audio codec did not respond.", kDashboardBlack,
                         TextAlign::Center, 1);
        surface.drawText(200, 150, "This page needs an NM-EPD-420 board.", kDashboardBlack,
                         TextAlign::Center, 1);
        drawMeter(surface, snapshot);
        return;
    }

    // Reading: size 8 digits are 48x64 px; three digits (up to 120) = 144 px.
    const uint16_t readingColor =
        snapshot.level == NoiseLevel::Loud ? kDashboardAccent : kDashboardBlack;
    const std::string reading = snapshot.hasReading ? dbText(snapshot.currentDb) : "--";
    surface.drawText(kReadingCenterX, kReadingY, reading, readingColor, TextAlign::Center, 8);
    surface.drawText(kReadingCenterX, static_cast<int16_t>(kReadingY + 66), "dB SPL",
                     kDashboardBlack, TextAlign::Center, 1);

    if (snapshot.hasReading) {
        drawBanner(surface, snapshot);
        const uint16_t messageColor =
            snapshot.level == NoiseLevel::Loud ? kDashboardAccent : kDashboardBlack;
        surface.drawText(200, kMessageY,
                         calm_grid::fitText(surface, levelMessage(snapshot), kContentWidth, 2),
                         messageColor, TextAlign::Center, 2);
    } else {
        fillThickRect(surface, kBanner, 2, kDashboardBlack);
        surface.drawText(static_cast<int16_t>(kBanner.x + kBanner.w / 2),
                         static_cast<int16_t>(kBanner.y + 32), "LISTENING", kDashboardBlack,
                         TextAlign::Center, 2);
    }

    drawMeter(surface, snapshot);

    const int16_t gap = 8;
    const int16_t boxW = static_cast<int16_t>((kContentWidth - 2 * gap) / 3);
    const Rect peakBox{kLeft, kStatsY, boxW, kStatsH};
    const Rect avgBox{static_cast<int16_t>(kLeft + boxW + gap), kStatsY, boxW, kStatsH};
    const Rect alertBox{static_cast<int16_t>(kLeft + 2 * (boxW + gap)), kStatsY, boxW, kStatsH};
    const bool any = snapshot.hasReading;
    drawStat(surface, peakBox, "PEAK", any ? dbText(snapshot.peakDb) + " dB" : "--",
             any && snapshot.peakDb >= static_cast<float>(snapshot.loudDb) ? kDashboardAccent
                                                                           : kDashboardBlack);
    drawStat(surface, avgBox, "AVERAGE (LEQ)", any ? dbText(snapshot.averageDb) + " dB" : "--",
             kDashboardBlack);
    drawStat(surface, alertBox, "LOUD ALERTS", std::to_string(snapshot.alertCount),
             snapshot.alertCount > 0 ? kDashboardAccent : kDashboardBlack);

    std::string status = snapshot.modeText + "  |  " + snapshot.lastAlertText;
    if (!snapshot.pairingText.empty()) {
        // PIN first, so a long status never truncates it.
        status = snapshot.pairingText + "  |  " + status;
    }
    surface.drawText(200, kStatusY, calm_grid::fitText(surface, status, kContentWidth, 1),
                     kDashboardBlack, TextAlign::Center, 1);
}
