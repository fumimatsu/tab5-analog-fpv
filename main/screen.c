#include "screen.h"
#include "pins.h"
#include "lvgl.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(ui_ja);
#define BG      0x091421
#define PANEL   0x102335
#define LINE    0x243c50
#define WHITE   0xf2f7fc
#define MUTED   0xa2bbcf
#define ACCENT  0x5bdfdf
#define GREEN   0x72e4a9
#define AMBER   0xffc368
#define RED     0xff9184
#define FONT(n) (&lv_font_montserrat_##n)

static lv_obj_t *power_label, *phase, *progress, *fill, *hint, *rate, *sample_count;
static lv_obj_t *standard, *counts, *diagnostic, *table_summary, *button, *button_label;
static lv_obj_t *got[FLAT_STEPS], *verdict[FLAT_STEPS];
static void (*on_key)(int);
static int button_action;

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, int radius, int color)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    return obj;
}

static lv_obj_t *label(lv_obj_t *parent, int x, int y, int width, const lv_font_t *font,
                       uint32_t color, const char *text)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_text_line_space(obj, 4, 0);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_width(obj, width);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_CLIP);
    lv_label_set_text(obj, text);
    return obj;
}

static lv_obj_t *right(lv_obj_t *parent, int x, int y, int width, const lv_font_t *font, int color)
{
    lv_obj_t *obj = label(parent, x, y, width, font, color, "");
    lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_RIGHT, 0);
    return obj;
}

static void update(lv_obj_t *obj, uint32_t color, const char *fmt, ...)
{
    char buf[224];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (strcmp(buf, lv_label_get_text(obj)) != 0) lv_label_set_text(obj, buf);
    lv_color_t c = lv_color_hex(color);
    if (!lv_color_eq(c, lv_obj_get_style_text_color(obj, 0)))
        lv_obj_set_style_text_color(obj, c, 0);
}

static const char *advice(const bench_t *b);

static lv_obj_t *test_page, *view_page, *live_button, *restart_button;
static lv_obj_t *view_title, *view_power, *station, *format, *picture, *empty;
static lv_obj_t *lock_label, *source, *throughput, *pairs, *sync_info, *view_hint, *frames;
static lv_image_dsc_t frame;
static lv_obj_t *video_tap, *full_tap;

/* LVGL continues to read touch in native portrait coordinates. The full
 * screen shield also covers the two bars and every button behind it. */
static void video_touched(lv_event_t *event)
{
    if (!on_key) return;
    if (lv_event_get_target(event) == video_tap) on_key('f');
    else on_key(lv_event_get_code(event) == LV_EVENT_LONG_PRESSED ? 'z' : 'p');
}

