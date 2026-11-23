// See CrashTrail.h.
#include "CrashTrail.h"

#include "Logging.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// The Arduino core marks the running image valid at boot unless this returns
// true, which would cancel the bootloader's rollback before the new image has
// proved anything.  healthyTick() and markValid() take over that job.
extern "C" bool verifyRollbackLater() {
    return true;
}

namespace CrashTrail {
    namespace {
        constexpr uint32_t kMagic = 0x43525431;  // "CRT1"

        struct Trail {
            uint32_t magic;
            char     stage[20];
            int32_t  arg;
            uint32_t upS;      // uptime at the last tick, seconds
            uint32_t heap;     // free heap at the last tick
            uint32_t largest;  // largest free block at the last tick
            uint32_t fails;    // failed allocations this boot
            uint32_t failSize;
            uint32_t failUpS;
            char     failTask[16];
            char     terminated[16];  // task that hit an uncaught exception
            uint8_t  earlyCrashes;
            uint8_t  healthy;
        };

        RTC_NOINIT_ATTR Trail trail;

        char     lastJson[320];
        bool     validDone = false;
        uint32_t nextTickMs = 0;

        // Copy a short name, keeping only characters that need no JSON escaping.
        void copyName(char* dst, size_t cap, const char* src) {
            size_t i = 0;
            for (; src && src[i] && i + 1 < cap; i++) {
                char c = src[i];
                bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
                dst[i]  = ok ? c : '_';
            }
            dst[i] = '\0';
        }

        const char* currentTaskName() {
            if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) {
                return "init";
            }
            return pcTaskGetName(nullptr);
        }

        uint32_t uptimeMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

        // Runs in the failing allocation's context: no allocation, no logging.
        void onAllocFailed(size_t size, uint32_t caps, const char* function_name) {
            (void)caps;
            (void)function_name;
            trail.fails++;
            trail.failSize = static_cast<uint32_t>(size);
            trail.failUpS  = uptimeMs() / 1000;
            copyName(trail.failTask, sizeof(trail.failTask), currentTaskName());
        }

        // An uncaught exception (std::bad_alloc from a heap crater, most
        // likely) ends in terminate() and a panic reset; record which task.
        void onTerminate() {
            copyName(trail.terminated, sizeof(trail.terminated), currentTaskName());
            abort();
        }

        bool isCrash(esp_reset_reason_t r) {
            return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT;
        }

        const char* reasonName(esp_reset_reason_t r) {
            switch (r) {
                case ESP_RST_PANIC:
                    return "panic";
                case ESP_RST_INT_WDT:
                    return "int_wdt";
                case ESP_RST_TASK_WDT:
                    return "task_wdt";
                case ESP_RST_WDT:
                    return "wdt";
                case ESP_RST_BROWNOUT:
                    return "brownout";
                default:
                    return "other";
            }
        }
    }

    void boot() {
        esp_reset_reason_t reason = esp_reset_reason();
        if (trail.magic != kMagic || reason == ESP_RST_POWERON) {
            memset(&trail, 0, sizeof(trail));
            trail.magic = kMagic;
        }

        lastJson[0] = '\0';
        if (isCrash(reason)) {
            trail.stage[sizeof(trail.stage) - 1]             = '\0';
            trail.failTask[sizeof(trail.failTask) - 1]       = '\0';
            trail.terminated[sizeof(trail.terminated) - 1]   = '\0';
            // A brownout is a power problem, not a firmware one: report it but
            // keep it out of the boot-loop count (the built-in config would not
            // fix it, only strand the table).
            if (reason == ESP_RST_BROWNOUT) {
                trail.earlyCrashes = 0;
            } else {
                trail.earlyCrashes = trail.healthy ? 1 : (trail.earlyCrashes < 255 ? trail.earlyCrashes + 1 : 255);
            }
            snprintf(lastJson,
                     sizeof(lastJson),
                     "{\"reason\":\"%s\",\"stage\":\"%s\",\"arg\":%d,\"up\":%u,\"heap\":%u,\"largest\":%u,"
                     "\"fails\":%u,\"fail_size\":%u,\"fail_up\":%u,\"fail_task\":\"%s\",\"terminate\":\"%s\",\"early\":%u}",
                     reasonName(reason),
                     trail.stage,
                     static_cast<int>(trail.arg),
                     static_cast<unsigned>(trail.upS),
                     static_cast<unsigned>(trail.heap),
                     static_cast<unsigned>(trail.largest),
                     static_cast<unsigned>(trail.fails),
                     static_cast<unsigned>(trail.failSize),
                     static_cast<unsigned>(trail.failUpS),
                     trail.failTask,
                     trail.terminated,
                     static_cast<unsigned>(trail.earlyCrashes));
            log_warn("Previous crash: " << lastJson);
        } else {
            trail.earlyCrashes = 0;
        }

        // Start a fresh trail for this boot.
        trail.healthy = 0;
        copyName(trail.stage, sizeof(trail.stage), "boot");
        trail.arg           = -1;
        trail.upS           = 0;
        trail.fails         = 0;
        trail.failSize      = 0;
        trail.failUpS       = 0;
        trail.failTask[0]   = '\0';
        trail.terminated[0] = '\0';

        heap_caps_register_failed_alloc_callback(onAllocFailed);
        std::set_terminate(onTerminate);

        if (*otaState() == 'p') {
            log_info("New firmware: rolls back unless it runs " << (kHealthyMs / 1000) << "s");
        }
    }

    void mark(const char* stage, int32_t arg) {
        copyName(trail.stage, sizeof(trail.stage), stage);
        trail.arg = arg;
    }

    void healthyTick() {
        uint32_t now = uptimeMs();
        if (static_cast<int32_t>(now - nextTickMs) < 0) {
            return;
        }
        nextTickMs    = now + 1000;
        trail.upS     = now / 1000;
        trail.heap    = static_cast<uint32_t>(xPortGetFreeHeapSize());
        trail.largest = static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
        if (!trail.healthy && now >= kHealthyMs) {
            trail.healthy      = 1;
            trail.earlyCrashes = 0;
            markValid();
        }
    }

    void markValid() {
        if (validDone) {
            return;
        }
        validDone = true;
        esp_ota_img_states_t st;
        const esp_partition_t* running = esp_ota_get_running_partition();
        if (running && esp_ota_get_state_partition(running, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
            esp_ota_mark_app_valid_cancel_rollback();
            log_info("Firmware marked valid");
        }
    }

    bool bootLooping() { return trail.magic == kMagic && trail.earlyCrashes >= 2; }

    const char* lastCrash() { return lastJson; }

    const char* otaState() {
        esp_ota_img_states_t   st;
        const esp_partition_t* running = esp_ota_get_running_partition();
        if (!running || esp_ota_get_state_partition(running, &st) != ESP_OK) {
            return "";
        }
        if (st == ESP_OTA_IMG_PENDING_VERIFY) {
            return "pending";
        }
        if (esp_ota_get_last_invalid_partition() != nullptr) {
            return "rolled_back";
        }
        return "valid";
    }
}
