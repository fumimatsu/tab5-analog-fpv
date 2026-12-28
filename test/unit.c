#include "bench.h"
#include "check.h"
#include <string.h>

#define HEADER "C5VRX5 version=5.0.613 demod=P64 lane=ultrafine\r\n"
#define CONTROL "CONTROL channel=R1 freq=5658 standard=AUTO menu=0 demod=P64 busy=0\n"
#define CLOCK "SAMPLE_CLOCK enabled=1 requested=1 gpio=10 hz=40000000 dac_bit2_gpio=7 reboot=0\r\n"

static int feed(c5_parser_t *p, const char *text, c5_message_t *out)
{
    int count = 0;
    while (*text) count += c5_feed(p, (uint8_t)*text++, out);
    return count;
}

static c5_message_t verified(void)
{
    c5_parser_t parser = {0};
    c5_message_t result = {0};
    CHECK(feed(&parser, HEADER CONTROL CLOCK, &result) == 1);
    CHECK(result.kind == C5_STATUS && result.clock_ok && !result.menu && !result.busy);
    return result;
}

static void protocol(void)
{
    c5_parser_t p = {0};
    c5_message_t m = {0};
    CHECK(feed(&p, "SAMPLE_CLOCK enabled=1 gpio=10 hz=40000000 dac_bit2_gpio=7\n", &m) == 0);
    CHECK(feed(&p, CONTROL CLOCK, &m) == 0);
    CHECK(feed(&p, HEADER "CONTROL channel=R1 menu=1 busy=0\r\n", &m) == 0);
    for (int i = 0; i < 1024; i++) CHECK(!c5_feed(&p, 'n', &m));
    CHECK(feed(&p, "\r\n" CLOCK, &m) == 1 && m.menu && m.clock_ok);
    CHECK(feed(&p, HEADER CONTROL "SAMPLE_CLOCK enabled=1 requested=1 gpio=10 "
                "hz=400000000 dac_bit2_gpio=7 reboot=0\n", &m) == 1 && !m.clock_ok);
    CHECK(!feed(&p, HEADER CONTROL "SAMPLE_CLOCK enabled=1 requested=1 gpio=10 "
                "hz=40000000 hz=40000000 dac_bit2_gpio=7 reboot=0\n", &m));
    CHECK(feed(&p, HEADER CONTROL "SAMPLE_CLOCK enabled=0 requested=1 gpio=-1 "
                "hz=0 dac_bit2_gpio=11 reboot=1\n", &m) == 1 && m.reboot && !m.clock_ok);
    CHECK(!feed(&p, "DACTEST meter steps: ignore this line D4=15\n", &m));
    CHECK(feed(&p, "DACTEST step=D6 code=4 expect_mv=100\n", &m) == 1 && m.kind == C5_INVALID);
    CHECK(feed(&p, "DACTEST step=D3 code=40 expect_mv=100\n", &m) == 1 && m.kind == C5_INVALID);
    CHECK(feed(&p, "DACTEST step=D3 code=4 expect_mv=100\n", &m) == 1 && c5_matches(&m, 2));
    CHECK(feed(&p, "COMMAND Z refused=busy (calibration)\n", &m) == 1 && m.kind == C5_REFUSED);
    CHECK(feed(&p, "RX_LEVEL carrier_dbm=-64.3 input_dbm=-64.2 noise_dbm=-91.9 above_noise=1 "
               "exact=1 gains=60-61 probes=14630 clipped_pm=9 (at the chip pin)\r\n", &m) == 1);
    CHECK(m.kind == C5_LEVEL && m.above_noise && !strcmp(m.carrier, "-64.3") &&
          !strcmp(m.noise, "-91.9") && !strcmp(m.gain, "60-61") && m.clipping == 9);
    CHECK(!feed(&p, "RX_LEVEL unknown probes=0 clipped_pm=0\n", &m));
    CHECK(!feed(&p, "RX_LEVEL carrier_dbm=0 noise_dbm=0 above_noise=2 gains=0 clipped_pm=1\n", &m));
    puts("OK - fragmented status, long telemetry, RF levels, malformed clock and DAC acknowledgements");
}

