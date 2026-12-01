// See OtaRollback.h.

#include "OtaRollback.h"

#include "Logging.h"
#include "Settings.h"

#include <esp_ota_ops.h>
#include <esp_timer.h>

// Overrides the Arduino core's weak default (false = mark the image valid in
// initArduino(), before NVS is up). init() and poll() take over that job.
extern "C" bool verifyRollbackLater() {
    return true;
}

namespace OtaRollback {
    namespace {
        volatile bool onTrial = false;

        bool pendingVerify() {
            esp_ota_img_states_t   st;
            const esp_partition_t* running = esp_ota_get_running_partition();
            return running && esp_ota_get_state_partition(running, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;
        }
    }

    void init() {
        // Created at runtime: a static Setting in a new file can be lost to the
        // static-init order (see CLAUDE.md). The constructor loads its value.
        auto enable = holdOk(new EnumSetting(
            "Go back to the old firmware if a Wi-Fi update resets in its first minute", EXTENDED, WG, NULL, "OTA/Rollback", 0, &onoffOptions));

        onTrial = pendingVerify();
        if (onTrial && !enable->get()) {
            markValid();
        } else if (onTrial) {
            log_info("New firmware: kept once it has run for " << kTrialMs / 1000 << " s; a reset before then goes back to the old one");
        } else if (enable->get() && esp_ota_get_last_invalid_partition()) {
            // Reported on each boot until the next update replaces that image.
            log_warn("The last firmware update reset too soon, so the board went back to this version");
        }
    }

    void poll() {
        if (onTrial && esp_timer_get_time() >= int64_t(kTrialMs) * 1000) {
            markValid();
            log_info("New firmware kept");
        }
    }

    // The IDF call marks whichever image boots NEXT, so after an upload it
    // would approve the new, untried image. onTrial keeps it to the running
    // one: it is cleared here, and an upload calls this before it starts.
    void markValid() {
        if (onTrial) {
            onTrial = false;
            esp_ota_mark_app_valid_cancel_rollback();
        }
    }
}
