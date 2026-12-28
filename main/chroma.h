#pragma once

#include "video.h"

/* One decoder per stream. Keep the field workspace off the task stack. */
typedef struct { float re, im; } chroma_iq_t;
typedef struct {
    int16_t cosine[1024];
    chroma_iq_t burst[VIDEO_LINES];
    int32_t u[VIDEO_W/4+1], v[VIDEO_W/4+1];
} chroma_work_t;

void chroma_init(chroma_work_t *w);
/* rows are the accepted horizontal sync positions in the 5 MS/s window.
 * wide is the corresponding 10 MS/s window with exactly the same origin.
 * No writes to the neutral YUV image unless burst lock succeeds. */
void chroma_apply(chroma_work_t *w, const uint32_t *rows, video_view_t wide,
                  uint8_t *image, video_measure_t *s);
