#pragma once

#include <stdbool.h>
#include <stdint.h>

/* A single controller report can be a transient contact. Validate one
 * stationary finger across independent reads before LVGL sees a press.
 * A jump cancels the gesture until lift, it must not click another key. */
typedef struct {
    int x, y;
    uint32_t start;
    unsigned count;
    bool active, blocked;
} touch_guard_t;

typedef enum { TOUCH_IDLE, TOUCH_DOWN, TOUCH_CANCEL } touch_result_t;

static inline touch_result_t touch_sample(touch_guard_t *g, uint32_t now, bool down,
                                          int x, int y, int width, int height)
{
    if (!down) {
        *g = (touch_guard_t){0};
        return TOUCH_IDLE;
    }
    if (g->blocked) return TOUCH_IDLE;
    if (!g->count) {
        g->start = now;
        g->x = x;
        g->y = y;
    }
    if (x < 0 || y < 0 || x >= width || y >= height ||
        x < g->x - 22 || x > g->x + 22 || y < g->y - 22 || y > g->y + 22) {
        g->blocked = true;
        return g->active ? TOUCH_CANCEL : TOUCH_IDLE;
    }
    if (g->count < 3) ++g->count;
    if (g->count == 3 && (uint32_t)(now - g->start) >= 30) g->active = true;
    return g->active ? TOUCH_DOWN : TOUCH_IDLE;
}
