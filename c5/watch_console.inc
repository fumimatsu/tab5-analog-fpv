/* SPDX-License-Identifier: GPL-3.0-only
 * Modified 2026-12-28 for four-channel monitoring.
 * Tab5 extension of C5VRX by Twotoz and the C5VRX contributors.
 * Included by console.c. A packet must be complete within 250 ms. */
#include "watch_wire.h"

static bool watch_byte(uint8_t c)
{
    static char digits[13];
    static unsigned used;
    static int64_t until;
    if (c == ':') {
        used = 0;
        until = esp_timer_get_time() + 250000;
        return true;
    }
    if (!until || esp_timer_get_time() >= until) {
        until = 0;
        return false;
    }
    if (c == '\n') {
        int code = w4_decode(digits, used);
        until = 0;
        if (!code || !s_commands || xQueueSend(s_commands, &code, 0) != pdTRUE)
            puts("W4 refused REQUEST");
    } else if (used < sizeof(digits)) {
        digits[used++] = (char)c;
    } else {
        used = sizeof(digits)+1;
    }
    return true;
}
