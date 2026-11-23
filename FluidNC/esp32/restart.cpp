#include "Driver/restart.h"
#include "esp_system.h"
#include "src/CrashTrail.h"

void restart() {
    // A deliberate reboot must not count as a failed new image.
    CrashTrail::markValid();
    esp_restart();
    while (1) {}
}

// Fall back to the built-in config only when the table is boot-looping (two
// crash resets in a row, each before it ran CrashTrail::kHealthyMs).  One
// panic mid-pattern used to strand the table in Test Drive until a reboot.
bool restart_was_panic() {
    return CrashTrail::bootLooping();
}
