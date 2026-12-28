#include "video.h"
#include "chroma.h"
#include "stream.h"
#include "check.h"
#include <stdio.h>
#include <string.h>
#ifdef C5_RASTER
#include "menu_ui.h"
#endif

static video_scratch_t work;
static chroma_work_t color;
static uint8_t raster[1750000 + BLOCK_BYTES], raw[BLOCK_BYTES], grey[VIDEO_TOTAL];
static uint8_t pixels[VIDEO_PIXELS];
static uint8_t wide[2 * VIDEO_TOTAL];
static uint8_t packed[VIDEO_YUV420];
static unsigned len, seed = 17;

static unsigned rng(void)
{
    seed = seed * 1664525u + 1013904223u;
    return seed >> 16;
}

static void samples(unsigned count, int level, int noise)
{
    CHECK(len + count <= sizeof(raster));
    while (count) {
        int v = level;
        if (noise) v += (int)(rng() % (2 * noise + 1)) - noise;
        if (v < 0) v = 0;
        if (v > 63) v = 63;
        raster[len++] = (uint8_t)v;
        raster[len++] = (uint8_t)v;
        count -= 2;
    }
}

static void build(bool pal, unsigned offset, unsigned span, unsigned noise, bool reverse)
{
    /* Independent, paired live source with realistic pedestal and noise.
     * Black offset / sync depth intentionally differ from the C5 menu. */
    unsigned h = pal ? 625 : 525, eq = pal ? 5 : 6;
    len = 0;
    for (unsigned i = 0; i < h;) {
        unsigned half = i < 3 * eq || i + 1 == h ? 1 : 2;
        unsigned finish = pal ? (i + half) * 1280u :
                          (((i + half) * 5720u + 4u) / 9u) * 2;
        unsigned sync = i < eq || (i >= 2 * eq && i < 3 * eq) ? 92 :
                        i < 2 * eq ? 1082 : 188;
        samples(sync, offset - span, noise);
        if (half == 2 && i >= 40) {
            samples(228, offset, noise);
            for (unsigned x = 0; x < 8; ++x) {
                unsigned bar = reverse ? 7 - x : x;
                int level = offset + (int)(bar * span / 3);
                samples(256, level, noise);
            }
        }
        samples(finish - len, offset, noise);
        i += half;
    }
    memcpy(raster + len, raster, BLOCK_BYTES);
}

static pair_stats_t filter(unsigned from)
{
    video_filter_t f = {0};
    for (unsigned k = 0; k < VIDEO_TOTAL; k += VIDEO_STRIDE) {
        for (unsigned i = 0; i < BLOCK_BYTES; ++i)
            raw[i] = raster[from+i] | (uint8_t)((i * 37u) & 0xc0);
        video_filter_block(&f, raw, grey+k, wide+2*k);
        from = (from + BLOCK_BYTES) % len;
    }
    return f.pairs;
}

/* Service each 1.536 ms publication, driving the clock from the actual
 * sample count. The consumer may select a different phase on each input. */
