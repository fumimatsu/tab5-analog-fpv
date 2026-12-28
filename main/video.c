#include "video.h"

#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define IRAM_ATTR
#endif

_Static_assert(BLOCK_BYTES % 16 == 0, "Filter requires whole taps");

static inline uint32_t lanes(const uint8_t *p)
{
    uint32_t v;
#ifdef ESP_PLATFORM
    p = __builtin_assume_aligned(p, 4);
#endif
    memcpy(&v, p, 4);
    return v & UINT32_C(0x3f3f3f3f);
}

static inline uint32_t box4(uint32_t v)
{
    /* Each byte is <=63. The top byte is the sum, without a carry. */
#ifdef ESP_PLATFORM
    /* GCC 14 expands the constant multiply to four dependent shifts/adds
     * per word at -O2. The P4 has a 32-bit low-product instruction. */
    uint32_t product;
    __asm__("mul %0,%1,%2" : "=r"(product) : "r"(v), "r"(UINT32_C(0x01010101)));
    return product >> 24;
#else
    return (v * UINT32_C(0x01010101)) >> 24;
#endif
}

void IRAM_ATTR video_filter_block(video_filter_t *f, const uint8_t *raw, uint8_t *out, uint8_t *wide)
{
    /* Linear filtering does not need a guessed pair offset. The previous
     * box carries over across both DMA and display-window boundaries. */
    unsigned prev = f->previous;
#ifdef ESP_PLATFORM
    out = __builtin_assume_aligned(out, 2);
    wide = __builtin_assume_aligned(wide, 4);
#endif
    /* Store whole words to shared SRAM. Individual byte stores become
     * expensive while PPA and the display are also fetching pixels. */
    for (unsigned i = 0; i < BLOCK_BYTES; i += 16) {
        unsigned a = box4(lanes(raw + i)), b = box4(lanes(raw + i + 4));
        unsigned c = box4(lanes(raw + i + 8)), d = box4(lanes(raw + i + 12));
        uint32_t w = a | (b << 8) | (c << 16) | (d << 24);
        uint16_t y = (uint16_t)(((prev + 2*a + b + 2) >> 2) | (((b + 2*c + d + 2) >> 2) << 8));
        memcpy(wide, &w, 4);
        memcpy(out, &y, 2);
        wide += 4;
        out += 2;
        prev = d;
    }
    f->previous = (uint8_t)prev;
    /* Move the probe by two ticks per block: a fixed 32-tick stride
     * aliases the transitions of a PAL source and a static bar pattern. */
    enum { PROBE_STEP = 94 }; /* about 6,800 comparisons per NTSC field */
    uint32_t e = 0, o = 0, em = 0, om = 0, trials = 0;
    for (unsigned i = f->phase; i + 2 < BLOCK_BYTES; i += PROBE_STEP) {
        unsigned a = (raw[i] ^ raw[i+1]) & 63, b = (raw[i+1] ^ raw[i+2]) & 63;
        e += a != 0;
        o += b != 0;
        em |= a;
        om |= b;
        ++trials;
    }
    f->phase = f->phase == PROBE_STEP - 2 ? 0 : f->phase + 2;
    f->pairs.even += e;
    f->pairs.odd += o;
    f->pairs.trials += trials;
    f->pairs.even_bits |= em;
    f->pairs.odd_bits |= om;
}

int video_pair_phase(const pair_stats_t *s)
{
    /* A DC bus gives zero errors in both phases, and cannot establish lock. */
    if (!s->trials || (s->even | s->odd) == 0) return -1;
    uint32_t best = s->even < s->odd ? s->even : s->odd;
    uint32_t worst = s->even > s->odd ? s->even : s->odd;
    if (worst < s->trials / 512 + 1 || best > s->trials / 50 || best * 4 >= worst)
        return -1;
    return s->odd < s->even;
}

static unsigned percentile(const uint32_t *hist, unsigned rank)
{
    for (unsigned k = 0; k < 255; ++k) {
        if (hist[k] > rank) return k;
        rank -= hist[k];
    }
    return 255;
}

static int absolute(int x) { return x < 0 ? -x : x; }

/* Estimate the falling edge at 5 MS/s near a low pulse detected at 1.25
 * MS/s. Compare three ticks on either side to reject individual FM clicks. */
static unsigned refine(video_view_t v, unsigned at)
{
    const uint8_t *p = video_at(v, at-7);
    int best = -1024;
    unsigned edge = at;
    for (unsigned t = at - 4; t <= at + 5; ++t, ++p) {
        int d = p[0] + p[1] + p[2] - p[3] - p[4] - p[5];
        if (d > best) {
            best = d;
            edge = t;
        }
    }
    return edge;
}

