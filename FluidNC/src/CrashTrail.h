#pragma once

// Crash forensics that survive a reboot without a coredump partition, plus
// OTA rollback.
//
// A breadcrumb trail lives in RTC no-init RAM, which keeps its contents through
// panic and watchdog resets.  It records what the poller was doing (the stage
// and its argument, such as an effect id or a discovery index), the last
// failed heap allocation, and the heap at the last tick.  At boot, if the reset
// was a crash, the previous trail is kept and shown in /sand_status as "crash".
//
// OTA: the Arduino core normally marks a new image valid at boot, which makes
// the bootloader's rollback useless.  Here the image stays "pending verify"
// until it has run for kHealthyMs.  If it reboots before then for any reason
// (crash, watchdog, or power loss), the bootloader returns to the previous
// image.  restart() marks the image valid first, so a deliberate reboot does
// not roll back.

#include <cstdint>

namespace CrashTrail {
    constexpr uint32_t kHealthyMs = 60000;

    void boot();  // early in setup(), before config load

    // Poller breadcrumb.  `stage` is copied, so it need not outlive the call.
    void mark(const char* stage, int32_t arg = -1);

    void healthyTick();  // from the poller; marks the image valid when stable
    void markValid();    // before a deliberate restart

    // Two or more crash resets in a row, each before kHealthyMs.  Used to fall
    // back to the built-in config instead of after any single panic.
    bool bootLooping();

    // Previous crash as JSON text ("" if the last reset was not a crash).
    const char* lastCrash();
    // "valid", "pending", "rolled_back" (the previous image failed and the
    // bootloader came back to this one) or "" when unknown.
    const char* otaState();
}
