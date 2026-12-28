#pragma once

#include "bench.h"
#include "esp_err.h"

esp_err_t ui_init(void);
void ui_refresh(const bench_t *state, bool powered);
esp_err_t ui_show_frame(const uint8_t *packed, const video_timing_t *timing);
video_layout_t ui_layout(void);
esp_err_t ui_set_layout(video_layout_t requested);
int ui_input(void);  /* L live, S test, X stop, f/p fit/panel, z toggle width */
