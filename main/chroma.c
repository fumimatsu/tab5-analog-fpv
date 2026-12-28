#include "chroma.h"

#include <math.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "video_pie.h"
#endif

/* Rec. ITU-R BT.470, tables 1 and 2. The estimated carrier phase belongs
 * to the sample clock, not to the integer position of the horizontal edge.
 * Q32 turns/sample at 10 MS/s. Unsigned wrap is intentional. */
#define NTSC_STEP UINT32_C(1537403066)
#define PAL_STEP  UINT32_C(1904224753)
#define TAU 6.2831853071795864769f
#define QUARTER UINT32_C(0x40000000)
enum { BURST_N = 20, LAG = 8, HALF_WINDOW = 14, PAIRS = VIDEO_W/2 };

_Static_assert(VIDEO_W == 512 && VIDEO_H == 240, "PIE line geometry");
_Static_assert((VIDEO_W * 3) % 128 == 0, "aligned pair store");

static inline int cosine(const chroma_work_t *w, uint32_t phase)
{
    return w->cosine[phase >> 22];
}

static inline int sine(const chroma_work_t *w, uint32_t phase)
{
    return cosine(w, phase - QUARTER);
}

static inline chroma_iq_t rotate(const chroma_work_t *w, chroma_iq_t a, uint32_t phase)
{
    float c = cosine(w, phase) / 256.0f, s = sine(w, phase) / 256.0f;
    return (chroma_iq_t){a.re*c - a.im*s, a.re*s + a.im*c};
}

static inline float power(chroma_iq_t a) { return a.re*a.re + a.im*a.im; }

/* The complex coefficient of V*cos + U*sin is V - jU. NTSC burst is
 * -sin. PAL burst is (-sin +/- cos)/sqrt(2), alternating each line.
 * Use an even-lag correlator to track clock drift through both phases.
 * Require coherent power, not just energy on the back porch. */
static int reference(chroma_work_t *w, const uint32_t *row10, video_view_t wide,
                     video_measure_t *s, uint32_t step, uint32_t *drift)
{
    bool pal = s->standard == SIGNAL_PAL;
    unsigned n = s->rows;
    float energy = 0, swing = 0;
    chroma_iq_t corr = {0};
    for (unsigned r = 0; r < n; ++r) {
        unsigned t = row10[r] + (pal ? 58 : 56);
        uint32_t phase = t * step;
        int re = 0, im = 0, sum = 0;
        const uint8_t *porch = video_at(wide, t);
        for (unsigned j = 0; j < BURST_N; ++j) sum += porch[j];
        int dc = (sum + BURST_N / 2) / BURST_N;
        for (unsigned j = 0; j < BURST_N; ++j, phase += step) {
            int x = (int)porch[j] - dc;
            re += x * cosine(w, phase);
            im -= x * sine(w, phase);
        }
        const float k = 2.0f / (256.0f * BURST_N);
        chroma_iq_t z = {re*k, im*k};
        w->burst[r] = z;
        energy += power(z);
        if (r >= LAG) {
            chroma_iq_t a = w->burst[r-LAG];
            corr.re += a.re*z.re + a.im*z.im;
            corr.im += a.re*z.im - a.im*z.re;
        }
        if (pal && r) {
            chroma_iq_t a = w->burst[r-1];
            swing += (r & 1 ? 1 : -1) * (a.re*z.im - a.im*z.re);
        }
    }
    if (energy < n * 2.0f) return 0;
    *drift = (uint32_t)(int32_t)lroundf(atan2f(corr.im, corr.re) *
                                        (4294967296.0f / (TAU * LAG)));
    int sign = swing < 0 ? -1 : 1;
    for (unsigned r = 0; r < n; ++r) {
        chroma_iq_t z = w->burst[r];
        if (pal) {
            int v = r & 1 ? -sign : sign;
            z = (chroma_iq_t){(v*z.re + z.im)*0.70710678f, (v*z.im - z.re)*0.70710678f};
        } else {
            z = (chroma_iq_t){z.im, -z.re};
        }
        z = rotate(w, z, 0u - r * *drift);
        w->burst[r] = z;
    }
    /* Average coherent power over local spans, not the entire field.
     * A noisy oscillator can rotate several degrees across a field. */
    float signal = 0;
    for (unsigned r = 0; r < n; r += 24) {
        unsigned len = n - r < 24 ? n - r : 24;
        chroma_iq_t block = {0};
        for (unsigned j = 0; j < len; ++j) {
            block.re += w->burst[r+j].re;
            block.im += w->burst[r+j].im;
        }
        signal += power(block) / len;
    }
    float amp = sqrtf(signal / n), sync = (float)(s->blank - s->tip);
    s->burst10 = (unsigned)(amp * 10 + 0.5f);
    s->coherence = (unsigned)fminf(100.0f, 100.0f * signal / energy + 0.5f);
    if (amp < 2.5f || amp < 0.105f * sync || amp > 0.90f * sync ||
        s->coherence < 23 || power(corr) < energy*energy*0.01f ||
        (pal && fabsf(swing) < 0.1f * energy)) return 0;
    return sign;
}

