#include "chroma.h"

#include <math.h>

/* Rec. ITU-R BT.470, tables 1 and 2. The estimated carrier phase belongs
 * to the sample clock, not to the integer position of the horizontal edge.
 * Q32 turns/sample at 10 MS/s. Unsigned wrap is intentional. */
#define NTSC_STEP UINT32_C(1537403066)
#define PAL_STEP  UINT32_C(1904224753)
#define TAU 6.2831853071795864769f
#define QUARTER UINT32_C(0x40000000)
enum { BURST_N = 20, LAG = 8, HALF_WINDOW = 14, PAIRS = VIDEO_W/2 };

void chroma_init(chroma_work_t *w)
{
    for (unsigned i = 0; i < 1024; ++i)
        w->cosine[i] = (int16_t)lroundf(256.0f * cosf(TAU * i / 1024));
}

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
static int reference(chroma_work_t *w, const uint32_t *rows, video_view_t wide,
                     video_measure_t *s, uint32_t step, uint32_t *drift)
{
    bool pal = s->standard == SIGNAL_PAL;
    unsigned n = s->rows;
    float energy = 0, swing = 0;
    chroma_iq_t corr = {0};
    for (unsigned r = 0; r < n; ++r) {
        unsigned t = rows[r] * 2 + (pal ? 58 : 56);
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
    return (uint8_t)(c < 0 ? 0 : c > 255 ? 255 : c);
}

/* Symmetric 11-tap quadrature filters, Q8. Fit cos, sin, constant and
 * slope to the samples with a Hann weight, then force zero DC. The
 * centre of the filter is halfway between the two Y samples. */
static inline void mix_pair(const uint8_t *p, bool pal, int *cc, int *ss)
{
    int c1 = p[1]+p[-1], c2 = p[2]+p[-2], c3 = p[3]+p[-3];
    int c4 = p[4]+p[-4], c5 = p[5]+p[-5];
    int s1 = p[1]-p[-1], s2 = p[2]-p[-2], s3 = p[3]-p[-3];
    int s4 = p[4]-p[-4], s5 = p[5]-p[-5];
    if (pal) {
        *cc = 68*p[0] - 60*c1 + 39*c2 - 16*c3 + 2*c4 + c5;
        *ss = 37*s1 - 56*s2 + 50*s3 - 28*s4 + 7*s5;
    } else {
        *cc = 84*p[0] - 49*c1 - 13*c2 + 38*c3 - 19*c4 + c5;
        *ss = 62*s1 - 63*s2 + 19*s3 + 9*s4 - 6*s5;
    }
}

void chroma_apply(chroma_work_t *w, const uint32_t *rows, video_view_t wide,
                  uint8_t *image, video_measure_t *s)
{
    bool pal = s->standard == SIGNAL_PAL;
    uint32_t step = pal ? PAL_STEP : NTSC_STEP, drift;
    s->color = false;
    s->burst10 = s->coherence = 0;
    if (s->rows != (pal ? 288u : 240u) || s->blank <= s->tip) return;
    int sign = reference(w, rows, wide, s, step, &drift);
    if (!sign) return;
    s->color = true;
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
        /* The two scanlines of a 4:2:0 row share a chroma grid. Sample
         * alternating horizontal positions on each line, retaining both
         * phases and filtering across the other line before subsampling. */
        unsigned parity = y & 1u;
        unsigned t = 2 * (rows[r] + (pal ? 53 : 51)) + 1 + 4*parity;
        int vgain = pal ? ((r & 1) ? -sign : sign) * kv : kv;
        /* Avoid atan2 in the pixel loop. A weak local burst fades the
         * colour for those lines instead of amplifying a random phase. */
        float strength = sqrtf(power(z)) / (hi - lo);
        int fade = strength >= amp * 0.50f ? 256 : (int)(512.0f * strength / amp);
        int u_gain = (ku * fade) >> 8, v_gain = (vgain * fade) >> 8;
        int32_t fine = (int32_t)lroundf(atan2f(z.im,z.re) * (1048576.0f / TAU));
        uint32_t phase = t * step + r * drift + ((uint32_t)fine << 12);
        const uint8_t *p = video_at(wide, t-5) + 5;
        uint8_t *out = image + (y & ~1u) * PAIRS * 3;
        /* Keep only the even scanline. On the odd one, finish both
         * adjacent samples while the two odd neighbours are in registers.
         * Each sample is averaged with the interpolated opposite line. */
        int prev_u = 0, prev_v = 0;
        for (unsigned k = 0; k < PAIRS/2; ++k, p += 8, phase += 8u*step) {
            int c, d;
            mix_pair(p, pal, &c, &d);
            int sn = sine(w, phase), cs = cosine(w, phase);
            int u = ((c*sn + d*cs) >> 10) * u_gain;
            int v = ((c*cs - d*sn) >> 10) * v_gain;
            if (!parity) {
                w->u[k] = u;
                w->v[k] = v;
                continue;
            }
            if (!k) {
                prev_u = u;
                prev_v = v;
            }
            int a = w->u[k], b = w->v[k];
            out[6*k] = quantize(a + ((prev_u + u) >> 1));
            out[6*k+3] = quantize(u + ((a + w->u[k+1]) >> 1));
            out[6*k+3*PAIRS] = quantize(b + ((prev_v + v) >> 1));
            out[6*k+3*PAIRS+3] = quantize(v + ((b + w->v[k+1]) >> 1));
            prev_u = u;
            prev_v = v;
        }
        if (!parity) {
            w->u[PAIRS/2] = w->u[PAIRS/2-1];
            w->v[PAIRS/2] = w->v[PAIRS/2-1];
        }
    }
}
