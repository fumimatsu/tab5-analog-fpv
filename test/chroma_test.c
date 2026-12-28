#include "check.h"
#include "chroma.h"
#include "stream.h"
#include <math.h>
#include <string.h>

/* Independent encoder. Quantise to a real 6-bit bus with two clocks per
 * code, not a precomputed YUV image. Bars follow white/yellow/cyan/green/
 * magenta/red/blue/black. Use actual fractional line and carrier periods. */
static video_scratch_t work;
static chroma_work_t color;
static uint8_t y8[VIDEO_TOTAL], wide[VIDEO_TOTAL * 2], packed[VIDEO_YUV420];
static uint8_t bus[VIDEO_TOTAL * 8];
static unsigned seed = 7;
static const double tau = 6.283185307179586;

static int noise(int n)
{
    seed = seed * 1664525u + 1013904223u;
    return (int)((seed >> 12) % (2*n + 1)) - n;
}

static unsigned bars(bool pal, int ppm, int first, unsigned mode, int jitter)
{
    double fsc = (pal ? 4433618.75 : 315000000.0/88) * (1 + ppm * 1e-6);
    double half = pal ? 640.0 : 5720.0/9;
    unsigned eq = pal ? 5 : 6, h = pal ? 625 : 525;
    unsigned t = 0, k = 0;
    for (unsigned i = 0; i < h;) {
        unsigned step = i < 3*eq || i+1 == h ? 1 : 2;
        unsigned end = (unsigned)lround(half * (i + step));
        unsigned sync = i < eq || (i >= 2*eq && i < 3*eq) ? 46 : i < 2*eq ? 541 : 94;
        int sign = pal ? (k & 1 ? -first : first) : 1;
        double offset = 0.83 + first * 0.72;
        double skew = mode == 2 ? noise(314) / 100.0 : 0;
        for (unsigned start = t; t < end; ++t) {
            double phase = tau * fsc * t / 20000000.0 + offset;
            unsigned x = t - start;
            double v = x < sync ? -3.0/7.0 : 0;
            if (step == 2 && x >= (pal ? 111u : 105u) && x < 157 && mode) {
                v = (pal ? 3.0/14.0 : 0.2) * sin(phase + skew + (pal ? sign*tau*3/8 : tau/2));
            }
            if (step == 2 && i >= 40 && x >= 208 && x < 1232) {
                unsigned bar = (x-208)/128;
                double r = bar & 2 ? 0 : 0.75, g = bar & 4 ? 0 : 0.75, b = bar & 1 ? 0 : 0.75;
                double y = 0.299*r + 0.587*g + 0.114*b;
                v = y + 0.493*(b-y)*sin(phase) + sign*0.877*(r-y)*cos(phase);
            }
            int level = (int)lround(19 + 35*v) + noise(jitter);
            CHECK(level >= 0 && level < 64);
            bus[2*t] = bus[2*t+1] = (uint8_t)level;
        }
        if (step == 2) ++k;
        i += step;
    }
    unsigned end = t * 2;
    for (unsigned i = end; i < sizeof(bus); ++i) bus[i] = bus[i % end];
    video_filter_t filter = {0};
    for (unsigned i = 0; i < VIDEO_TOTAL; i += VIDEO_STRIDE)
        video_filter_block(&filter, bus + 8*i, y8+i, wide+2*i);
    CHECK(video_pair_phase(&filter.pairs) == 0);
    return end;
}
/* Position the end of the ring inside an active line, an edge, or the
 * burst. Only the same one-line overlap as the P4 transfer worker is valid. */
static void wrapped(unsigned split, const video_measure_t *ref)
{
    enum { N = VIDEO_TOTAL, GUARD = 384 };
    static uint8_t y[N+GUARD], uv[2*(N+GUARD)], got[VIDEO_YUV420];
    CHECK(split > 0 && split < N);
    unsigned offset = N-split;
    memcpy(y+offset,y8,split);
    memcpy(y,y8+split,offset);
    memcpy(y+N,y,GUARD);
    memcpy(uv+2*offset,wide,2*split);
    memcpy(uv,wide+2*split,2*offset);
    memcpy(uv+2*N,uv,2*GUARD);
    video_measure_t m;
    CHECK(video_decode_view(&work,(video_view_t){y,offset,N},N,got,&m));
    chroma_apply(&color,work.rows,(video_view_t){uv,2*offset,2*N},got,&m);
    CHECK(m.color == ref->color && m.burst10 == ref->burst10 && m.coherence == ref->coherence);
    CHECK(m.standard == ref->standard && m.field_start == ref->field_start);
    CHECK(!memcmp(got,packed,sizeof(got)));
    /* Pass identical levels to the sparse search to prove pulse and
     * colour equivalence for each wrap position. */
    m.tip = ref->low;
    m.blank = ref->high;
    CHECK(video_track_view(&work,(video_view_t){y,offset,N},N,got,&m));
    CHECK(m.h == ref->h && m.broad == ref->broad && m.field_start == ref->field_start);
    chroma_apply(&color,work.rows,(video_view_t){uv,2*offset,2*N},got,&m);
    CHECK(!memcmp(got,packed,sizeof(got)));
}

