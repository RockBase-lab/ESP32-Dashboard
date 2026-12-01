#include "app/dashboardApp.h"

void setup() {
    DashboardApp::run();
}

void loop() {
    // Reached only when the power mode keeps the device awake: run() then
    // returns after the refresh interval instead of deep sleeping, and each
    // loop() is the next wake cycle.
    DashboardApp::run();
}