static void continuous_live(bool pal, unsigned from)
{
    unsigned phase = from & 1u;
    bench_t b = {.mode = VIEW_LIVE, .phase = MEASURE};
    monitor_stats_t *m = &b.monitor;
    /* Make adjacent fields unambiguously different. A renderer repeating
     * one field can pass an fps check but must fail this pixel check. */
    build(pal, 21, 12, 1, true);
    unsigned field = len;
    CHECK(2 * field + 2 * BLOCK_BYTES <= sizeof(raster));
    memcpy(raster + field + BLOCK_BYTES, raster, field);
    build(pal, 21, 12, 1, false);
    CHECK(len == field);
    memmove(raster + field, raster + field + BLOCK_BYTES, field);
    memcpy(raster + 2 * field, raster, BLOCK_BYTES);
    bool prior = false;
    CHECK(stream_init());
    stream_reset();
    enum { RUN = 3906, GAP = RUN + 94, RESUME = GAP + 200 };
    unsigned last = 0;
    memset(raw, 20, sizeof(raw));
    for (unsigned n = 0; n < RESUME + 91; ++n) {

        bool silent = n >= GAP && n < RESUME;
        for (unsigned i = 0; i < VIDEO_CHUNK; i += VIDEO_STRIDE) {
            stream_result_t result = stream_feed(silent ? raw : raster + from);
            CHECK(result == (i + VIDEO_STRIDE == VIDEO_CHUNK ? STREAM_READY : STREAM_PART));
            from = (from + BLOCK_BYTES) % (2 * field);
        }
        stream_transfer();
        /* Stall only the consumer for 61 ms, then catch up on a fresh field. */
        if (n >= RUN && n < RUN + 40) continue;
        unsigned now = 1 + (n+1) * (VIDEO_CHUNK / 5) / 1000;
        bool frame = stream_update(&b, now);
        if (frame) ++m->displayed;
        CHECK(!stream_update(&b, now));
        if (n < RUN) CHECK(!m->skipped && !m->missed);
        if (n == GAP - 1) CHECK(m->skipped >= 2 && m->missed >= 2 && m->locked);
        if (n == RESUME + 90) CHECK(m->locked && n - last < 15);
        if (frame && (n < RUN || n >= RESUME)) {
            if (last && n < RUN) {
                CHECK(pal ? n-last == 13 || n-last == 14 :
                            n-last == 10 || n-last == 11);
            }
            last = n;
            CHECK(m->locked && m->pair_phase == (int)phase);
            CHECK(m->signal.standard == (pal ? SIGNAL_PAL : SIGNAL_NTSC));
            const uint8_t *y = stream_image() + VIDEO_W * 112;
            bool reverse = y[16] > 210;
            CHECK(y[reverse ? VIDEO_W - 16 : 16] < 32);
            CHECK(y[reverse ? 16 : VIDEO_W - 16] > 210);
            if (n < RUN && m->displayed > 1) CHECK(reverse != prior);
            prior = reverse;
        }
        if (n == RUN - 1) {
            unsigned fields = RUN * VIDEO_CHUNK * 8u / len;
            CHECK(m->decoded >= fields - 2 && m->decoded <= fields);
            CHECK(!m->repeats && !m->lost);
            CHECK(pal ? m->fps10 >= 488 && m->fps10 <= 511 :
                        m->fps10 >= 590 && m->fps10 <= 609);
        }
        if (n == RESUME - 1) CHECK(!m->locked && m->lost == 1);
    }
    unsigned size;
    const uint8_t *held = stream_wave(&size);
    CHECK(held && size == VIDEO_TOTAL && m->lost == 1);
    unsigned count10;
    const uint8_t *hi = stream_wave10(&count10);
    CHECK(hi && count10 == 2*size);
    /* The very first filtered sample also uses a box before the capture. */
    for (unsigned i = 1; i < size; ++i)
        CHECK(held[i] == (hi[2*i-1] + 2*hi[2*i] + hi[2*i+1] + 2) / 4);
    stream_reset();
    unsigned after;
    CHECK(stream_wave(&after) == held && after == size);
    CHECK(stream_wave10(&after) == hi && after == count10);
}

static void staging_test(void)
{
    CHECK(stream_init());
    stream_reset();
    unsigned groups = 0;
    memset(raw, 22, sizeof(raw));
    while (groups < 64) {
        if (stream_feed(raw) == STREAM_FULL) break;
        CHECK(stream_depth() == groups);
        for (unsigned i = VIDEO_STRIDE; i < VIDEO_CHUNK; i += VIDEO_STRIDE) {
            stream_result_t got = stream_feed(raw);
            CHECK(got == (i + VIDEO_STRIDE == VIDEO_CHUNK ? STREAM_READY : STREAM_PART));
        }
        ++groups;
        CHECK(stream_depth() == groups);
    }
    CHECK(groups == 5 && stream_peak() == groups);
    stream_transfer();
    CHECK(stream_depth() == 0 && stream_peak() == groups);
    CHECK(stream_feed(raw) == STREAM_PART);
    stream_reset();
    CHECK(!stream_peak() && !stream_depth());
    bench_t b = {0};
    CHECK(!stream_update(&b, 1));
}