/* Drive AUTO from a sweep through the real 40 MS/s staging and decoder.
 * Stop the source in WIDE, then check that the receiver scans again. */
static void watch_stream(bool pal)
{
    uint8_t id[W4_SLOTS];
    watch_defaults(id);
    bench_t b;
    bench_begin(&b,0);
    b.mode = VIEW_LIVE;
    b.usb = true;
    watch_begin(&b.watch,id,KEY_WATCH);
    c5_message_t m = {.kind=C5_STATUS, .watch4=true, .clock_ok=true, .version=W4_VERSION};
    watch_name(id[1],m.channel);
    m.freq = watch_mhz(id[1]);
    CHECK(bench_tick(&b,0,NULL,NULL) == NO_ACTION);
    CHECK(bench_tick(&b,1800,NULL,NULL) == ASK_STATUS);
    CHECK(bench_tick(&b,1810,&m,NULL) == NO_ACTION && b.phase == WATCHING);
    CHECK(bench_tick(&b,1820,NULL,NULL) == SEND_WATCH);
    c5_message_t sweep = {.kind=C5_WATCH};
    sweep.report.count = W4_SLOTS;
    for (int i = 0; i < W4_SLOTS; ++i) {
        sweep.report.item[i] = (w4_item_t){.id=id[i], .mhz=(uint16_t)watch_mhz(id[i]),
            .level=i==1 ? 59 : 0, .confidence=i==1 ? 70 : 3};
    }
    for (int r = 0; r < 2; ++r) {
        sweep.report.seq = b.watch.seq;
        CHECK(bench_tick(&b,2200+400*r,&sweep,NULL) == SEND_WATCH);
        CHECK(b.watch.tuning == (r == 1));
    }
    CHECK(b.watch.target == 1);
    sweep.report.seq = b.watch.seq;
    sweep.report.count = 1;
    sweep.report.item[0] = sweep.report.item[1];
    CHECK(bench_tick(&b,2650,&sweep,NULL) == ASK_STATUS && b.watch.selected == 1);
    CHECK(bench_tick(&b,2670,&m,NULL) == NO_ACTION && b.phase == VIDEO_SOURCE);
    c5_message_t src = {.kind=C5_OUTPUT, .live=true};
    CHECK(bench_tick(&b,2680,&src,NULL) == NO_ACTION);
    CHECK(bench_tick(&b,2880,NULL,NULL) == ARM_RX && b.phase == MEASURE);
    CHECK(stream_init());
    stream_reset();
    unsigned cycle = bars(pal,18,1,1,1), pos = 0;
    const uint8_t silence[BLOCK_BYTES] = {0};
    monitor_stats_t *stats = &b.monitor;
    for (unsigned n = 1; n < 1200; ++n) {
        for (unsigned i = 0; i < VIDEO_CHUNK; i += VIDEO_STRIDE) {
            stream_result_t r = stream_feed(n > 700 ? silence : bus+pos);
            CHECK(r == (i+VIDEO_STRIDE == VIDEO_CHUNK ? STREAM_READY : STREAM_PART));
            pos = (pos + BLOCK_BYTES) % cycle;
        }
        stream_transfer();
        unsigned now = 2880 + n * (VIDEO_CHUNK / 5) / 1000;
        if (stream_update(&b,now)) {
            CHECK(stats->locked && stats->frame_color && stats->pair_phase == 0);
            CHECK(stats->signal.standard == (pal ? SIGNAL_PAL : SIGNAL_NTSC));
            ++stats->displayed;
            if (stats->displayed == 5) CHECK(bench_view(&b,'f') && b.layout == VIEW_FIT);
            if (stats->displayed == 15) CHECK(bench_view(&b,'z') && b.layout == VIEW_WIDE);
        }
        if (watch_release(&b.watch,now,stats->locked,stats->last_frame)) {
            CHECK(b.watch.seen && b.layout == VIEW_WIDE && stats->lost == 1);
            CHECK(stats->displayed >= (pal ? 50u : 60u) && stats->displayed == stats->colors);
            CHECK(now-stats->last_frame >= 420 && now-stats->last_frame <= 422);
            watch_resume(&b.watch,now);
            CHECK(watch_poll(&b.watch,now,NULL) == WATCH_SEND);
            CHECK(!b.watch.tuning && !b.watch.seen && b.watch.selected < 0);
            return;
        }
    }
    CHECK(0 && "did not return to scanning");
}

