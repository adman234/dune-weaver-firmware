#pragma once

// Optional rollback of a bad Wi-Fi firmware update ($OTA/Rollback, default OFF).
//
// The bootloader starts a newly uploaded image as "pending verify". If the
// board resets before the image is marked valid, the bootloader goes back to
// the previous one. The Arduino core marks it valid first thing at boot, which
// makes that useless, and it does so before NVS is up, so it can't look at a
// setting. Here that step is always put off until the settings are loaded:
//   OFF  init() marks the image valid at once, before the config is loaded.
//   ON   poll() marks it valid once it has run for kTrialMs. Any reset before
//        then rolls back: a crash, the watchdog, or the power being cut.
//
// The image being STARTED decides, so only an image that has this code can be
// rolled back. A USB flash never is: it leaves nothing pending.

#include <cstdint>

namespace OtaRollback {
    constexpr uint32_t kTrialMs = 60000;

    void init();       // in setup(), right after settings_init()
    void poll();       // from the poller, so the web server's task is running
    void markValid();  // ends the trial; no-op unless the running image is on one
}