static inline uint8_t quantize(int value)
{
    int c = ((value + (1 << 14)) >> 15) + 128;
    if ((unsigned)c <= 255) return (uint8_t)c;
    return c < 0 ? 0 : 255;
}

/* Each row in the coefficient bank occupies one 128-bit register.
 * The first FIR separates Y at the original 10 MS/s instants (Q6, unit
 * DC gain). Row 1 rounds before the shift. The quadrature filters use
 * an 11-point Hann fit to sine, cosine, DC and slope (Q8, zero DC).
 * In particular there is no separate low-resolution Y pass. */
#define ROUND_Q6 32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32
static _Alignas(16) const int8_t taps[2][4][16] = {
    {
        {-4, -2, 21, 34, 21, -2, -4}, {ROUND_Q6},
        {1, -19, 38, -13, -49, 84, -49, -13, 38, -19, 1},
        {6, -9, -19, 63, -62, 0, 62, -63, 19, 9, -6}
    }, {
        {0, -4, 17, 38, 17, -4, 0}, {ROUND_Q6},
        {1, 2, -16, 39, -60, 68, -60, 39, -16, 2, 1},
        {-7, 28, -50, 56, -37, 0, 37, -56, 50, -28, 7}
    }
};
#undef ROUND_Q6

static void filter_line(chroma_lane_t *q, const uint8_t *src, bool pal, unsigned phase)
{
#ifdef ESP_PLATFORM
    static _Alignas(16) const uint8_t flip[16] = {
        128,128,128,128,128,128,128,128,128,128,128,128,128,128,128,128
    };
    video_pie_load(src, q->samples, flip);
    video_pie_dsp(q->samples, q->y, q->iq, taps[pal], phase);
#else
    /* Portable reference. Read only the taps that can contribute so
     * tests can exercise unaligned slices right up to a ring boundary. */
    const int8_t (*f)[16] = taps[pal];
    for (unsigned i = 0; i < VIDEO_W + 10; ++i)
        q->samples[i] = (int8_t)((int)src[i] - 128);
    for (unsigned i = 0; i < VIDEO_W; ++i) {
        int y = f[1][0];
        for (unsigned j = 0; j < 7; ++j) y += q->samples[i+2+j] * f[0][j];
        y >>= 6;
        q->y[i] = (int8_t)(y < -128 ? -128 : y > 127 ? 127 : y);
    }
    for (unsigned i = 0; i < VIDEO_W/8; ++i) {
        int c = 0, d = 0;
        for (unsigned j = 0; j < 11; ++j) {
            int x = q->samples[8*i+phase+j];
            c += x * f[2][j];
            d += x * f[3][j];
        }
        q->iq[2*i] = c;
        q->iq[2*i+1] = d;
    }
#endif
}

/* Signed Y indices avoid a per-pixel offset. Leave U/V holes in the
 * two alternating PPA rows until the odd scanline has been processed. */
static inline void map_luma(const int8_t *restrict y, const uint8_t *restrict map,
                            uint8_t *restrict dest)
{
    for (unsigned i = 0; i < VIDEO_W; i += 8, dest += 12, y += 8) {
        dest[1] = map[y[0]];   dest[2] = map[y[1]];
        dest[4] = map[y[2]];   dest[5] = map[y[3]];
        dest[7] = map[y[4]];   dest[8] = map[y[5]];
        dest[10] = map[y[6]];  dest[11] = map[y[7]];
    }
}