static void verify(bool pal, int ppm, int first, unsigned mode, int jitter)
{
    bars(pal, ppm, first, mode, jitter);
    video_measure_t m;
    CHECK(video_decode(&work, y8, VIDEO_TOTAL, packed, &m));
    CHECK(m.standard == (pal ? SIGNAL_PAL : SIGNAL_NTSC));
    chroma_apply(&color, work.rows, (video_view_t){wide, 0, sizeof(wide)}, packed, &m);
    printf("%s ppm=%d swing=%d mode=%u noise=%d locked=%u burst10=%u coherence=%u\n",
           pal ? "PAL" : "NTSC", ppm, first, mode, jitter, m.color, m.burst10, m.coherence);
    CHECK(m.color == (mode == 1));
    const unsigned edge = work.rows[m.rows/2];
    wrapped(edge & ~3u,&m);
    wrapped((edge+30u) & ~3u,&m);
    wrapped((edge+201u) & ~3u,&m);
    wrapped(VIDEO_CHUNK,&m);
    if (!m.color) {
        for (unsigned i = 0; i < VIDEO_YUV420; i += 3) CHECK(packed[i] == 128);
        return;
    }
    for (unsigned bar = 0; bar < 8; ++bar) {
        int sum_u = 0, sum_v = 0, count = 0;
        for (unsigned y = 16; y < 220; y += 2)
            for (unsigned x = 10; x < 22; x += 2) {
                unsigned pos = (y*VIDEO_W + 32*bar + x)/2*3;
                sum_u += packed[pos] - 128;
                sum_v += packed[pos+VIDEO_W*3/2] - 128;
                ++count;
            }
        /* Independent full-range BT.601 values for 75% RGB bars. */
        static const int cb[] = {0, -96, 32, -63, 63, -32, 96, 0};
        static const int cr[] = {0, 16, -96, -80, 80, 96, -16, 0};
        int u = sum_u/count, v = sum_v/count;
        int tol = jitter ? 15 : 8;
        if (abs(u-cb[bar]) > tol || abs(v-cr[bar]) > tol)
            fprintf(stderr,"bar %u: Cb %d Cr %d, want %d %d\n", bar, u, v, cb[bar], cr[bar]);
        CHECK(abs(u-cb[bar]) <= tol && abs(v-cr[bar]) <= tol);
    }
}

/* WAVE10 includes both four-tick sums. Recreate the exact 5 MS/s path,
 * except the one sample whose preceding box is outside the capture. */
static int replay(const char *path, const char *out)
{
    FILE *in = fopen(path, "rb");
    CHECK(in);
    unsigned n = (unsigned)fread(wide,1,sizeof(wide),in);
    CHECK(n >= 2*VIDEO_SEARCH && n % (2*VIDEO_CHUNK) == 0);
    CHECK(fgetc(in) == EOF && !ferror(in) && !fclose(in));
    for (unsigned i = 0; i < n; i += 2)
        y8[i/2] = (uint8_t)(((i ? wide[i-1] : wide[0]) + 2*wide[i] + wide[i+1] + 2) >> 2);
    video_measure_t m;
    if (!video_decode(&work, y8, n/2, packed, &m)) return 2;
    chroma_apply(&color, work.rows, (video_view_t){wide, 0, n}, packed, &m);
    printf("standard=%s tip=%u blank=%u white=%u color=%d burst10=%u coherence=%u\n",
           m.standard == SIGNAL_PAL ? "PAL" : "NTSC", m.tip, m.blank, m.peak,
           m.color, m.burst10, m.coherence);
    if (out) {
        FILE *f = fopen(out, "wbx");
        CHECK(f && fwrite(packed, 1, sizeof(packed), f) == sizeof(packed) && !fclose(f));
    }
    return 0;
}

int main(int argc, char **argv)
{
    CHECK(argc <= 3);
    chroma_init(&color);
    if (argc > 1) return replay(argv[1], argc == 3 ? argv[2] : NULL);
    for (int pal = 0; pal <= 1; ++pal) {
        verify(pal,0,1,1,0);
        verify(pal,18,-1,1,2);
        verify(pal,-35,1,1,2);
        verify(pal,0,-1,0,0);
        verify(pal,-22,1,0,2);
        verify(pal,0,1,2,1);
        watch_stream(pal);
    }
    return 0;
}
