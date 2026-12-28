#pragma once

#include "bench.h"
#include "esp_err.h"
#include "lvgl.h"

/* Call setup and layout changes while holding the LVGL port lock. */
esp_err_t display_ppa_init(lv_display_t *display);
esp_err_t display_set_layout(video_layout_t layout);
void display_counters_reset(void);
uint32_t display_report_rates(unsigned run);
void display_log(unsigned run, video_layout_t layout);
void display_profile_decode(uint32_t us);

/* One writer at a time. Input is VIDEO_YUV420 bytes of packed UYY/VYY.
 * Only live jobs have timing data. Portrait stills use a separate buffer. */
esp_err_t display_render(const uint8_t *packed, uint16_t *portrait, const video_timing_t *timing);
esp_err_t display_wait_signal(void);
uint16_t *display_portrait_buffer(void);