/* Estimate the actual line rate using an unbroken run of normal H pulses
 * after the broad vertical pulses. Avoid depending on an RF status string. */
static unsigned line_rate(const uint32_t *edge, unsigned n, unsigned *anchor)
{
    unsigned longest = 0, run = 1, best = 0;
    for (unsigned i = 1; i < n; ++i) {
        int gap = (int)(edge[i] - edge[i-1]);
        run = gap >= 308 && gap <= 329 ? run + 1 : 1;
        if (run > longest) {
            longest = run;
            best = i;
        }
    }
    if (longest < 18) return 0;
    *anchor = edge[best + 1 - longest];
    return ((edge[best] - *anchor) * 100 + (longest-1)/2) / (longest - 1);
}

/* Reacquire on every complete field. A missing H can be interpolated from
 * its neighbours; long holes or a false grid must never yield a picture. */
static bool locate_rows(video_scratch_t *w, video_view_t v, unsigned n,
                        unsigned start, video_measure_t *s)
{
    unsigned base = 0;
    while (base < s->h && w->edges[base] < start + 1700) ++base;
    unsigned end = base;
    while (end < s->h && w->edges[end] < start + 81400) ++end;
    unsigned anchor = 0;
    unsigned rate = line_rate(w->edges + base, end - base, &anchor);
    if (rate < 31660 || rate > 32100) return false;
    bool pal = rate >= 31900;
    const unsigned rows = pal ? 288 : 240;
    int target = (int)start + (pal ? 23 : 17) * (int)rate / 100;
    /* Anchor to the nearest actual line, not the half-line phase of V. */
    int line = (int)anchor * 100;
    while (line - target * 100 > (int)rate / 2) line -= (int)rate;
    while (target * 100 - line > (int)rate / 2) line += (int)rate;
    unsigned tip = 0, blank = 0, missing = 0, holes = 0;
    for (unsigned y = 0; y < rows; ++y) {
        int x = (line + 50) / 100;
        if (x < 16 || (unsigned)x + 326 >= n) return false;
        while (base < s->h && (int)w->edges[base] < x - 10) ++base;
        if (base < s->h && absolute((int)w->edges[base] - x) <= 10) {
            int measured = (int)w->edges[base++];
            int residual = measured * 100 - line;
            /* Ignore sub-tick noise but follow horizontal camera jitter. */
            line += absolute(residual) > 210 ? residual : residual / 3;
            x = (line + 50) / 100;
            holes = 0;
        } else {
            if (++holes > 6 || ++missing > rows / 10) return false;
        }
        w->rows[y] = (unsigned)x;
        const uint8_t *p = video_at(v, (unsigned)x);
        for (unsigned j = 0; j < 14; ++j) {
            tip += p[5 + j];
            blank += p[28 + j];
        }
        line += (int)rate;
    }
    unsigned samples = rows * 14;
    tip = (tip + samples/2) / samples;
    blank = (blank + samples/2) / samples;
    if (blank < tip + 5 || blank >= 249) return false;
    s->standard = pal ? SIGNAL_PAL : SIGNAL_NTSC;
    s->field_start = start;
    s->rows = rows;
    s->missing = missing;
    s->period_x100 = rate;
    s->tip = tip;
    s->blank = blank;
    return true;
}

static void extract(video_scratch_t *w, video_view_t v, uint8_t *image,
                    video_measure_t *s)
{
    /* Clamp to the measured back porch. With nominal video, the active
     * range is about 7/3 of the sync amplitude. Use a table per field. */
    unsigned spread = s->blank - s->tip;
    unsigned white = s->blank + (spread * 7 + 1) / 3;
    if (white > 252) white = 252;
    s->peak = white;
    uint8_t lut[256];
    for (unsigned i = 0; i < 256; ++i) {
        if (i <= s->blank) lut[i] = 0;
        else if (i >= white) lut[i] = 255;
        else lut[i] = (uint8_t)(((i - s->blank) * 255 + (white-s->blank)/2) / (white-s->blank));
    }
    for (unsigned y = 0; y < VIDEO_H; ++y) {
        unsigned row = (y * s->rows + VIDEO_H / 2) / VIDEO_H;
        const uint8_t *p = video_at(v, w->rows[row]) + (s->standard == SIGNAL_PAL ? 53 : 51);
        for (unsigned i = 0; i < VIDEO_W; i += 2, image += 3)
            video_pair(image, lut[p[i]], lut[p[i+1]]);
    }
}