/* A monochrome signal with no burst, including the C5 menu, needs no
 * chroma trap. Both output samples come from the wide input. */
static void monochrome(const uint32_t *row10, video_view_t wide,
                       const uint8_t *lut, uint8_t *image, const video_measure_t *s)
{
    unsigned offset = s->standard == SIGNAL_PAL ? 106 : 102;
    for (unsigned y = 0; y < VIDEO_H; ++y) {
        unsigned r = (y * s->rows + VIDEO_H/2) / VIDEO_H;
        const uint8_t *p = video_at(wide, row10[r] + offset);
        for (unsigned i = 0; i < PAIRS; ++i, p += 2, image += 3)
            video_pair(image, lut[p[0]], lut[p[1]]);
    }
}

/* The two lines in a PPA row pair measure alternating positions of
 * one 128-sample chroma grid. Mix at x=1,9,... and x=5,13,... . At each
 * position, average with the interpolated opposite line. Expand Cb/Cr
 * to the 256 horizontal positions required by 4:2:0 before submission. */
static void render_rows(chroma_work_t *w, chroma_lane_t *q, unsigned start, unsigned end)
{
    const uint32_t step = w->pal ? PAL_STEP : NTSC_STEP;
    uint8_t *image = w->image + start * PAIRS * 3;
    for (unsigned y = start; y < end; ++y) {
        const chroma_row_t *cfg = w->row + y;
        unsigned parity = y & 1;
        filter_line(q, video_at(w->wide, cfg->first - 5), w->pal, 1 + 4*parity);
        uint8_t *out = q->lines;
        map_luma(q->y, w->tone + 128, out + parity*PAIRS*3);

        uint32_t phase = cfg->phase;
        int prev_u = 0, prev_v = 0;
        unsigned last_u = 0, last_v = 0;
        for (unsigned k = 0; k < PAIRS/4; ++k, phase += 8u*step) {
            int c = q->iq[2*k], d = q->iq[2*k+1];
            int sn = sine(w, phase), cs = cosine(w, phase);
            int u = ((c*sn + d*cs) >> 10) * cfg->u_gain;
            int v = ((c*cs - d*sn) >> 10) * cfg->v_gain;
            if (!parity) {
                q->u[k] = u;
                q->v[k] = v;
                continue;
            }
            if (!k) {
                prev_u = u;
                prev_v = v;
            }
            int a = q->u[k], b = q->v[k];
            unsigned j = 12*k;
            unsigned au = quantize(a + ((prev_u + u) >> 1));
            unsigned bu = quantize(u + ((a + q->u[k+1]) >> 1));
            unsigned av = quantize(b + ((prev_v + v) >> 1));
            unsigned bv = quantize(v + ((b + q->v[k+1]) >> 1));
            out[j] = au;
            out[j+6] = bu;
            out[j+3] = (au + bu + 1) >> 1;
            out[j+3*PAIRS] = av;
            out[j+3*PAIRS+6] = bv;
            out[j+3*PAIRS+3] = (av + bv + 1) >> 1;
            if (k) {
                out[j-3] = (last_u + au + 1) >> 1;
                out[j+3*PAIRS-3] = (last_v + av + 1) >> 1;
            }
            last_u = bu;
            last_v = bv;
            prev_u = u;
            prev_v = v;
        }
        if (!parity) {
            q->u[PAIRS/4] = q->u[PAIRS/4-1];
            q->v[PAIRS/4] = q->v[PAIRS/4-1];
        } else {
            out[3*PAIRS-3] = last_u;
            out[6*PAIRS-3] = last_v;
#ifdef ESP_PLATFORM
            video_pie_copy128(image, out, sizeof(q->lines));
#else
            memcpy(image, out, sizeof(q->lines));
#endif
            image += sizeof(q->lines);
        }
    }
}

#ifdef ESP_PLATFORM
/* The receiver and staging workers preempt this helper on core 1.
 * Claim whole pairs dynamically so neither core waits on a fixed split.
 * The task notification and semaphore publish the read-only settings
 * and the final pixels. The ticket itself only allocates unique ranges. */
