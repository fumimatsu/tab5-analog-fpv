/* Off-device rendering of the real LVGL screen, for text/layout checks only. */
#include "check.h"
#include "lvgl.h"
#include "screen.h"
#include <string.h>

static uint16_t pixels[720 * 1280];
static bool flushed;
static unsigned clips;
static int key;
static unsigned key_count;
static void pressed(int value) { key = value; ++key_count; }

static lv_indev_t *pointer;
static lv_point_t finger;
static lv_indev_state_t state;
static void read_touch(lv_indev_t *dev, lv_indev_data_t *data)
{
    (void)dev;
    data->point = finger;
    data->state = state;
}

/* Feed down/hold/up through LVGL itself, including the repeat interval. */
static int gesture_events(int x, int y, unsigned duration, unsigned expected)
{
    key_count = 0;
    key = 0;
    finger = (lv_point_t){.x = x, .y = y};
    state = LV_INDEV_STATE_PRESSED;
    lv_indev_read(pointer);
    for (unsigned ms = 0; ms < duration; ms += 50) {
        lv_tick_inc(50);
        lv_indev_read(pointer);
    }
    state = LV_INDEV_STATE_RELEASED;
    lv_indev_read(pointer);
    CHECK(key_count == expected);
    return key;
}

static int gesture_at(int x, int y, unsigned duration)
{
    return gesture_events(x,y,duration,1);
}

static int tap_at(int x, int y, lv_event_code_t event)
{
    lv_point_t point = {.x = x, .y = y};
    lv_obj_t *hit = lv_indev_search_obj(lv_screen_active(), &point);
    CHECK(hit);
    key = 0;
    lv_obj_send_event(hit, event, NULL);
    return key;
}

static void flush(lv_display_t *d, const lv_area_t *area, uint8_t *data)
{
    CHECK(area->x1 >= 0 && area->x2 < PANEL_W && area->y1 >= 0 && area->y2 < PANEL_H);
    uint32_t width = (uint32_t)lv_area_get_width(area);
    uint32_t stride = lv_draw_buf_width_to_stride(width, LV_COLOR_FORMAT_RGB565);
    for (int y = area->y1; y <= area->y2; ++y, data += stride)
        memcpy(pixels + y * PANEL_W + area->x1, data, width * sizeof(*pixels));
    flushed = true;
    lv_display_flush_ready(d);
}

