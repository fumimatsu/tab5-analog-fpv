#pragma once

#include "bench.h"

/* Reset only with GDMA idle. The producer (core 1) runs independently
 * of the decoder, LVGL and the console (core 0). */
bool stream_init(void);
void stream_reset(void);
typedef enum { STREAM_PART, STREAM_READY, STREAM_FULL } stream_result_t;
stream_result_t stream_feed(const uint8_t *raw);
void stream_transfer(void); /* One writer, independent of the decoder. */
unsigned stream_depth(void); /* Advisory. Read by producer or serialized consumer. */
unsigned stream_peak(void);  /* Read only after the producer stops. */
bool stream_update(bench_t *b, uint32_t now);
const uint8_t *stream_source(void);  /* Packed PPA input, valid through next decode. */
const uint8_t *stream_image(void);   /* Unpack only on SNAP after stopping. */
const uint8_t *stream_wave(unsigned *count);
const uint8_t *stream_wave10(unsigned *count);