static void flat_and_timing(void)
{
    meter_t m;
    uint8_t bytes[BLOCK_BYTES];
    for (int step = 0; step < FLAT_STEPS; ++step) {
        for (int i = 0; i < BLOCK_BYTES; ++i) bytes[i] = (uint8_t)((i << 6) | expected_code[step]);
        meter_init(&m, step);
        for (unsigned i = 0; i < 600; i++) meter_feed(&m, i * 96u, bytes);
        CHECK(m.report.result == RX_OK && m.report.elapsed_us >= FLAT_US);
        CHECK(m.report.flat.first == expected_code[step] && !m.report.flat.bad_bits);
        CHECK(!m.report.flat.mismatches && !m.report.flat.varied_bits);
        CHECK(m.report.flat.samples == m.report.samples && m.report.blocks % BLOCKS_PER_RING == 0);
        for (int n = 1; n <= 6; n++) {
            flat_t f = {0};
            for (int i = 0; i < n; i++) bytes[i] ^= (uint8_t)(1u << i);
            flat_feed(&f, expected_code[step], bytes, 3);
            flat_feed(&f, expected_code[step], bytes + 3, sizeof(bytes) - 3);
            CHECK(f.mismatches == (unsigned)n && f.varied_bits == (1u << n) - 1);
            CHECK(f.bad_bits == f.varied_bits);
            for (int i = 0; i < n; i++) bytes[i] ^= (uint8_t)(1u << i);
        }
    }
    memset(bytes, 1, sizeof(bytes));
    meter_init(&m, 0);
    for (unsigned i = 0; i < 600; ++i) meter_feed(&m, i * 97u, bytes);
    CHECK(m.report.result == RX_RATE && m.report.avg_hz < 39800000);
    meter_init(&m, 0);
    meter_feed(&m, UINT32_MAX - 15, bytes);
    meter_feed(&m, 80, bytes);
    CHECK(m.report.elapsed_us == 96 && m.report.max_gap_us == 96);
    meter_feed(&m, 400, bytes);
    CHECK(m.report.result == RX_GAP);
    CHECK(rate_ok(39800000) && rate_ok(40200000) && !rate_ok(39799999) && !rate_ok(40200001));
    memset(bytes, 20, sizeof(bytes));
    meter_init(&m, PATTERN_STEP);
    for (unsigned i = 0; i < 11000; ++i) meter_feed(&m, i * 96u, bytes);
    CHECK(m.report.result == RX_NO_PATTERN);
    puts("OK - all eight fixed codes, bit masks, wrap, bad rate, gap, frozen stream");
}

static void open_test(bench_t *b, uint32_t *now)
{
    c5_message_t m = verified();
    bench_begin(b, *now);
    b->usb = true;
    CHECK(bench_tick(b, *now, NULL, NULL) == NO_ACTION);
    *now += 1800;
    CHECK(bench_tick(b, *now, NULL, NULL) == ASK_STATUS);
    CHECK(bench_tick(b, *now, &m, NULL) == ADVANCE_DAC && b->owns_menu);
    *now += 650;
    CHECK(bench_tick(b, *now, NULL, NULL) == ASK_STATUS);
    m.menu = true;
    CHECK(bench_tick(b, *now, &m, NULL) == ADVANCE_DAC && b->step == 0);
}