static lv_obj_t *hit_area(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *area = box(parent, x, y, w, h, 0, BG);
    lv_obj_set_style_bg_opa(area, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(area, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(area, video_touched, LV_EVENT_SHORT_CLICKED, NULL);
    return area;
}

static void visible(lv_obj_t *o, bool yes)
{
    /* LVGL invalidates even an already visible page on remove_flag. A
     * 250 ms status tick must never repaint the entire live framebuffer. */
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) == !yes) return;
    if (yes) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

#include "screen_watch.inc"

static void build_view(lv_obj_t *parent)
{
    view_title = label(parent, 28, 24, 460, FONT(28), ACCENT, "LIVE  /  AUTO");
    view_power = right(parent, 503, 29, 187, FONT(20), MUTED);
    station = label(parent, 26, 78, 397, FONT(36), WHITE, "");
    format = right(parent, 408, 92, 284, FONT(22), WHITE);
    lv_obj_t *panel = box(parent, PREVIEW_X-16, PREVIEW_Y-16, DISPLAY_W+32, DISPLAY_H+32, 18, PANEL);
    box(panel, 16, 16, 640, 480, 0, 0x03080e);
    picture = lv_image_create(panel);
    lv_obj_set_pos(picture, 16, 16);
    visible(picture, false);
    empty = label(panel, 18, 229, 636, FONT(32), MUTED, "WAIT");
    lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
    video_tap = hit_area(panel, 16, 16, DISPLAY_W, DISPLAY_H);
    panel = box(parent, 24, 679, 672, 273, 18, PANEL);
    lock_label = label(panel, 20, 18, 320, FONT(28), WHITE, "");
    source = right(panel, 338, 24, 312, FONT(20), ACCENT);
    box(panel, 22, 68, 628, 1, 0, LINE);
    throughput = label(panel, 22, 87, 630, FONT(22), WHITE, "");
    pairs = label(panel, 22, 132, 630, FONT(20), MUTED, "");
    sync_info = label(panel, 22, 177, 630, FONT(20), MUTED, "");
    frames = label(panel, 22, 222, 630, FONT(20), MUTED, "");
    view_hint = label(parent, 32, 996, 656, &ui_ja, WHITE, "");
}

/* Two caller-owned PSRAM buffers. LVGL reads the front buffer while the
 * application scales into the back buffer, then swaps under the BSP lock. */
void screen_frame(const uint16_t *pixels)
{
    lv_image_dsc_t *d = &frame;
    *d = (lv_image_dsc_t){
        .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                    .w = DISPLAY_W, .h = DISPLAY_H, .stride = DISPLAY_W * 2 },
        .data_size = DISPLAY_W * DISPLAY_H * 2, .data = (const uint8_t *)pixels
    };
    lv_image_set_src(picture, d);
    visible(empty, false);
    visible(picture, true);
    lv_obj_invalidate(picture);
}

void screen_landscape(bool full)
{
    visible(full_tap, full);
    lv_obj_update_layout(lv_screen_active());
}

void screen_returned(void)
{
    /* A return with no signal may have blanked FB0 under the caption. */
    if (!lv_obj_has_flag(empty, LV_OBJ_FLAG_HIDDEN)) lv_obj_invalidate(empty);
}

