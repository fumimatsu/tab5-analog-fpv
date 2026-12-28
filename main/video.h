#pragma once

#include "meter.h"

/* The bus is 40 MS/s. Keep both box sums at 10 MS/s for the colour
 * carrier. A 1:2:1 low-pass produces Y and sync samples at 5 MS/s. */
enum {
    VIDEO_W = 256, VIDEO_H = 240, VIDEO_PIXELS = VIDEO_W * VIDEO_H,
    /* Publish every 1.536 ms. Keep 44.544 ms in the search window so
     * even a PAL field split at a publication boundary is available. */
    VIDEO_STRIDE = BLOCK_BYTES / 8, VIDEO_CHUNK = 16 * VIDEO_STRIDE,
    VIDEO_TOTAL = 464 * VIDEO_STRIDE, VIDEO_SEARCH = 11 * VIDEO_CHUNK,
    VIDEO_LINES = 288, VIDEO_YUV420 = VIDEO_PIXELS * 3 / 2
};

typedef struct {
    uint32_t even, odd, trials;
    uint8_t even_bits, odd_bits;
} pair_stats_t;

typedef struct {
    uint8_t previous, phase;
    pair_stats_t pairs;
} video_filter_t;

typedef struct {
    signal_t standard;
    unsigned h, broad, rows, missing, period_x100;
    unsigned tip, blank, peak, cut;
    unsigned burst10, coherence; /* 10x peak amplitude (10 MS/s codes), 0..100 % */
    bool color;
    uint32_t field_start; /* broad pulse train, in 5 MS/s samples */
    uint8_t low, high;
} video_measure_t;

typedef struct {
    uint32_t edges[1024], rows[VIDEO_LINES];
    uint32_t histogram[256];
} video_scratch_t;

/* Called from the receiver task. Input is one complete aligned DMA block.
 * The reader on core 0 never sees a partially filled window. */
void video_filter_block(video_filter_t *f, const uint8_t *raw, uint8_t *out, uint8_t *wide);
int video_pair_phase(const pair_stats_t *s);
/* P4 PPA 4:2:0 is packed UYY / VYY on alternate lines. Write neutral
 * chroma until a field with a coherent burst is available. */
static inline unsigned video_y(unsigned pixel) { return pixel / 2 * 3 + 1 + (pixel & 1u); }
static inline void video_pair(uint8_t *dst, uint8_t left, uint8_t right)
{
    dst[0] = 128;
    dst[1] = left;
    dst[2] = right;
}
void video_unpack(uint8_t *grey, const uint8_t *packed);

/* A circular history exposes a short, read-only overlap (one scanline)
 * at the end. Linear callers can just set size to their input length. */
typedef struct {
    const uint8_t *data;
    unsigned offset, size;
} video_view_t;

static inline const uint8_t *video_at(video_view_t w, unsigned i)
{
    i += w.offset;
    return w.data + (i < w.size ? i : i - w.size);
}

/* Reuse the previous valid levels. Reacquire with video_decode_view
 * on any rejection. Input and ring geometry must be word aligned. */
bool video_track_view(video_scratch_t *work, video_view_t samples, unsigned count,
                      uint8_t *packed, video_measure_t *stats);
bool video_decode_view(video_scratch_t *work, video_view_t samples, unsigned count,
                       uint8_t *packed, video_measure_t *stats);
bool video_decode(video_scratch_t *work, const uint8_t *samples, unsigned count,
                  uint8_t *packed, video_measure_t *stats);