static void decode(bool pal, unsigned from, bool menu)
{
    video_measure_t m;
    pair_stats_t phase = filter(from);
    if (!menu) {
        if (video_pair_phase(&phase) != (int)(from & 1))
            fprintf(stderr, "pal=%d from=%u pairs=%u/%u of %u\n", pal, from, phase.even, phase.odd, phase.trials);
        CHECK(video_pair_phase(&phase) == (int)(from & 1));
        CHECK((from & 1 ? phase.odd : phase.even) == 0);
    }
    memset(pixels, 0xa5, sizeof(pixels));
    bool ok = video_sync(&work, grey, VIDEO_TOTAL, &m);
    if (ok) {
        video_render_field(&color, work.row10, (video_view_t){wide, 0, sizeof(wide)}, packed, &m);
        video_unpack(pixels, packed);
    }
    if (!ok || m.standard != (pal ? SIGNAL_PAL : SIGNAL_NTSC)) {
        fprintf(stderr, "pal=%d from=%u menu=%d h=%u broad=%u low=%u black=%u cut=%u rate=%u\n",
                pal, from, menu, m.h, m.broad, m.low, m.high, m.cut, m.period_x100);
    }
    CHECK(ok && m.standard == (pal ? SIGNAL_PAL : SIGNAL_NTSC));
    /* A saved waveform can start on any byte. The aligned word path
     * and byte-by-byte search must locate and render the same field. */
    static _Alignas(4) uint8_t shifted[VIDEO_TOTAL + 1];
    static uint8_t unaligned[VIDEO_YUV420];
    memcpy(shifted+1, grey, VIDEO_TOTAL);
    video_measure_t check;
    CHECK(video_sync(&work, shifted+1, VIDEO_TOTAL, &check));
    video_render_field(&color, work.row10, (video_view_t){wide, 0, sizeof(wide)}, unaligned, &check);
    CHECK(check.h == m.h && check.broad == m.broad && check.field_start == m.field_start);
    CHECK(memcmp(packed, unaligned, sizeof(unaligned)) == 0);
    CHECK(m.rows == (pal ? 288 : 240) && m.missing < 5);
    CHECK(m.blank > m.tip && m.peak > m.blank);
    if (menu) {
        /* A real menu image must not be a uniform black field. */
        unsigned bright = 0, dim = 0;
        for (unsigned i = 0; i < VIDEO_PIXELS; ++i) {
            bright += pixels[i] > 190;
            dim += pixels[i] < 10;
        }
        CHECK(bright > 500 && dim > 2500);
    } else {
        for (int bar = 0; bar < 8; ++bar) {
            unsigned sum = 0;
            for (unsigned y = 16; y < 220; ++y) {
                for (int x = 16; x < 48; ++x)
                    sum += pixels[y * VIDEO_W + 64 * bar + x];
            }
            int d = (int)(sum / (204 * 32)) - 255 * bar / 7;
            CHECK(d > -27 && d < 27);
        }
    }
}

#ifdef C5_RASTER
static menu_raster_t source;
static bool append(void *ctx, const uint8_t *data, unsigned n)
{
    (void)ctx;
    CHECK(len + n < sizeof(raster) - BLOCK_BYTES);
    memcpy(raster + len, data, n);
    len += n;
    return true;
}

/* Use the C5's actual cyclic half-line sequence, both field parities and
 * ring wrap. The 240p/288p menu is one half-line shorter per field. */
static void continuous_menu(bool pal, bool interlaced)
{
    bench_t b = {.mode = VIEW_DAC, .phase = MEASURE};
    unsigned from = len / 3;
    CHECK(stream_init());
    stream_reset();
    enum { REVOLUTIONS = 1563 };
    for (unsigned n = 0; n < REVOLUTIONS; ++n) {
        for (unsigned i = 0; i < VIDEO_CHUNK; i += VIDEO_STRIDE) {
            CHECK(stream_feed(raster + from) != STREAM_FULL);
            from = (from + BLOCK_BYTES) % len;
        }
        stream_transfer();
        if (stream_update(&b, 1 + (n+1) * (VIDEO_CHUNK / 5) / 1000)) {
            ++b.monitor.displayed;
            CHECK(b.monitor.signal.standard == (pal ? SIGNAL_PAL : SIGNAL_NTSC));
        }
    }
    unsigned fields = REVOLUTIONS * VIDEO_CHUNK * 8u * (interlaced ? 2u : 1u) / len;
    CHECK(b.monitor.displayed >= fields - 3 && b.monitor.displayed <= fields);
    CHECK(!b.monitor.missed && !b.monitor.repeats && !b.monitor.skipped && !b.monitor.lost);
}

/* FNV-1a fingerprints of a known, stationary C5 DAC menu. This
 * comparison concerns one matched field and never changes TEST on the
 * device, which compares every ramp and bar throughout a full minute. */
static uint32_t fingerprint(const uint8_t *bytes, size_t count)
{
    uint32_t h = UINT32_C(2166136261);
    for (size_t i = 0; i < count; ++i) h = (h ^ bytes[i]) * UINT32_C(16777619);
    return h;
}

static void menu(bool pal, bool interlaced)
{
    video_standard_t std = pal ? VIDEO_STD_PAL : VIDEO_STD_NTSC;
    menu_raster_init(&source, std, interlaced);
    menu_view_t v = {
        .exp_open = true, .exp_active = true, .exp_cursor = EXP_DAC, .clock_d10 = true,
        .cursor = MENU_EXPERIMENTAL, .cal_sub = -1, .channel = "E1", .freq_mhz = 5705,
        .band_name = "BOSCAM E", .band_letters = "RABEFL", .band_count = 6,
        .firmware = "5.0.633", .filter_mode = "AUTO", .filter_active = "NORMAL"
    };
    v.exp_values[EXP_CLOCK_D10] = 1;
    v.signal = 10; /* one signal bar, as in the bench capture */
    menu_ui_render(source.ui, &v);
    len = 0;
    CHECK(menu_raster_emit(&source, std, interlaced, append, NULL));
    memcpy(raster + len, raster, BLOCK_BYTES);
    for (unsigned j = 0; j < 17; ++j) decode(pal, (j * 88591u) % len, true);
    continuous_menu(pal, interlaced);
    if (interlaced) {
        if (!pal) {
            /* Offset in 40 MHz clocks from menu_raster_emit(), measured
             * from the unmodified WAVE10 captured on the Tab5. */
            decode(false, 235919u, true);
            CHECK(fingerprint(wide, sizeof(wide)) == UINT32_C(0x5a00460c));
            CHECK(fingerprint(packed, sizeof(packed)) == UINT32_C(0x70a76523));
            CHECK(fingerprint(pixels, sizeof(pixels)) == UINT32_C(0xe436cd1d));
        }
        FILE *f = fopen(pal ? "pal-field.gray" : "ntsc-field.gray", "wb");
        CHECK(f && fwrite(pixels, sizeof(pixels), 1, f) == 1);
        fclose(f);
    }
}
#endif