static void view_refresh(const bench_t *b, bool powered)
{
    const monitor_stats_t *m = &b->monitor;
    const bool live = b->mode == VIEW_LIVE, failed = b->phase == FAILED;
    const bool stopped = b->phase == STOPPED;
    const bool show = m->displayed && (stopped || (b->phase == MEASURE && m->locked));
    update(view_title, ACCENT, "%s  /  %s", b->watch.mode == WATCH_WATERFALL ? "WATERFALL" :
           b->watch.enabled ? "4CH WATCH" : live ? "LIVE" : "DAC TEST",
           show ? (m->frame_color ? "COLOR" : "MONO") :
           b->watch.mode == WATCH_WATERFALL ? "FIXED" : live ? "AUTO" : "MONO");
    update(view_power, b->fault == POWER_ERROR ? RED : powered ? AMBER : MUTED,
           "USB-A   %s", b->fault == POWER_ERROR ? "?" : powered ? "ON" : "OFF");
    if (b->channel[0]) update(station, WHITE, "%s   %d MHz", b->channel, b->freq);
    else update(station, WHITE, "C5VRX-5");
    if (stopped && show && m->average10)
        update(format, AMBER, "LAST FRAME   %u.%u fps", (unsigned)m->average10 / 10,
               (unsigned)m->average10 % 10);
    else if (stopped) update(format, AMBER, "%s", show ? "LAST FRAME" : "STOPPED");
    else if (show) update(format, WHITE, "%s    %u.%u fps", pattern_name(m->signal.standard),
                          (unsigned)m->fps10 / 10, (unsigned)m->fps10 % 10);
    else update(format, MUTED, "%u x %u", (unsigned)VIDEO_W, (unsigned)VIDEO_H);
    visible(video_tap, b->phase == MEASURE);
    /* PPA bypasses the LVGL image while locked. Invalidate its whole
     * parent once on signal loss so the last live pixels disappear too. */
    if (!show) {
        visible(picture, false);
        if (lv_obj_has_flag(empty, LV_OBJ_FLAG_HIDDEN))
            lv_obj_invalidate(lv_obj_get_parent(picture));
    }
    visible(empty, !show);
    const char *status = failed ? fault_name(b) :
                         stopped && m->menu_expired ? "MENU IDLE" : stopped ? "STOPPED" :
                         b->phase != MEASURE ? phase_name(b->phase) : show ? "SYNC LOCK" : "NO SYNC";
    uint32_t color = failed ? RED : stopped ? AMBER : show ? GREEN : ACCENT;
    update(empty, color, "%s", status);
    if (b->watch.enabled) return; /* WATCH cards cover the diagnostics. */
    update(lock_label, color, "%s", status);
    if (!live) update(source, ACCENT, "C5   MENU");
    else if (m->last_beat)
        update(source, m->rf_video ? GREEN : MUTED, "C5   %s   %d", m->rf_video ? "VIDEO" : "SEARCH", m->strength);
    else update(source, MUTED, "C5   --");
    unsigned khz = (b->rx.window_hz + 500) / 1000;
    update(throughput, WHITE, "%u.%03u MS/s     DROP %u     RETRY %u", khz/1000, khz%1000,
           (unsigned)m->drops, (unsigned)m->retries);
    if (live && m->pairs.trials) {
        unsigned miss = m->pair_phase == 1 ? m->pairs.odd : m->pairs.even;
        unsigned bits = m->pair_phase == 1 ? m->pairs.odd_bits : m->pairs.even_bits;
        if (m->pair_phase >= 0)
            update(pairs, miss ? AMBER : MUTED, "PAIR %d   DIFF %u / %u   XOR 0x%02X",
                   m->pair_phase, miss, (unsigned)m->pairs.trials, bits);
        else update(pairs, AMBER, "PAIR    --    /    CHECK DATA");
    } else update(pairs, MUTED, live ? "PAIR    --" : "DAC TEST    /    1 CODE PER CLOCK");
    update(sync_info, MUTED, "H %u    V PULSES %u    TIP %u    BLACK %u",
           m->signal.h, m->signal.broad, m->signal.tip, m->signal.blank);
    update(frames, MUTED, "FRAMES %u   SKIP %u   MISS %u   LOST %u", (unsigned)m->displayed,
           (unsigned)m->skipped, (unsigned)m->missed, (unsigned)m->lost);
    const char *hint = failed ? advice(b) :
        stopped && m->menu_expired ? "C5 のテスト映像が終了しました。最後の画像です。\nTEST を長押しすると再開します。" :
        stopped && !show ? "受信を停止しました。受信画像はありません。\nLIVE で保存済みのチャンネルを受信します。" :
        stopped ? "受信を停止しました。表示は最後の受信画像です。\nLIVE で保存済みのチャンネルを受信します。" :
        b->phase == TUNING ? "C5 の受信チャンネルを変更しています。\n保存と応答の確認までお待ちください。" :
        b->phase != MEASURE ? "C5 の起動と出力を確認しています。\n試験中は C5 を操作しないでください。" :
        !live ? "テスト映像をタップで全画面。タップで戻ります。\n全画面で長押しすると横幅を切り替えます。" :
        show ? "映像をタップで全画面。タップで戻ります。\n長押しで横幅切替。操縦には使用しないでください。" :
        "同期を待っています。送受信の周波数を確認してください。\n映像欄をタップで全画面。タップで戻ります。";
    update(view_hint, WHITE, "%s", hint);
}

static void touched(lv_event_t *event)
{
    if (!on_key || !button_action) return;
    if (lv_event_get_user_data(event) == &live_button) on_key('L');
    else if (button_action == 'S' && lv_event_get_code(event) == LV_EVENT_LONG_PRESSED)
        on_key('R');
    else on_key(button_action);
}

