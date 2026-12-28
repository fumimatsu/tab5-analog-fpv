#pragma once

#include <stdint.h>

/* Assembly entry points for Tab5. All vector pointers are 16-byte aligned
 * except src in video_pie_load. Lengths are fixed by video.h. */
void video_pie_capture(const uint8_t *raw, uint8_t *grey, uint8_t *wide,
                       const uint8_t *constants);
/* Needs readable aligned vectors covering src[0..527]. The line guard
 * and mirrored history supply the extra head/tail bytes at a wrap. */
void video_pie_load(const uint8_t *src, int8_t *row, const uint8_t *flip);
/* 528 centred samples -> 512 centred luma values + 64 Q8 I/Q pairs. */
void video_pie_dsp(const int8_t *row, int8_t *y, int32_t *iq,
                   const int8_t taps[4][16], unsigned phase);
/* Non-overlapping buffers. bytes must be a positive multiple of 128. */
void video_pie_copy128(void *dst, const void *src, unsigned bytes);