static void claim_rows(chroma_work_t *w, unsigned lane)
{
    enum { BATCH = 6 };
    _Static_assert(BATCH % 2 == 0 && VIDEO_H % BATCH == 0, "whole 4:2:0 pairs");
    for (;;) {
        unsigned y = atomic_fetch_add_explicit(&w->next, BATCH, memory_order_relaxed);
        if (y >= VIDEO_H) return;
        render_rows(w, &w->lane[lane], y, y + BATCH);
    }
}

static void color_worker(void *arg)
{
    chroma_work_t *w = arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        claim_rows(w, 1);
        xSemaphoreGive(w->done);
    }
}
#endif

bool chroma_init(chroma_work_t *w)
{
#ifdef ESP_PLATFORM
    if (!w->done) w->done = xSemaphoreCreateBinary();
    if (!w->done) return false;
    if (!w->worker &&
        xTaskCreatePinnedToCore(color_worker, "c5_color", 4096, w, 4, &w->worker, 1) != pdPASS)
        return false;
#endif
    for (unsigned i = 0; i < 1024; ++i)
        w->cosine[i] = (int16_t)lroundf(256.0f * cosf(TAU * i / 1024));
    return true;
}

void video_render_field(chroma_work_t *w, const uint32_t *row10, video_view_t wide,
                        uint8_t *image, video_measure_t *s)
{
    bool pal = s->standard == SIGNAL_PAL;
    uint32_t step = pal ? PAL_STEP : NTSC_STEP, drift;
    s->color = false;
    s->burst10 = s->coherence = 0;
    if (s->rows != (pal ? 288u : 240u) || s->blank <= s->tip) return;
    uint8_t *lut = w->tone;
    video_luma_lut(lut, s);
    int sign = reference(w, row10, wide, s, step, &drift);
    if (!sign) {
        monochrome(row10, wide, lut, image, s);
        return;
    }
    s->color = true;
    w->pal = pal;
    w->image = image;
    w->wide = wide;
    /* Burst peak = 20% (NTSC) or 3/14 (PAL) of full white. Normalise
     * U,V (BT.470) to full-range Cb,Cr (BT.601). Limit gain on weak RF. */
    float amp = fmaxf(s->burst10 * 0.1f, (s->blank - s->tip) * 0.19f);
    float gain = (pal ? 3.0f / 14.0f : 0.2f) * 255.0f * 256.0f / amp;
    int ku = (int)(gain * (0.564f / 0.493f) + 0.5f);
    int kv = (int)(gain * (0.713f / 0.877f) + 0.5f);
    unsigned lo = 0, hi = 0;
    chroma_iq_t z = {0};
    for (unsigned y = 0; y < VIDEO_H; ++y) {
        unsigned r = (y * s->rows + VIDEO_H/2) / VIDEO_H;
        while (hi < s->rows && hi <= r + HALF_WINDOW) {
            z.re += w->burst[hi].re;
            z.im += w->burst[hi++].im;
        }
        while (lo + HALF_WINDOW < r) {
            z.re -= w->burst[lo].re;
            z.im -= w->burst[lo++].im;
        }
        unsigned parity = y & 1u;
        unsigned first = row10[r] + (pal ? 106 : 102);
        unsigned t = first + 1 + 4*parity;
        int vgain = pal ? ((r & 1) ? -sign : sign) * kv : kv;
        /* Avoid atan2 in the pixel loop. A weak local burst fades the
         * colour for those lines instead of amplifying a random phase. */
        float strength = sqrtf(power(z)) / (hi - lo);
        int fade = strength >= amp * 0.50f ? 256 : (int)(512.0f * strength / amp);
        int u_gain = (ku * fade) >> 8, v_gain = (vgain * fade) >> 8;
        int32_t fine = (int32_t)lroundf(atan2f(z.im,z.re) * (1048576.0f / TAU));
        uint32_t phase = t * step + r * drift + ((uint32_t)fine << 12);
        w->row[y] = (chroma_row_t){first, phase, u_gain, v_gain};
    }
#ifdef ESP_PLATFORM
    atomic_store_explicit(&w->next, 0, memory_order_relaxed);
    xTaskNotifyGive(w->worker);
    claim_rows(w, 0);
    xSemaphoreTake(w->done, portMAX_DELAY);
#else
    render_rows(w, &w->lane[0], 0, VIDEO_H);
#endif
}