static void sequence(bool swap)
{
    uint32_t now = UINT32_MAX - 1700;
    bench_t b;
    open_test(&b, &now);
    c5_parser_t parser = {0};
    for (int i = 0; i < FLAT_STEPS; ++i) {
        char line[96];
        c5_message_t m;
        snprintf(line, sizeof(line), "DACTEST step=%s code=%u expect_mv=1\n",
                 step_name[i], expected_code[i]);
        CHECK(feed(&parser, line, &m) == 1 && c5_matches(&m, i));
        CHECK(bench_tick(&b, now, &m, NULL) == NO_ACTION && b.phase == SETTLE);
        now += 179;
        CHECK(bench_tick(&b, now, NULL, NULL) == NO_ACTION);
        CHECK(bench_tick(&b, ++now, NULL, NULL) == ARM_RX);
        meter_t meter;
        meter_init(&meter, i);
        uint8_t values[BLOCK_BYTES];
        memset(values, expected_code[swap && i < 2 ? i ^ 1 : i], sizeof(values));
        for (unsigned k = 0; k < 600; ++k) meter_feed(&meter, k * 96u, values);
        now += 55;
        meter.report.rings = meter.report.blocks / BLOCKS_PER_RING;
        action_t a = bench_tick(&b, now, NULL, &meter.report);
        if (swap && i == 7) {
            CHECK(a == NO_ACTION && b.phase == FAILED && b.fault == WIRING);
            CHECK(b.failed_bits == 3 && b.completed == 8);
            return;
        }
        CHECK(a == ADVANCE_DAC && b.step == i + 1 && b.completed == i + 1);
    }
    c5_message_t pattern;
    CHECK(feed(&parser, "DACTEST pattern: a smooth ramp, then six bars\n", &pattern) == 1);
    CHECK(bench_tick(&b, now, &pattern, NULL) == NO_ACTION);
    now += 350;
    CHECK(bench_tick(&b, now, NULL, NULL) == ARM_RX);
    rx_report_t r = {
        .result = RX_OK, .samples = 2400030720ULL, .elapsed_us = 60000672,
        .blocks = 625008, .rings = 39063, .avg_hz = SAMPLE_HZ,
        .min_hz = SAMPLE_HZ, .max_hz = SAMPLE_HZ,
        .pattern = {.standard = SIGNAL_NTSC, .fields = 3597, .hsync = 911695,
                    .ramps = 143880, .bars = 129456}
    };
    bench_t saved = b;
    now += 60000;
    r.bad_eof = 1;
    CHECK(bench_tick(&b, now, NULL, &r) == NO_ACTION && b.fault == RX_FAULT);
    b = saved;
    r.bad_eof = 0;
    r.drops = 1;
    CHECK(bench_tick(&b, now, NULL, &r) == NO_ACTION && b.phase == FAILED);
    b = saved;
    r.drops = 0;
    r.elapsed_us = 59999999;
    CHECK(bench_tick(&b, now, NULL, &r) == NO_ACTION && b.phase == FAILED);
    b = saved;
    r.elapsed_us = 60000672;
    /* Content differences alone must still get the final C5 check. A clock,
     * frame, queue or status failure never earns a transport pass. */
    rx_report_t diff = r;
    diff.result = RX_VALUES;
    diff.pattern.value_errors = 1;
    diff.pattern.panel_errors = 1;
    rx_report_t invalid[] = {diff, diff, diff, diff, diff, diff, diff};
    invalid[0].min_hz = 0;
    invalid[1].max_hz = SAMPLE_HZ * 2;
    invalid[2].drops = 1;
    invalid[3].bad_eof = 1;
    invalid[4].max_age_us = MAX_AGE_US + 1;
    invalid[5].max_gap_us = MAX_GAP_US + 1;
    invalid[6].pattern.sync_errors = 1;
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        b = saved;
        CHECK(bench_tick(&b, now, NULL, &invalid[i]) == NO_ACTION);
        CHECK(b.phase == FAILED && !b.stream_verified);
    }
    b = saved;
    CHECK(bench_tick(&b, now, NULL, &diff) == ASK_STATUS && b.phase == VERIFY_END);
    CHECK(!b.stream_verified);
    bench_t final = b;
    CHECK(bench_tick(&b, now + 3000, NULL, NULL) == NO_ACTION);
    CHECK(b.fault == STATUS_TIMEOUT && !b.stream_verified);
    b = final;
    c5_message_t end = verified();
    CHECK(bench_tick(&b, now, &end, NULL) == NO_ACTION && b.fault == NOT_IN_MENU);
    CHECK(!b.stream_verified);
    b = final;
    end.menu = true;
    CHECK(bench_tick(&b, now, &end, NULL) == NO_ACTION && b.phase == FAILED);
    CHECK(b.stream_verified && b.fault == RX_FAULT && b.rx.result == RX_VALUES);
    /* An illegal level outside the reference patches is still an error. */
    b = saved;
    diff.pattern = r.pattern;
    diff.pattern.illegal_codes = 1;
    CHECK(bench_tick(&b, now, NULL, &diff) == ASK_STATUS && b.phase == VERIFY_END);
    CHECK(bench_tick(&b, now, &end, NULL) == NO_ACTION && b.phase == FAILED);
    CHECK(b.stream_verified && b.rx.result == RX_VALUES && !b.rx.pattern.value_errors);
    b = saved;
    CHECK(bench_tick(&b, now, NULL, &r) == ASK_STATUS && b.phase == VERIFY_END);
    saved = b;
    c5_message_t status = verified();
    CHECK(bench_tick(&b, now, &status, NULL) == NO_ACTION && b.fault == NOT_IN_MENU);
    b = saved;
    status.menu = true;
    CHECK(bench_tick(&b, now, &status, NULL) == NO_ACTION && b.phase == PASSED);
    CHECK(b.stream_verified);
    bench_begin(&b, now);
    CHECK(b.phase == CONNECT && !b.completed && !b.identified && !b.owns_menu && !b.rx.samples);
    CHECK(!b.stream_verified);
}

