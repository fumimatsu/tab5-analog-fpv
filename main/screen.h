#pragma once

#include "bench.h"

enum {
    DISPLAY_W = 640, DISPLAY_H = 480, PANEL_W = 720, PANEL_H = 1280,
    PREVIEW_X = 40, PREVIEW_Y = 161,
    LANDSCAPE_W = 960, LANDSCAPE_H = 720, BAR = (PANEL_H - LANDSCAPE_W) / 2
};
/* The top layer intercepts taps even at the previous STOP button position. */
void screen_landscape(bool full);
void screen_returned(void);
void screen_frame(const uint16_t *pixels);
void screen_build(void (*key_handler)(int));
void screen_refresh(const bench_t *b, bool powered);
