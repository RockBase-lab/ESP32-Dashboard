#pragma once

#include <stddef.h>
#include <stdint.h>

#include <string>

#include "app/noise/noise_monitor_model.h"
#include "ui/canvas/draw_surface.h"
#include "ui/components/calm_grid.h"

struct NoisePageSnapshot {
    bool micOk = true;          // false → board has no mic or it failed to start
    bool hasReading = false;    // false → no sample yet ("--")
    float currentDb = 0.0f;
    NoiseLevel level = NoiseLevel::Quiet;
    float peakDb = 0.0f;
    float averageDb = 0.0f;
    uint32_t alertCount = 0;
    int moderateDb = kNoiseDefaultModerateDb;
    int loudDb = kNoiseDefaultLoudDb;
    std::string modeText = "LIVE";        // e.g. "LIVE" or "SAMPLED 10 S / 5 MIN"
    std::string lastAlertText = "NO ALERTS";
    std::string loudMessage = kNoiseDefaultLoudMessage;
    // e.g. "BT PIN 123456" while the phone app can connect; empty = hidden.
    std::string pairingText;
    // True on panels with a second chromatic pigment (4-color: yellow).
    // Without it the Moderate state is drawn as an accent outline/hatch so all
    // three levels stay distinguishable on 3-color and black/white panels.
    bool distinctHighlight = false;
};

NoisePageSnapshot sampleNoisePageSnapshot();

// Scale used by the horizontal meter (exposed for tests).
int noiseMeterMinDb(const NoisePageSnapshot &snapshot);
int noiseMeterMaxDb(const NoisePageSnapshot &snapshot);

void renderNoiseMonitorPage(IDrawSurface &surface, const NoisePageSnapshot &snapshot,
                            size_t pageNumber = 1, size_t pageCount = 1,
                            const std::string &ipText = "IP: --",
                            calm_grid::ChromeContext chrome = calm_grid::ChromeContext());