/* Historical WAVE files have only 5 MS/s. Preserve their 256x240
 * diagnostic export. WAVE10 is required for a full-resolution image. */
static int replay(const char *path, const char *destination)
{
    FILE *input = fopen(path, "rb");
    CHECK(input);
    unsigned n = (unsigned)fread(grey, 1, sizeof(grey), input);
    CHECK(fgetc(input) == EOF && !ferror(input));
    /* Include short captures from 0.3.1 and 0.4 as well as this version. */
    CHECK((n >= VIDEO_SEARCH && n <= VIDEO_TOTAL && n % VIDEO_CHUNK == 0) ||
          n == 347 * VIDEO_STRIDE || n == 336 * VIDEO_STRIDE);
    CHECK(!fclose(input));
    video_measure_t m;
    bool ok = video_sync(&work, grey, n, &m);
    enum { captures_w = VIDEO_W / 2 };
    if (ok && destination) {
        uint8_t lut[256];
        video_luma_lut(lut, &m);
        for (unsigned y = 0; y < VIDEO_H; ++y) {
            unsigned r = (y * m.rows + VIDEO_H/2) / VIDEO_H;
            unsigned start = (work.row10[r]+1)/2 + (m.standard == SIGNAL_PAL ? 53 : 51);
            for (unsigned i = 0; i < captures_w; ++i)
                pixels[y*captures_w+i] = lut[grey[start+i]];
        }
    }
    printf("samples=%u sync=%s h=%u v=%u rows=%u missing=%u line100=%u tip=%u blank=%u white=%u\n",
           n, pattern_name(m.standard), m.h, m.broad, m.rows, m.missing, m.period_x100,
           m.tip, m.blank, m.peak);
    if (!ok) return 2;
    if (destination) {
        FILE *out = fopen(destination, "wbx");
        unsigned bytes = captures_w * VIDEO_H;
        CHECK(out && fwrite(pixels, 1, bytes, out) == bytes);
        CHECK(!fclose(out));
    }
    return 0;
}

int main(int argc, char **argv)
{
    CHECK(argc <= 3);
    chroma_init(&color);
    CHECK(VIDEO_W == 512 && VIDEO_H == 240 && VIDEO_YUV420 == 184320);
    if (argc > 1) return replay(argv[1], argc > 2 ? argv[2] : NULL);
    CHECK(VIDEO_CHUNK * 8u == RING_BYTES);
    CHECK(VIDEO_TOTAL >= 2u * 5000000u / 50u);
    staging_test();
    for (unsigned pal = 0; pal < 2; ++pal) {
        continuous_live(pal != 0, 293 + pal);
        for (unsigned k = 0; k < 3; ++k) {
            build(pal != 0, 18 + k * 6, 13 - k * 2, k * 2, false);
            for (unsigned j = 0; j < 19; ++j)
                decode(pal != 0, (j * 48001u) % len, false);
        }
#ifdef C5_RASTER
        menu(pal != 0, true);
        menu(pal != 0, false);
#endif
    }
    video_measure_t m;
    memset(grey, 33, sizeof(grey));
    CHECK(!video_sync(&work, grey, VIDEO_TOTAL, &m));
    CHECK(!video_sync(&work, grey, VIDEO_TOTAL + 1, &m));
    pair_stats_t dc = {.trials = 1000};
    CHECK(video_pair_phase(&dc) == -1);
    for (unsigned i = 0; i < VIDEO_TOTAL; ++i)
        grey[i] = i % 320 < 24 ? 20 : 90;
    CHECK(!video_sync(&work, grey, VIDEO_TOTAL, &m));
    for (unsigned k = 0; k < 20; ++k) {
        for (unsigned i = 0; i < VIDEO_TOTAL; ++i) grey[i] = rng() & 255;
        CHECK(!video_sync(&work, grey, VIDEO_TOTAL, &m));
    }
    puts("OK - video sync, luma, paired ticks, DC, missing vertical and noise");
    return 0;
}