void video_unpack(uint8_t *grey, const uint8_t *packed)
{
    for (unsigned i = 0; i < VIDEO_PIXELS; ++i) grey[i] = packed[video_y(i)];
}

/* The shortest accepted pulse spans four positions on the 1.25 MHz
 * grid. Probe every fourth position and resolve both edges with the
 * exact eight-sample mean, without keeping a 55,680-byte copy. */
static inline bool below(video_view_t v, unsigned i, unsigned limit, bool aligned)
{
    const uint8_t *p = video_at(v, 4*i - 4);
    if (!aligned) {
        unsigned sum = 0;
        for (unsigned j = 0; j < 8; ++j) sum += p[j];
        return sum < limit;
    }
#ifdef ESP_PLATFORM
    p = __builtin_assume_aligned(p, 4);
#endif
    uint32_t a,b;
    memcpy(&a,p,4);
    memcpy(&b,p+4,4);
    const uint32_t mask = UINT32_C(0x00ff00ff);
    uint32_t lanes = (a & mask) + (b & mask) + ((a >> 8) & mask) + ((b >> 8) & mask);
    return ((lanes & 65535u) + (lanes >> 16)) < limit;
}

static inline bool pulses(video_scratch_t *w, video_view_t v, unsigned count,
                          uint8_t *pixels, video_measure_t *s, bool aligned)
{
    unsigned n = count/4, cut = s->cut, limit = cut*8 - 4;
    unsigned vs[5], nv = 0, last = 0, train = 0;
    for (unsigned i = 2; i < n;) {
        if (!below(v,i,limit,aligned)) { i += 4; continue; }
        unsigned at = i++;
        while (at > 2 && below(v,at-1,limit,aligned)) --at;
        while (i < n && below(v,i,limit,aligned)) ++i;
        unsigned width = i - at;
        if (width >= 4 && width <= 9) {
            if (s->h == sizeof(w->edges)/sizeof(w->edges[0])) return false;
            w->edges[s->h++] = refine(v, at * 4);
        } else if (width >= 22 && width <= 39) {
            ++s->broad;
            train = at - last >= 34 && at - last <= 46 ? train + 1 : 1;
            last = at;
            if (train == 3 && at >= 80 && nv < sizeof(vs)/sizeof(vs[0]))
                vs[nv++] = (at - 80) * 4;
        }
    }
    if (s->h < 216) return false;
    while (nv) {
        if (locate_rows(w, v, count, vs[--nv], s)) {
            extract(w, v, pixels, s);
            return true;
        }
    }
    return false;
}

bool video_track_view(video_scratch_t *w, video_view_t v, unsigned count,
                      uint8_t *pixels, video_measure_t *s)
{
    if (v.offset >= v.size || count > v.size || count > VIDEO_TOTAL || count < 82000 ||
        (((uintptr_t)v.data | v.offset | v.size) & 3u) || s->blank < s->tip + 5)
        return false;
    uint8_t lo = s->tip, hi = s->blank;
    *s = (video_measure_t){.low = lo, .high = hi, .cut = (uint8_t)((lo+hi)/2)};
    return pulses(w, v, count, pixels, s, true);
}

bool video_decode_view(video_scratch_t *w, video_view_t v, unsigned count,
                       uint8_t *pixels, video_measure_t *s)
{
    *s = (video_measure_t){0};
    if (v.offset >= v.size || count > v.size || count > VIDEO_TOTAL || count < 82000) return false;
    const unsigned n = count / 4;
    memset(w->histogram, 0, sizeof(w->histogram));
    unsigned prev = 0;
    for (unsigned i = 0; i < n; ++i) {
        const uint8_t *p = video_at(v, i * 4);
        unsigned sum = p[0] + p[1] + p[2] + p[3];
        unsigned value = (sum + prev + 4) >> 3;
        ++w->histogram[value];
        prev = sum;
    }
    unsigned low = percentile(w->histogram, n * 3 / 100);
    unsigned black = percentile(w->histogram, n * 15 / 100);
    s->low = (uint8_t)low;
    s->high = (uint8_t)black;
    if (black <= low + 4) return false;
    s->cut = (uint8_t)((low + black) / 2);
    if (!(((uintptr_t)v.data | v.offset | v.size) & 3u))
        return pulses(w, v, count, pixels, s, true);
    return pulses(w, v, count, pixels, s, false);
}

bool video_decode(video_scratch_t *w, const uint8_t *v, unsigned count,
                  uint8_t *pixels, video_measure_t *s)
{
    return video_decode_view(w, (video_view_t){v, 0, count}, count, pixels, s);
}
