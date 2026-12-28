#pragma once

#include "video.h"

#ifdef ESP_PLATFORM
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#endif

typedef struct { float re, im; } chroma_iq_t;

typedef struct {
    uint32_t first, phase;
    int u_gain, v_gain;
} chroma_row_t;

/* One non-overlapping pair of scanlines per worker. The 10 MS/s input
 * is centred on 0 in SRAM. A 16-byte load can extend past the last tap. */
typedef struct {
    _Alignas(16) int8_t samples[VIDEO_W + 16], y[VIDEO_W];
    _Alignas(16) int32_t iq[VIDEO_W/4];
    int32_t u[VIDEO_W/8+1], v[VIDEO_W/8+1];
    _Alignas(16) uint8_t lines[VIDEO_W * 3];
} chroma_lane_t;

typedef struct {
    int16_t cosine[1024];
    chroma_iq_t burst[VIDEO_LINES];
    uint8_t tone[256];

    /* Prepared once, read-only for the duration of a colour job. */
    chroma_row_t row[VIDEO_H];
    video_view_t wide;
    uint8_t *image;
    bool pal;
#ifdef ESP_PLATFORM
    atomic_uint next;
    TaskHandle_t worker;
    SemaphoreHandle_t done;
    chroma_lane_t lane[2];
#else
    chroma_lane_t lane[1];
#endif
} chroma_work_t;

/* One zero-initialized, permanent workspace per stream. Reusable across
 * selections. The two workers join before any input slot is released. */
bool chroma_init(chroma_work_t *w);
/* row10 and wide have a common 10 MS/s origin. image is one 16-byte
 * aligned 512 x 240 PPA surface. Without burst lock, emit neutral Cb/Cr. */
void video_render_field(chroma_work_t *w, const uint32_t *row10, video_view_t wide,
                        uint8_t *image, video_measure_t *s);