void screen_build(void (*key_handler)(int))
{
    on_key = key_handler;
    lv_obj_t *root = lv_screen_active();
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(root, lv_color_hex(BG), 0);
    lv_obj_t *base = root;
    view_page = box(base, 0, 0, 720, 1147, 0, BG);
    build_view(view_page);
    visible(view_page, false);
    test_page = root = box(base, 0, 0, 720, 1147, 0, BG);
    label(root, 26, 21, 480, FONT(28), WHITE, "Tab5  /  C5VRX-5    RX TEST");
    power_label = right(root, 510, 26, 184, FONT(20), MUTED);

    lv_obj_t *panel = box(root, 24, 78, 672, 184, 18, PANEL);
    phase = label(panel, 22, 15, 424, FONT(32), WHITE, "");
    progress = right(panel, 440, 22, 210, FONT(22), MUTED);
    box(panel, 22, 70, 628, 7, 3, LINE);
    fill = box(panel, 22, 70, 1, 7, 3, ACCENT);
    hint = label(panel, 22, 91, 634, &ui_ja, WHITE, "");

    panel = box(root, 24, 278, 672, 226, 18, PANEL);
    label(panel, 22, 14, 335, &ui_ja, MUTED, "実効受信レート");
    standard = right(panel, 340, 20, 310, FONT(20), ACCENT);
    rate = label(panel, 20, 52, 248, FONT(48), WHITE, "--.---");
    label(panel, 258, 74, 100, FONT(24), MUTED, "MS/s");
    sample_count = right(panel, 360, 69, 290, FONT(24), WHITE);
    box(panel, 22, 123, 628, 1, 0, LINE);
    counts = label(panel, 22, 142, 635, FONT(20), WHITE, "");
    diagnostic = label(panel, 22, 182, 635, FONT(20), MUTED, "");

    panel = box(root, 24, 520, 672, 516, 18, PANEL);
    label(panel, 22, 13, 390, &ui_ja, WHITE, "データ線テスト  /  16進数");
    table_summary = right(panel, 400, 19, 250, FONT(20), MUTED);
    const char *headers[] = {"BIT", "C5", "BUS", "GPIO", "TX", "RX", "TEST"};
    int x[] = {22, 115, 208, 303, 414, 498, 582};
    for (int i = 0; i < 7; i++) label(panel, x[i], 64, 82, FONT(18), MUTED, headers[i]);
    for (int i = 0; i < FLAT_STEPS; i++) {
        int y = 106 + i * 51;
        box(panel, 22, y - 12, 628, 1, 0, LINE);
        char buf[16];
        if (i < 6) {
            snprintf(buf, sizeof(buf), "B%d", i);
            label(panel, x[0], y, 85, FONT(22), WHITE, buf);
            label(panel, x[1], y, 85, FONT(22), ACCENT, step_name[i]);
            snprintf(buf, sizeof(buf), "#%02d", bus_pin[i]);
            label(panel, x[2], y, 90, FONT(22), WHITE, buf);
            snprintf(buf, sizeof(buf), "G%d", data_gpio[i]);
            label(panel, x[3], y, 88, FONT(22), WHITE, buf);
        } else {
            label(panel, x[0], y, 370, FONT(22), WHITE, i == 6 ? "ALL HIGH" : "ALL LOW");
        }
        snprintf(buf, sizeof(buf), "%02X", expected_code[i]);
        label(panel, x[4], y, 75, FONT(22), MUTED, buf);
        got[i] = label(panel, x[5], y, 80, FONT(22), WHITE, "--");
        verdict[i] = label(panel, x[6], y, 85, FONT(20), MUTED, "--");
    }
    label(root, 32, 1058, 660, FONT(22), ACCENT, "CLK    D10   >   #02   G16      /      40 MHz   falling");
    label(root, 32, 1097, 662, &ui_ja, MUTED, "GND   #01   電源を切り、テスターで導通を確認");
    live_button = box(base, 24, 1158, 336, 96, 20, ACCENT);
    lv_obj_add_flag(live_button, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(live_button, lv_color_hex(WHITE), LV_STATE_PRESSED);
    lv_obj_add_event_cb(live_button, touched, LV_EVENT_CLICKED, &live_button);
    lv_obj_t *live = label(live_button, 0, 0, 318, &ui_ja, BG, "LIVE   /   カラー受信");
    lv_obj_set_style_text_align(live, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(live);
    button = box(base, 376, 1158, 320, 96, 20, PANEL);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(button, lv_color_hex(WHITE), LV_STATE_PRESSED);
    lv_obj_add_event_cb(button, touched, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(button, touched, LV_EVENT_LONG_PRESSED, NULL);
    button_label = label(button, 0, 0, 312, &ui_ja, WHITE, "");
    lv_obj_set_style_text_align(button_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(button_label);
    restart_button = box(base,468,1158,228,96,20,0x163149);
    lv_obj_add_flag(restart_button, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(restart_button, lv_color_hex(0x31536b), LV_STATE_PRESSED);
    /* Long press, once. A short press or release cannot trigger power. */
    lv_obj_add_event_cb(restart_button, watch_tap, LV_EVENT_LONG_PRESSED,
                        (void *)(intptr_t)KEY_C5_RESTART);
    lv_obj_t *caption = label(restart_button,0,10,228,&ui_ja,WHITE,"C5 再起動");
    lv_obj_set_style_text_align(caption,LV_TEXT_ALIGN_CENTER,0);
    caption = label(restart_button,0,49,228,&ui_ja,ACCENT,"長押し");
    lv_obj_set_style_text_align(caption,LV_TEXT_ALIGN_CENTER,0);
    visible(restart_button,false);
    build_watch(base);
    build_start(base);
    full_tap = hit_area(base, 0, 0, PANEL_W, PANEL_H);
    lv_obj_add_event_cb(full_tap, video_touched, LV_EVENT_LONG_PRESSED, NULL);
    visible(full_tap, false);
}

static const char *advice(const bench_t *b)
{
    switch (b->fault) {
    case USB_MISSING: case USB_LOST: case USB_TX: case USB_OVERFLOW:
        return "USB-A と C5 の USB-C を確認してください。\nデータ通信対応ケーブルを使用します。";
    case STATUS_TIMEOUT: return "C5VRX-5 の T 応答を取得できません。\nファームの版と USB 接続を確認してください。";
    case WRONG_CLOCK: return "C5 の Clock Pin D10 を ON に設定し、\n再起動してから試験してください。";
    case REBOOT_C5: return "C5 に未反映の設定があります。\n再起動後に D10 設定を確認してください。";
    case C5_BUSY: return "C5 の処理中またはメニュー表示中です。\n終了してから再試験してください。";
    case NOT_IN_MENU: case WRONG_STEP: case STEP_TIMEOUT:
        return "DAC TEST の応答か順番が合いません。\nC5 の版と D3 設定を確認してください。";
    case WIRING: return "NG 行の TX と RX を比べてください。\n* は値の変動。電源を切って配線を確認。";
    case TUNE_FAILED: return "チャンネル変更を確認できません。\nC5 の版と USB-C ログを確認してください。";
    case DISPLAY_ERROR: return "映像表示を停止しました。\n電源を入れ直してください。";
    case WRONG_SOURCE: return "C5 の映像出力を確認できません。\nメニューを終了して再試験してください。";
    case POWER_ERROR: return "給電制御を確認できません。\nUSB を外し、電源を切ってください。";
    case STARTUP_ERROR: case WORKER_TIMEOUT:
        return "初期化または受信処理に失敗しました。\n電源を切り、USB-C ログを確認してください。";
    case RX_FAULT:
        switch (b->rx.result) {
        case RX_NO_CLK: case RX_STALL: case RX_RATE:
            return "D10 から #02 G16 へのクロックを確認。\nGND の導通と C5 の設定を確認してください。";
        case RX_VALUES:
            if (b->stream_verified) {
                const pattern_stats_t *s = &b->rx.pattern;
                if (!s->illegal_codes && !pattern_other_errors(s))
                    return "配線と 40 MHz・60 秒受信に合格。\n画像に差分あり。C5 の再描画色と一致。";
                return "配線と 40 MHz・60 秒受信に合格。\n画像に差分あり。USB-C ログを確認。";
            }
            return "テスト柄に差分があります。\nUSB-C ログを確認してください。";
        case RX_SYNC: case RX_NO_PATTERN:
            return "同期またはテスト柄が一致しません。\n配線を短くし、GND と波形を確認してください。";
        default: return "DMA の連続性を確認できません。\nUSB-C ログで遅延と欠落を確認してください。";
        }
    default: break;
    }
    switch (b->phase) {
    case PASSED: return "全 8 パターンと 60 秒の連続受信に合格。\nGND 単独の導通は別途確認してください。";
    case STOPPED: return "試験を停止しました。判定は未完了です。\n配線の変更前に電源を切ってください。";
    case CONNECT: case IDENTIFY: return "USB-A から給電中。C5 の起動を待ちます。\nClock Pin D10 の設定を照合します。";
    case OPENING: case CHECK_MENU: return "C5 の DAC TEST を開いています。\n試験中は C5 を操作しないでください。";
    case WAIT_STEP: case SETTLE: case MEASURE: case VERIFY_END:
        return b->step < FLAT_STEPS ?
            "各ビットと全線の固定値を順に照合中。\nTX は期待値、RX は最初の受信値です。" :
            "同期、階調、バーと DMA の連続性を検査中。\n受信レートは DMA の転送量から算出します。";
    default: return "LIVE は C5 の保存チャンネルを自動でカラー受信。\nTEST は配線と 40 MHz の連続受信を検査。";
    }
}

static void test_refresh(const bench_t *b, bool powered)
{
    const bool diff = b->stream_verified && b->fault == RX_FAULT && b->rx.result == RX_VALUES;
    uint32_t color = diff ? AMBER : b->phase == PASSED ? GREEN : b->phase == FAILED ? RED : ACCENT;
    update(power_label, b->fault == POWER_ERROR ? RED : powered ? AMBER : MUTED,
           "USB-A   %s", b->fault == POWER_ERROR ? "?" : powered ? "ON" : "OFF");
    update(phase, color, "%s", diff ? "RX OK / DAC DIFF" :
           b->phase == FAILED ? fault_name(b) : phase_name(b->phase));
    const rx_report_t *r = &b->rx;
    bool dynamic = b->step == PATTERN_STEP;
    unsigned ms = dynamic && b->phase != WAIT_STEP && b->phase != SETTLE ? r->elapsed_us / 1000 : 0;
    if (dynamic) update(progress, WHITE, "%u.%u / 60 s", ms / 1000, (ms / 100) % 10);
    else update(progress, WHITE, "%d / 8", b->completed);
    unsigned width = dynamic ? 628u * ms / 60000u : 628u * b->completed / 8u;
    lv_obj_set_width(fill, width > 628 ? 628 : width);
    lv_obj_set_style_bg_color(fill, lv_color_hex(color), 0);
    update(hint, WHITE, "%s", advice(b));
    if (r->avg_hz) {
        unsigned khz = (r->avg_hz + 500) / 1000;
        update(rate, rate_ok(r->avg_hz) ? WHITE : RED, "%u.%03u", khz / 1000, khz % 1000);
    } else update(rate, MUTED, "--.---");
    update(standard, ACCENT, "%s   /   %s", b->identified ? b->version : "C5VRX-5",
           pattern_name(r->pattern.standard));
    update(sample_count, WHITE, "%" PRIu64 " samples", r->samples);
    update(counts, WHITE, "H %" PRIu32 "    RAMP %" PRIu32 "    BAR %" PRIu32,
           r->pattern.hsync, r->pattern.ramps, r->pattern.bars);
    if (r->pattern.illegal_codes)
        update(diagnostic, RED, "DROP %" PRIu32 "   SYNC! %" PRIu32 "   ILLEGAL %" PRIu32 "   DIFF %" PRIu32,
               r->drops, r->pattern.sync_errors, r->pattern.illegal_codes, r->pattern.value_errors);
    else
        update(diagnostic, diff ? AMBER : MUTED,
               "DROP %" PRIu32 "    EOF! %" PRIu32 "    SYNC! %" PRIu32 "    DIFF %" PRIu32,
               r->drops, r->bad_eof, r->pattern.sync_errors, r->pattern.value_errors);
    if (b->failed_bits) update(table_summary, RED, "XOR   0x%02X", b->failed_bits);
    else if (b->completed == 8) update(table_summary, GREEN, "8 / 8   OK");
    else update(table_summary, MUTED, "B0 - B5");
    for (int i = 0; i < FLAT_STEPS; ++i) {
        const flat_t *f = &b->rows[i];
        if (i < b->completed) {
            update(got[i], f->bad_bits ? RED : WHITE, "%02X%s", f->first, f->varied_bits ? "*" : "");
            update(verdict[i], f->bad_bits ? RED : GREEN, "%s", f->bad_bits ? "NG" : "OK");
        } else {
            update(got[i], MUTED, "--");
            bool testing = b->step == i && bench_active(b);
            update(verdict[i], testing ? AMBER : MUTED, "%s", testing ? "..." : "--");
        }
    }
}

void screen_refresh(const bench_t *b, bool powered)
{
    bool active = bench_active(b);
    bool locked = b->fault == STARTUP_ERROR || b->fault == POWER_ERROR || b->fault == WORKER_TIMEOUT;
    bool watch = !locked && (b->phase == IDLE || b->watch.enabled);
    bool small = watch && active && b->watch.selected >= 0;
    bool test = !watch && b->mode == TEST_WIRING;
    visible(test_page,test);
    visible(view_page,!test && (!watch || small));
    visible(watch_page,watch);
    if (test) test_refresh(b,powered);
    else if (!watch || small) view_refresh(b,powered);
    if (watch) watch_refresh(b,powered,small);
    refresh_start(b,powered);
    if (watch && !active && b->watch.editing) refresh_editor(&b->watch);
    else if (editor) { lv_obj_delete(editor); editor = NULL; }
    button_action = locked ? 0 : active ? 'X' : 'S';
    bool wide = locked || active;
    bool home = !wide && !watch;
    static int previous = -1;
    bool can_restart = active && bench_can_restart(b);
    int state = button_action + (home ? 256 : 0) + (can_restart ? 512 : 0);
    if (previous == state) return;
    previous = state;
    visible(restart_button,can_restart);
    visible(live_button,!wide);
    visible(home_key,home);
    lv_obj_set_width(live_button, home ? 212 : 336);
    lv_obj_t *live = lv_obj_get_child(live_button,0);
    lv_obj_set_width(live,home ? 202 : 318);
    update(live, BG, "%s", home ? "LIVE" : "LIVE   /   カラー受信");
    lv_obj_set_x(button, wide ? 24 : home ? 484 : 376);
    lv_obj_set_width(button, can_restart ? 428 : wide ? 672 : home ? 212 : 320);
    lv_obj_set_width(button_label, home ? 202 : 312);
    lv_obj_set_style_bg_color(button, lv_color_hex(locked ? MUTED : active ? AMBER : PANEL), 0);
    update(button_label, wide ? BG : WHITE, "%s", locked ? "電源を切ってください" :
           active ? "STOP    /    停止" : home ? "TEST" : "TEST   /   配線試験\n長押しでテスト映像");
}