static void failure_paths(void)
{
    bench_t b;
    uint32_t now = 0;
    bench_begin(&b, now);
    CHECK(bench_tick(&b, 12001, NULL, NULL) == NO_ACTION && b.fault == USB_MISSING);
    bench_begin(&b, 0);
    b.usb = true;
    bench_tick(&b, 0, NULL, NULL);
    c5_message_t s = verified();
    CHECK(bench_tick(&b, 1, &s, NULL) == NO_ACTION && !b.identified);
    CHECK(bench_tick(&b, 1800, NULL, NULL) == ASK_STATUS);
    s.clock_ok = false;
    CHECK(bench_tick(&b, 2000, &s, NULL) == NO_ACTION && b.fault == WRONG_CLOCK && !b.owns_menu);
    bench_begin(&b, 0);
    b.usb = true;
    bench_tick(&b, 0, NULL, NULL);
    s.clock_ok = s.busy = true;
    CHECK(bench_tick(&b, 1800, NULL, NULL) == ASK_STATUS);
    CHECK(bench_tick(&b, 2000, &s, NULL) == NO_ACTION && !b.owns_menu);
    CHECK(bench_tick(&b, 24001, NULL, NULL) == NO_ACTION && b.fault == C5_BUSY);
    open_test(&b, &now);
    CHECK(bench_tick(&b, now + 3001, NULL, NULL) == NO_ACTION && b.fault == STEP_TIMEOUT);
    open_test(&b, &now);
    c5_message_t wrong = {.kind = C5_FLAT, .step = 1};
    CHECK(bench_tick(&b, now, &wrong, NULL) == NO_ACTION && b.fault == WRONG_STEP);
    open_test(&b, &now);
    b.usb = false;
    CHECK(bench_tick(&b, now, NULL, NULL) == NO_ACTION && b.fault == USB_LOST);
    open_test(&b, &now);
    wrong.step = 0;
    bench_tick(&b, now, &wrong, NULL);
    now += 180;
    CHECK(bench_tick(&b, now, NULL, NULL) == ARM_RX);
    rx_report_t empty = {.result = RX_NO_CLK};
    CHECK(bench_tick(&b, now + 10, NULL, &empty) == NO_ACTION && b.phase == FAILED);
    CHECK(b.fault == RX_FAULT && !strcmp(fault_name(&b), "NO CLOCK"));
    puts("OK - handshake, order, swapped bits, timeout, no clock, dropout, final status, retry");
}

static void view_start(bench_t *b, bench_mode_t mode, int target, uint32_t *t)
{
    uint32_t now = 100;
    bench_begin(b, now);
    b->mode = mode;
    b->target_e = target;
    b->usb = true;
    CHECK(bench_tick(b, now, NULL, NULL) == NO_ACTION && b->phase == IDENTIFY);
    now += 1800;
    CHECK(bench_tick(b, now, NULL, NULL) == ASK_STATUS);
    *t = now;
}

