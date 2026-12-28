/* SPDX-License-Identifier: GPL-3.0-only
 * Modified 2026-12-28 for four-channel monitoring.
 * Tab5 extension of C5VRX by Twotoz and the C5VRX contributors.
 * Included by control.c. Use its RF ownership, gain and line detector.
 * One command runs at most one four-channel sweep. No autonomous loop. */
#include "watch_wire.h"
#include "driver/usb_serial_jtag.h"
#include <unistd.h>

_Static_assert(FPV_BAND_R == 0 && FPV_BAND_A == 1 && FPV_BAND_B == 2 &&
               FPV_BAND_E == 3 && FPV_BAND_F == 4 && FPV_BAND_L == 5 &&
               FPV_CHANNELS == W4_CHANNELS, "Tab5 frequency table");

static volatile bool s_watch_active;
static unsigned s_watch_replies, s_watch_waits, s_watch_tx_errors, s_watch_max_us;

static void watch_print(void)
{
    if (s_watch_replies)
        printf("WATCH4 replies=%u waits=%u tx_errors=%u max_tx_us=%u\n",
               s_watch_replies, s_watch_waits, s_watch_tx_errors, s_watch_max_us);
}

static bool watch_sample(uint8_t gain, w4_item_t *v)
{
    vTaskDelay(pdMS_TO_TICKS(12));
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (attempt) vTaskDelay(pdMS_TO_TICKS(3));
        if (!copy_control_window(s_window, CONTROL_BYTES)) continue;
        metrics_t m = measure_window(s_window, CONTROL_BYTES);
        if (!copy_recent_endpoints(s_scan_buf, SCAN_PAIRS)) continue;
        analog_video_t av = analog_video_detect(s_scan_buf, SCAN_PAIRS, c5vrx_phase8_gain_lut);
        v->level = strength(&m, gain);
        v->confidence = av.confidence <= 0 ? 0 : av.confidence > 100 ? 100 : av.confidence;
        v->offset = av.offset_khz;
        return true;
    }
    return false;
}

static void watch_reply(const w4_report_t *r)
{
    char reply[W4_REPLY];
    if (!w4_format(reply, r)) { puts("W4 refused RANGE"); return; }
    /* Keep the short reply in one VFS write. Do not wait indefinitely on
     * an unplugged host. VFS can reject a write if it missed a USB SOF. */
    int64_t start = esp_timer_get_time();
    size_t n = strlen(reply);
    reply[n++] = '\n';
    ++s_watch_replies;
    for (;;) {
        if (usb_serial_jtag_is_connected() && write(STDOUT_FILENO, reply, n) == (ssize_t)n) break;
        if (esp_timer_get_time() - start >= 20000) { ++s_watch_tx_errors; break; }
        ++s_watch_waits;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    unsigned us = (unsigned)(esp_timer_get_time() - start);
    if (us > s_watch_max_us) s_watch_max_us = us;
}

static void watch_command(unsigned word)
{
    w4_report_t r = {.seq = (word >> 24) & 31u};
    if (s_menu_active || menu_status_active() || menu_splash_active() ||
        calibration_in_startup() || s_scan_active || receiver_paused()) {
        puts("W4 refused BUSY");
        return;
    }
    unsigned id = word & 63u;
    if (!(word & W4_SWEEP)) {
        if (rf_set_channel(id) != ESP_OK || rf_channel_index() != id) {
            puts("W4 refused TUNE");
            return;
        }
        retuned(false);
        r.count = 1;
        r.item[0].id = id;
        r.item[0].mhz = rf_frequency_mhz();
        watch_reply(&r);
        return;
    }

    const size_t original = rf_channel_index();
    const uint8_t old_gain = s_current_gain;
    if (!receiver_pause("WATCH4")) { puts("W4 refused PAUSE"); return; }
    s_watch_active = s_scan_active = true;
    const uint8_t gain = 52;
    const char *error = NULL;
    r.count = W4_SLOTS;
    receiver_set_gain(gain);
    for (unsigned k = 0; k < W4_SLOTS; ++k) {
        id = (word >> (k*6)) & 63u;
        if (rf_set_channel(id) != ESP_OK || rf_channel_index() != id) {
            error = "W4 refused TUNE";
            break;
        }
        r.item[k].id = id;
        r.item[k].mhz = rf_frequency_mhz();
        if (!watch_sample(gain, &r.item[k])) {
            error = "W4 refused SAMPLE";
            break;
        }
    }
    if (rf_set_channel(original) != ESP_OK || rf_channel_index() != original)
        error = "W4 refused RESTORE";
    receiver_set_gain(old_gain);
    s_cfo_khz = 0;
    s_afc_locked = false;
    /* Allow SOF detection after the last RF change. The gain observer
     * rebinds and prints its own report immediately on resume. */
    vTaskDelay(pdMS_TO_TICKS(5));
    if (error) puts(error);
    else watch_reply(&r);
    vTaskDelay(pdMS_TO_TICKS(3));
    s_scan_active = false;
    receiver_resume();
    s_watch_active = false;
}
