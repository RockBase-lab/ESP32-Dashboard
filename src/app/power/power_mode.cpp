#include "power_mode.h"

PowerMode powerModeFromValue(int32_t value) {
    switch (value) {
        case static_cast<int32_t>(PowerMode::Battery): return PowerMode::Battery;
        case static_cast<int32_t>(PowerMode::AlwaysOn): return PowerMode::AlwaysOn;
        case static_cast<int32_t>(PowerMode::Auto): return PowerMode::Auto;
        default: return kDefaultPowerMode;
    }
}

bool shouldStayAwake(PowerMode mode, bool usbHostConnected) {
    switch (mode) {
        case PowerMode::AlwaysOn: return true;
        case PowerMode::Auto: return usbHostConnected;
        case PowerMode::Battery: return false;
    }
    return false;
}

const char *powerModeName(PowerMode mode) {
    switch (mode) {
        case PowerMode::Battery: return "battery";
        case PowerMode::AlwaysOn: return "always-on";
        case PowerMode::Auto: return "auto";
    }
    return "auto";
}
