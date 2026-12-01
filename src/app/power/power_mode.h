#pragma once

#include <stdint.h>

// How the device spends the time between refreshes.
//   Battery  — deep sleep between refreshes (lowest power; USB port drops).
//   AlwaysOn — never sleep; wait awake between refreshes (use on any USB
//              power, including wall chargers).
//   Auto     — stay awake while a USB host (a computer) is detected on the
//              native USB port, deep sleep otherwise. A wall charger or power
//              bank cannot be detected: the board has no VBUS sense pin, only
//              the USB-Serial/JTAG host-activity check.
enum class PowerMode : uint8_t {
    Battery = 0,
    AlwaysOn = 1,
    Auto = 2,
};

inline constexpr PowerMode kDefaultPowerMode = PowerMode::Auto;

// Map a stored/user-supplied value to a PowerMode; anything unknown falls
// back to kDefaultPowerMode.
PowerMode powerModeFromValue(int32_t value);

// True when the device should wait awake instead of entering sleep.
bool shouldStayAwake(PowerMode mode, bool usbHostConnected);

const char *powerModeName(PowerMode mode);