static void monitor_paths(void)
{
    bench_t b;
    uint32_t now;
    c5_parser_t p = {0};
    c5_message_t m, src;
    CHECK(feed(&p, "C5VRX5 version=5.0.633 demod=D32-R2\n"
                   "CONTROL channel=A1 freq=5865 menu=0 busy=0\n" CLOCK, &m) == 1);
    CHECK(!strcmp(m.channel, "A1") && m.freq == 5865 && m.clock_ok);
    CHECK(feed(&p, "VIDEO_OUTPUT source=LIVE standard=NTSC\n", &src) == 1);
    CHECK(src.kind == C5_OUTPUT && src.live && !src.menu);
    view_start(&b, VIEW_LIVE, 0, &now);
    CHECK(bench_tick(&b, now, &m, NULL) == NO_ACTION && b.phase == VIDEO_SOURCE);
    CHECK(!b.owns_menu && !b.tune_steps);
    CHECK(bench_tick(&b, now, &src, NULL) == NO_ACTION && b.phase == SETTLE);
    CHECK(bench_tick(&b, now += 200, NULL, NULL) == ARM_RX && b.step == VIDEO_STEP);
    rx_report_t frame = {.result = RX_RUNNING, .samples = SAMPLE_HZ};
    CHECK(bench_tick(&b, now += 240, NULL, &frame) == NO_ACTION);
    c5_message_t beat;
    CHECK(feed(&p, "STATUS channel=A1 freq=5865 afc_locked=1 video=1 detected=NTSC "
                   "signal=61 menu=0 mode=DEFAULT 12MHZ live=0 busy=0 fw=v\n", &beat) == 1);
    CHECK(bench_tick(&b, now, &beat, NULL) == NO_ACTION && b.monitor.rf_video);
    CHECK(b.monitor.strength == 61);
    bench_t saved = b;
    CHECK(b.monitor.rf_count==1 && b.monitor.rf[0]==61);
    CHECK(bench_tick(&b,now+5,NULL,NULL)==NO_ACTION && b.monitor.rf_count==1);
    c5_message_t level=beat;
    for (int i=0;i<=LIVE_RF_SAMPLES;++i) {
        level.signal=i;
        CHECK(bench_tick(&b,now+10+i,&level,NULL)==NO_ACTION);
    }
    CHECK(b.monitor.rf_count==LIVE_RF_SAMPLES && b.monitor.rf[0]==1);
    CHECK(b.monitor.rf[LIVE_RF_SAMPLES-1]==LIVE_RF_SAMPLES);
    level.signal=101;
    CHECK(bench_tick(&b,now+50,&level,NULL)==NO_ACTION && b.monitor.strength==LIVE_RF_SAMPLES);
    CHECK(bench_tick(&b,now+50+LIVE_RF_TIMEOUT_MS,NULL,NULL)==NO_ACTION);
    CHECK(!b.monitor.rf_count && !b.monitor.last_beat && !b.monitor.strength);
    b=saved;
    beat.menu = true;
    CHECK(bench_tick(&b, now, &beat, NULL) == NO_ACTION && b.fault == WRONG_SOURCE);
    b = saved;
    frame.result = RX_QUEUE;
    frame.drops = 1;
    CHECK(bench_tick(&b, now, NULL, &frame) == NO_ACTION && b.phase == SETTLE);
    CHECK(b.monitor.retries == 1 && b.monitor.drops == 1);
    CHECK(bench_tick(&b, now += 300, NULL, NULL) == ARM_RX);
    frame.result = RX_DRIVER;
    CHECK(bench_tick(&b, now, NULL, &frame) == NO_ACTION && b.phase == FAILED);

    /* An unsupported firmware or missing tuning acknowledgement must
     * not advance another channel. Reusing E1 sends no persistent edit. */
    view_start(&b, VIEW_LIVE, 1, &now);
    c5_message_t old = verified();
    CHECK(bench_tick(&b, now, &old, NULL) == NO_ACTION && b.fault == TUNE_FAILED);
    view_start(&b, VIEW_LIVE, 1, &now);
    CHECK(bench_tick(&b, now, &m, NULL) == NEXT_BAND && b.phase == TUNING);
    CHECK(bench_tick(&b, now += 1100, NULL, NULL) == ASK_STATUS);
    saved = b;
    CHECK(bench_tick(&b, now, &m, NULL) == NO_ACTION && b.fault == TUNE_FAILED);
    b = saved;
    strcpy(m.channel, "B1");
    m.freq = 5733;
    CHECK(bench_tick(&b, now, &m, NULL) == NEXT_BAND);
    CHECK(bench_tick(&b, now += 1100, NULL, NULL) == ASK_STATUS);
    strcpy(m.channel, "E1");
    m.freq = 5705;
    CHECK(bench_tick(&b, now, &m, NULL) == NO_ACTION && b.phase == VIDEO_SOURCE);
    CHECK(b.tune_steps == 2 && !b.owns_menu);
    view_start(&b, VIEW_LIVE, 1, &now);
    CHECK(bench_tick(&b, now, &m, NULL) == NO_ACTION && b.phase == VIDEO_SOURCE && !b.tune_steps);
    CHECK(bench_tick(&b, now + 2501, NULL, NULL) == NO_ACTION && b.fault == WRONG_SOURCE);
    view_start(&b, VIEW_LIVE, 2, &now);
    CHECK(bench_tick(&b, now, &m, NULL) == NEXT_CHANNEL);
    CHECK(bench_tick(&b, now += 1100, NULL, NULL) == ASK_STATUS);
    strcpy(m.channel, "E2");
    m.freq = 5685;
    CHECK(bench_tick(&b, now, &m, NULL) == NO_ACTION && b.phase == VIDEO_SOURCE);
    CHECK(feed(&p, "VIDEO_OUTPUT source=MENU standard=NTSC\n", &src) == 1);
    CHECK(bench_tick(&b, now, &src, NULL) == NO_ACTION && b.fault == WRONG_SOURCE);
    view_start(&b, VIEW_DAC, 0, &now);
    CHECK(bench_tick(&b, now, &m, NULL) == ADVANCE_DAC && b.owns_menu);
    CHECK(bench_tick(&b, now += 650, NULL, NULL) == ASK_STATUS);
    m.menu = true;
    CHECK(bench_tick(&b, now, &m, NULL) == NO_ACTION && b.phase == VIDEO_SOURCE);
    CHECK(bench_tick(&b, now, &src, NULL) == NO_ACTION && b.phase == SETTLE);
    CHECK(bench_tick(&b, now += 200, NULL, NULL) == ARM_RX && b.step == VIDEO_STEP);
    c5_message_t idle;
    CHECK(!feed(&p, "[MENU] closed after 30 s idle\n[MENU] closed after 300 s idlex\n", &idle));
    CHECK(!feed(&p, "[MENU] closed after 3", &idle));
    CHECK(feed(&p, "00 s idle\r\n", &idle) == 1 && idle.kind == C5_MENU_IDLE);
    CHECK(bench_tick(&b, now, &idle, NULL) == NO_ACTION && b.phase == MEASURE);
    b.monitor.displayed = 1;
    bench_t wrong = b;
    wrong.mode = VIEW_LIVE;
    CHECK(bench_tick(&wrong, now, &idle, NULL) == NO_ACTION && wrong.phase == MEASURE);
    wrong = b;
    wrong.owns_menu = false;
    CHECK(bench_tick(&wrong, now, &idle, NULL) == NO_ACTION && wrong.phase == MEASURE);
    wrong = b;
    c5_message_t changed = {.kind = C5_BEAT, .menu = false, .channel = "E2", .freq = 5685};
    CHECK(bench_tick(&wrong, now, &changed, NULL) == NO_ACTION && wrong.fault == WRONG_SOURCE);
    bench_t stalled = b;
    rx_report_t lost_clock = {.result = RX_STALL};
    CHECK(bench_tick(&stalled, now, NULL, &lost_clock) == NO_ACTION && stalled.phase == SETTLE);
    CHECK(bench_tick(&stalled, now, &idle, NULL) == NO_ACTION && stalled.phase == STOPPED);
    CHECK(stalled.monitor.menu_expired && stalled.monitor.retries == 1 && !stalled.owns_menu);
    CHECK(bench_tick(&b, now, &idle, NULL) == NO_ACTION && b.phase == STOPPED);
    CHECK(!b.owns_menu && b.monitor.menu_expired && b.fault == NONE);
    puts("OK - live/menu gates, status, explicit station changes, channel ACK and loss");
}

int main(void)
{
    protocol();
    flat_and_timing();
    sequence(false);
    sequence(true);
    failure_paths();
    monitor_paths();
    bench_t b = {.phase = MEASURE, .mode = TEST_WIRING};
    CHECK(!bench_view(&b, 'f'));
    b.mode = VIEW_LIVE;
    CHECK(!bench_view(&b, 'z') && !bench_view(&b, 'p'));
    CHECK(bench_view(&b, 'f') && b.layout == VIEW_FIT);
    CHECK(!bench_view(&b, 'f') && !bench_view(&b, 'X'));
    CHECK(bench_view(&b, 'z') && b.layout == VIEW_WIDE);
    CHECK(bench_view(&b, 'z') && b.layout == VIEW_FIT);
    CHECK(bench_view(&b, 'p') && b.layout == VIEW_PANEL);
    b.mode = VIEW_DAC;
    CHECK(bench_view(&b, 'w') && b.layout == VIEW_WIDE);
    b.phase = STOPPED;
    CHECK(!bench_view(&b, 'f'));
    bench_begin(&b, 0);
    CHECK(b.layout == VIEW_PANEL && !bench_view(&b, 'w'));
    return 0;
}