static void check(lv_obj_t *o)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(o, &lv_label_class)) {
        lv_point_t size;
        lv_text_get_size(&size, lv_label_get_text(o), lv_obj_get_style_text_font(o, 0),
            lv_obj_get_style_text_letter_space(o, 0), lv_obj_get_style_text_line_space(o, 0),
            LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (size.x > lv_obj_get_width(o) || size.y > lv_obj_get_height(o)) {
            fprintf(stderr, "CLIP %d x %d vs %d x %d %s\n", (int)size.x, (int)size.y,
                (int)lv_obj_get_width(o), (int)lv_obj_get_height(o), lv_label_get_text(o));
            ++clips;
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(o); ++i) check(lv_obj_get_child(o, (int32_t)i));
}

static void render(bench_t *b, const char *name)
{
    screen_refresh(b, bench_active(b) && b->phase != POWER_WAIT);
    lv_tick_inc(100);
    lv_refr_now(NULL);
    check(lv_screen_active());
    if (name) {
        CHECK(flushed);
        FILE *f = fopen(name, "wb");
        CHECK(f && fwrite(pixels, sizeof(pixels), 1, f) == 1);
        fclose(f);
    }
}

/* Repaint while the user's finger is still down. The full-width STOP
 * covers the former restart target until the power-off interval ends. */
static void restart_held(bench_t *b, bool past_wait)
{
    key_count = 0;
    key = 0;
    finger = (lv_point_t){.x=582,.y=1200};
    state = LV_INDEV_STATE_PRESSED;
    for (unsigned ms=0; ms<600; ms+=20) {
        lv_tick_inc(20);
        lv_indev_read(pointer);
    }
    CHECK(key_count == 1 && key == KEY_C5_RESTART);
    bench_prepare(b,KEY_WATCH,b->watch.id,CFG_OK,600,0,NONE);
    render(b,NULL);
    for (unsigned ms=620; ms<(past_wait ? 3400u : 1300u); ms+=20) {
        if (bench_tick(b,ms,NULL,NULL) == POWER_ON_C5) render(b,NULL);
        lv_tick_inc(20);
        lv_indev_read(pointer);
    }
    state = LV_INDEV_STATE_RELEASED;
    lv_indev_read(pointer);
    CHECK(key_count == 1 && key == KEY_C5_RESTART);
    CHECK(b->phase == (past_wait ? CONNECT : POWER_WAIT));
}

static void waterfall_screens(bench_t *b)
{
    watch_t *w=&b->watch;
    CHECK(watch_choose(w,gesture_at(612,1060,100)) && w->mode==WATCH_WATERFALL);
    render(b,NULL);
    for (int p=0;p<=WF_ALL;++p) {
        int page=gesture_at(62+85*p,172,100);
        CHECK(page==KEY_WF_PAGE+p && watch_choose(w,page));
        unsigned n=wf_width(p);
        waterfall_t *wf=&w->wf;
        if (p==WF_ALL) {
            /* A recent preset can highlight a measured channel before
             * this screen has any rows. R1..R4 should appear immediately. */
            w->recent[24]=(watch_reading_t){.valid=true,.at=w->now-400,.level=84,.hits=2};
            render(b,NULL);
            uint16_t before=pixels[240*720+29], untouched=pixels[240*720+365];
            CHECK(pixels[(240+3*108)*720+29]!=before);
            for (unsigned j=0;j<4;++j) {
                uint8_t level=(uint8_t[]){0,75,28,3}[j];
                w->recent[j]=(watch_reading_t){.valid=true,.at=w->now,.level=level,.hits=j==1};
                wf->partial[j]=level;
            }
            wf->offset=4;
            flushed=false;
            render(b,"waterfall-first.rgb565");
            CHECK(flushed && pixels[240*720+29]!=before);
            CHECK(pixels[240*720+365]==untouched);
            CHECK(pixels[340*720+29]!=pixels[340*720+365]);
            CHECK(gesture_at(160,250,100)==KEY_WF_TUNE+WF_ALL*W4_CHANNELS+1);
            w->now+=WF_FRESH_MS+1;
            render(b,NULL);
            CHECK(pixels[240*720+29]==before);
            wf->offset=0;
        }
        wf->used=wf->lines=WF_ROWS;
        wf->elapsed=n*75;
        wf->completed=w->now;
        for (int r=0;r<WF_ROWS;++r)
            for (unsigned i=0;i<n;++i) {
                unsigned level=(i*17+r*23+i*r)%12;
                if (p==WF_ALL) {
                    if (i==24 && r>=9) level+=r<14 ? (r-8)*13 : 84;
                    if (i==0 && r>=10) level+=21;
                    if (i==3 && r<11) level+=43;
                    if (i==35 || i==13 || i==18) level+=i==35 ? 68 : 39;
                    if (i==44 && r>=21) level+=49;
                    if (r==WF_ROWS-1)
                        w->recent[i]=(watch_reading_t){.valid=true,.at=w->now,
                            .level=level,.hits=i==24 ? 3 : i==35 ? 2 : i==44 ? 1 : 0};
                } else {
                    if (i%8==1 && r>=9) level+=r<14 ? (r-8)*14 : 85;
                    if (i%8==2 && r>=10) level+=17;
                    if (i%8==3 && r<11) level+=43;
                }
                wf->row[r][i]=level;
            }
        render(b,p==0 ? "waterfall-4ch.rgb565" : p==1 ? "waterfall.rgb565" :
               p==WF_ALL ? "waterfall-all.rgb565" : NULL);
        int width=p==0 ? 168 : 84;
        for (unsigned i=0;i<n;++i) {
            int x=24+width*(i%8)+width/2;
            int y=236+108*(i/8);
            CHECK(gesture_at(x,y+18,100)==KEY_WF_TUNE+p*W4_CHANNELS+(int)i);
            CHECK(gesture_at(x,y+(p==WF_ALL ? 90 : 580),100)==KEY_WF_TUNE+p*W4_CHANNELS+(int)i);
        }
    }
    CHECK(watch_choose(w,gesture_at(646,844,100)) && w->pin==W4_SLOTS+47);
    w->selected=w->pin;
    b->phase=MEASURE;
    b->freq=5621;
    strcpy(b->channel,"L8");
    render(b,NULL);
    CHECK(gesture_at(340,390,100)=='f');
    CHECK(gesture_events(63,825,100,0)==0);
    CHECK(gesture_at(63,931,100)==KEY_WF_TUNE+WF_ALL*W4_CHANNELS+40);
    CHECK(gesture_at(645,931,100)==KEY_WF_TUNE+WF_ALL*W4_CHANNELS+47);
    int back=gesture_at(617,1050,100);
    CHECK(back==KEY_WF && watch_choose(w,back) && watch_release(w,w->now,true,0));
    watch_resume(w,w->now);
    b->phase=WATCHING;
    render(b,NULL);
    CHECK(gesture_at(170,1200,100)=='X');
    CHECK(watch_choose(w,gesture_at(365,1060,100)) && w->mode==WATCH_MONITOR);
    b->freq=0;
    b->channel[0]=0;
    render(b,NULL);
}

static void watch_screens(void)
{
    bench_t b = {.step = -1};
    watch_t *w = &b.watch;
    watch_defaults(w->id);
    w->pin = w->selected = -1;
    CHECK(gesture_at(128,1060,100) == KEY_WATCH);
    CHECK(gesture_at(412,1060,100) == KEY_MONITOR);
    CHECK(gesture_at(606,1060,100) == KEY_EDIT);
    watch_configure(w,KEY_EDIT);
    render(&b, "channels.rgb565");
    CHECK(gesture_events(595,42,100,0)==0);
    render(&b,"licenses.rgb565");
    CHECK(gesture_events(60,353,100,0)==0);
    CHECK(gesture_events(370,1195,100,0)==0);
    render(&b,NULL);
    CHECK(gesture_at(632,185,100) == KEY_SLOT+3);
    for (int i = 0; i < W4_CHANNELS; ++i)
        CHECK(gesture_at(60+(i%8)*85,353+(i/8)*108,100) == KEY_CHANNEL+i);
    watch_configure(w,KEY_CHANNEL+24); /* same as E1 */
    render(&b, "simulated-duplicate.rgb565");
    CHECK(!watch_configure(w,gesture_at(590,1195,100)));
    watch_configure(w,gesture_at(360,1195,100));
    CHECK(watch_configure(w,gesture_at(590,1195,100)));
    watch_configure(w,gesture_at(133,1195,100));
    CHECK(!w->editing);
    render(&b,NULL);
    bench_prepare(&b,KEY_WATCH,w->id,CFG_OK,0,C5_OFF_MS,NONE);
    render(&b,"startup.rgb565");
    CHECK(gesture_at(170,1200,100) == 'X');
    CHECK(gesture_events(582,1200,150,0) == 0);
    CHECK(gesture_events(582,1200,1500,0) == 0);
    CHECK(gesture_events(410,1050,100,0)==0 && gesture_events(600,1050,100,0)==0);
    CHECK(gesture_events(180,330,100,0)==0);
    CHECK(tap_at(582,1200,LV_EVENT_LONG_PRESSED_REPEAT) == 0);
    b.watch.now=C5_ENUM_MS;
    render(&b,NULL);
    CHECK(gesture_events(170,1050,100,0)==0);
    b.phase=IDENTIFY;
    render(&b,NULL);
    CHECK(gesture_events(180,330,100,0)==0);
    b.phase=WATCHING;
    render(&b,NULL);
    restart_held(&b,false);
    CHECK(bench_tick(&b,b.deadline,NULL,NULL) == POWER_ON_C5);
    b.phase=WATCHING;
    render(&b,NULL);
    restart_held(&b,true);
    b.watch.now += C5_ENUM_MS;
    render(&b,NULL);
    bench_prepare(&b,KEY_WATCH,w->id,CFG_OK,9000,0,WATCH_NO_REPLY);
    render(&b,"restarting.rgb565");
    CHECK(gesture_at(190,1200,100) == 'X');
    CHECK(bench_tick(&b,11000,NULL,NULL) == POWER_ON_C5);
    render(&b,NULL);
    bench_fail(&b,USB_MISSING);
    render(&b,"no-usb.rgb565");
    CHECK(gesture_at(128,1060,100) == KEY_WATCH);
    CHECK(gesture_at(606,1060,100) == KEY_EDIT);
    bench_prepare(&b,KEY_MONITOR,w->id,CFG_OK,25000,C5_OFF_MS,NONE);
    b.mode = VIEW_LIVE;
    b.phase = WATCHING;
    w->rounds = 73;
    w->last_round = 30000;
    w->now = 30000;
    w->interval = 162;
    w->streak[1] = 2;
    for (int i=0; i<4; ++i) {
        for (int x=0; x<WATCH_HISTORY; ++x) {
            unsigned v = (13*x+17*i+x*x)%9;
            if (i == 1 && x >= 37) v += x < 42 ? (x-37)*15 : 78;
            if (i == 2 && x >= 8 && x < 24) v += 26;
            w->history[i][x] = (uint8_t)v;
        }
        w->level[i] = w->history[i][WATCH_HISTORY-1];
    }
    render(&b,"simulated-watch.rgb565");
    for (int i=0; i<4; ++i)
        CHECK(gesture_at(185+(i%2)*344,360+(i/2)*299,100) == KEY_PIN+i);
    CHECK(gesture_at(400,1050,100) == KEY_MONITOR);
    CHECK(gesture_at(160,1050,100) == KEY_WATCH);
    CHECK(gesture_at(360,1200,100) == 'X');
    waterfall_screens(&b);
    w->mode = WATCH_AUTO;
    w->streak[1]=2;
    render(&b,"simulated-auto.rgb565");
    CHECK(gesture_events(582,1200,150,0) == 0);
    CHECK(gesture_at(582,1200,1500) == KEY_C5_RESTART);
    w->selected = 1;
    w->now += 8100;
    b.phase = MEASURE;
    b.freq = 5705;
    strcpy(b.channel,"E1");
    b.monitor.locked = b.monitor.frame_color = true;
    b.monitor.fps10 = 599; /* synthetic NTSC field cadence */
    b.monitor.signal.standard = SIGNAL_NTSC;
    b.monitor.displayed = 400;
    static uint16_t sample[DISPLAY_W * DISPLAY_H];
    static const uint16_t bars[] = {0xbdf7,0xbde0,0x05f7,0x05e0,0xb817,0xb800,0x0017,0};
    for (unsigned i = 0; i < DISPLAY_W * DISPLAY_H; ++i)
        sample[i] = bars[(i % DISPLAY_W)*8/DISPLAY_W];
    screen_frame(sample);
    render(&b,"simulated-hold.rgb565");
    CHECK(gesture_at(602,1060,100)==KEY_WF);
    w->mode=WATCH_WATERFALL;
    w->selected=w->pin=W4_SLOTS+24;
    b.monitor.signal.rows=240;
    b.monitor.signal.missing=0;
    b.monitor.last_beat=w->now;
    static const uint8_t levels[]={19,23,38,51,63,60,53,56,76,74,77,79,77,73,75,78,78,71,65,70,79,77,78,82};
    memcpy(b.monitor.rf,levels,sizeof(levels));
    b.monitor.rf_count=sizeof(levels);
    render(&b,"waterfall-hold.rgb565");
    CHECK(gesture_at(360,320,100)=='f');
    for (int i=0;i<8;++i)
        CHECK(gesture_at(66+i*84,930,100)==KEY_WF_TUNE+WF_ALL*W4_CHANNELS+24+i);
    uint16_t strong=pixels[826*720+400];
    w->now+=LIVE_RF_TIMEOUT_MS+1;
    b.monitor.locked=false;
    render(&b,"waterfall-no-sync.rgb565");
    CHECK(pixels[826*720+400]!=strong);
    b.monitor.locked=true;
    w->mode=WATCH_AUTO;
    w->selected=1;
    w->pin=-1;
    render(&b,NULL);
    CHECK(gesture_at(582,1200,1500) == KEY_C5_RESTART);
    CHECK(gesture_at(400,490,100) == 'f');
    for (int i=0; i<4; ++i)
        CHECK(gesture_at(185+(i%2)*344,782+(i/2)*143,100) == KEY_PIN+i);
    w->mode = WATCH_FIXED;
    b.monitor.locked = false;
    render(&b,"simulated-fixed.rgb565");
    b.phase = FAILED;
    for (int f = USB_MISSING; f <= WATCH_NO_REPLY; ++f) {
        b.fault = (fault_t)f;
        render(&b,NULL);
    }
    b.phase = STOPPED;
    b.fault = NONE;
    render(&b,NULL);
}

int main(void)
{
    lv_init();
    lv_display_t *d = lv_display_create(720, 1280);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
    /* Match the Tab5's partial refresh, including a persistent PPA viewport. */
    static uint16_t tile[PANEL_W * 20];
    lv_display_set_buffers(d, tile, NULL, sizeof(tile), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush);
    screen_build(pressed);
    pointer = lv_indev_create();
    lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(pointer, read_touch);
    lv_indev_set_long_press_time(pointer, 400);
    bench_t b = {0};
    b.step = -1;
    watch_defaults(b.watch.id);
    b.watch.selected = b.watch.pin = -1;
    render(&b, "ready.rgb565");
    CHECK(gesture_at(139, 1200, 100) == 'L');
    CHECK(gesture_at(540, 1200, 100) == 'S');
    CHECK(gesture_at(540, 1200, 1500) == 'R');
    watch_screens();
    b.phase = MEASURE;
    b.step = PATTERN_STEP;
    b.identified = true;
    snprintf(b.version, sizeof(b.version), "5.0.633");
    b.completed = FLAT_STEPS;
    for (int i = 0; i < FLAT_STEPS; i++) b.rows[i].first = expected_code[i];
    b.rx = (rx_report_t){
        .elapsed_us = 59999111, .avg_hz = 40000207, .samples = 2399985600u, .max_gap_us = 130,
        .pattern = {.standard = SIGNAL_NTSC, .hsync = 911123, .ramps = 143880, .bars = 129450}
    };
    render(&b, "simulated-rx.rgb565");
    b.phase = PASSED;
    b.rx.elapsed_us = 60000672;
    b.stream_verified = true;
    render(&b, "simulated-pass.rgb565");
    b.phase = FAILED;
    b.fault = RX_FAULT;
    b.rx.result = RX_VALUES;
    b.rx.pattern.value_errors = 770963;
    b.rx.pattern.black_errors = 456349;
    b.rx.pattern.panel_errors = 314614;
    render(&b, "simulated-diff.rgb565");
    b.rx.pattern.value_errors++;
    render(&b, NULL);
    b.rx.pattern.illegal_codes++;
    render(&b, NULL);
    b.stream_verified = false;
    b.step = 7;
    b.failed_bits = 3;
    b.rows[0] = (flat_t){.first = 2, .bad_bits = 3};
    b.rows[1] = (flat_t){.first = 1, .bad_bits = 3};
    b.rx = (rx_report_t){.avg_hz = SAMPLE_HZ, .samples = 2027520};
    b.phase = FAILED;
    b.fault = WIRING;
    render(&b, "simulated-swap.rgb565");
    for (int f = USB_MISSING; f <= STARTUP_ERROR; ++f) {
        b.fault = (fault_t)f;
        render(&b, NULL);
    }
    b.fault = RX_FAULT;
    for (int i = RX_DRIVER; i <= RX_NO_PATTERN; ++i) {
        b.rx.result = (rx_result_t)i;
        render(&b, NULL);
    }
    b.fault = NONE;
    for (int i = IDLE; i <= STOPPED; ++i) {
        b.phase = (phase_t)i;
        render(&b, NULL);
    }
    b = (bench_t){.step = VIDEO_STEP, .mode = VIEW_LIVE, .phase = MEASURE,
                  .freq = 5705, .channel = "E1", .rx = {.window_hz = 39999520}};
    b.monitor = (monitor_stats_t){.pairs = {.even = 0, .odd = 7736, .trials = 22517},
                                  .last_beat = 1, .strength = 24};
    render(&b, "simulated-search.rgb565");
    CHECK(tap_at(340, 310, LV_EVENT_SHORT_CLICKED) == 'f');
    CHECK(tap_at(340, 1199, LV_EVENT_SHORT_CLICKED) == 'X');
    CHECK(gesture_at(340, 1199, 1500) == 'X');
    b.phase = STOPPED;
    render(&b, "simulated-no-frame.rgb565");
    CHECK(gesture_at(354,1210,100) == KEY_HOME);
    b.phase = MEASURE;
    /* Only exercise LVGL compositing. Hardware conversion and rotation
     * are checked on-device against a four-corner test frame. */
    static uint16_t rgb[DISPLAY_W * DISPLAY_H];
    for (unsigned i = 0; i < DISPLAY_W * DISPLAY_H; ++i) {
        unsigned x = (i % DISPLAY_W) * 255 / (DISPLAY_W - 1);
        rgb[i] = (uint16_t)(((x >> 3) << 11) | ((x >> 2) << 5) | (x >> 3));
    }
    screen_frame(rgb);
    b.monitor.signal = (video_measure_t){.standard = SIGNAL_NTSC, .tip = 34, .blank = 80,
                                         .h = 267, .broad = 6, .rows = 240};
    b.monitor.locked = b.monitor.rf_video = true;
    b.monitor.fps10 = 599;
    b.monitor.strength = 94;
    b.monitor.decoded = b.monitor.displayed = 1234;
    render(&b, "simulated-live.rgb565");
    CHECK(tap_at(41, 162, LV_EVENT_SHORT_CLICKED) == 'f');
    CHECK(tap_at(679, 640, LV_EVENT_SHORT_CLICKED) == 'f');
    CHECK(gesture_at(490, 300, 100) == 'f');
    screen_landscape(true);
    CHECK(gesture_at(582,1200,1500) == 'z');
    CHECK(gesture_at(582,1200,100) == 'p');
    CHECK(gesture_at(320, 1200, 1500) == 'z');
    CHECK(gesture_at(320, 1200, 100) == 'p');
    CHECK(tap_at(0, 0, LV_EVENT_SHORT_CLICKED) == 'p');
    CHECK(tap_at(719, 1279, LV_EVENT_SHORT_CLICKED) == 'p');
    CHECK(tap_at(320, 1200, LV_EVENT_CLICKED) == 0);
    CHECK(tap_at(320, 1200, LV_EVENT_LONG_PRESSED) == 'z');
    CHECK(tap_at(320, 1200, LV_EVENT_LONG_PRESSED_REPEAT) == 0);
    CHECK(tap_at(320, 1200, LV_EVENT_SHORT_CLICKED) == 'p');
    screen_landscape(false);
    CHECK(gesture_at(320, 1200, 100) == 'X');
    CHECK(tap_at(300, 1200, LV_EVENT_SHORT_CLICKED) == 'X');
    CHECK(pixels[161 * 720 + 40] == 0 && pixels[161 * 720 + 679] == 0xffff);
    b.phase = STOPPED;
    b.monitor.average10 = 599;
    render(&b, "simulated-last.rgb565");
    CHECK(pixels[161 * 720 + 40] == 0 && pixels[161 * 720 + 679] == 0xffff);
    b.phase = MEASURE;
    b.monitor.locked = false;
    render(&b, NULL);
    CHECK(pixels[161 * 720 + 679] != 0xffff);
    /* Live PPA writes never install a visible LVGL image. A status
     * refresh must leave these pixels alone until lock goes away. */
    b.monitor.locked = true;
    render(&b, NULL);
    const unsigned corner = (PREVIEW_Y + 5) * PANEL_W + PREVIEW_X + 10;
    uint16_t background = pixels[corner];
    pixels[corner] = 0xffff;
    ++b.monitor.displayed;
    render(&b, NULL);
    CHECK(pixels[corner] == 0xffff);
    b.monitor.locked = false;
    render(&b, NULL);
    CHECK(pixels[corner] == background);
    b.monitor.locked = true;
    b.phase = FAILED;
    for (int f = USB_MISSING; f <= DISPLAY_ERROR; ++f) {
        b.fault = (fault_t)f;
        render(&b, NULL);
    }
    b.fault = NONE;
    b.mode = VIEW_DAC;
    b.phase = MEASURE;
    render(&b, "simulated-raster.rgb565");
    CHECK(gesture_at(582,1200,1500) == 'X');
    b.phase = STOPPED;
    b.monitor.menu_expired = true;
    render(&b, "simulated-idle.rgb565");
    CHECK(!clips);
    puts("OK - LVGL 720x1280 screen and diagnostic text");
    return 0;
}
