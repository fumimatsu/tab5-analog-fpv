/* Included by screen.c so the live video area and its touch handling are
 * shared. History is stored by the receiver. LVGL reads only this snapshot. */
static lv_obj_t *watch_page, *watch_head, *watch_power, *watch_state, *watch_help;
static lv_obj_t *watch_tip, *watch_rate, *watch_age, *watch_mode, *watch_setup;
static lv_obj_t *auto_key, *monitor_key, *wf_key, *home_key;
static lv_obj_t *editor, *editor_note, *editor_slot[4], *editor_channel[W4_CHANNELS], *editor_save;
static const uint32_t trace_color[4] = {0x52e7d1, 0x75baff, 0xffbc61, 0xe49bf7};
typedef struct {
    lv_obj_t *panel, *name, *freq, *signal, *indicator, *plot, *path, *marker;
    lv_point_precise_t xy[WATCH_HISTORY];
} card_t;
static card_t cards[W4_SLOTS];

static void watch_tap(lv_event_t *e)
{
    int key = (int)(intptr_t)lv_event_get_user_data(e);
    if (key >= KEY_PIN && key < KEY_PIN + W4_SLOTS && lv_indev_active()) {
        /* Leave a quiet margin around the four large station cards. */
        lv_area_t box;
        lv_point_t p;
        lv_obj_get_coords(lv_event_get_target(e), &box);
        lv_indev_get_point(lv_indev_active(), &p);
        if (p.x < box.x1+12 || p.x > box.x2-12 || p.y < box.y1+12 || p.y > box.y2-12) return;
    }
    if (on_key) on_key(key);
}

static void link_key(lv_obj_t *o, int key)
{
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o, watch_tap, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)key);
    lv_obj_set_style_bg_color(o, lv_color_hex(0x31536b), LV_STATE_PRESSED);
}

static lv_obj_t *chip(lv_obj_t *parent, int key, int x, int y, int w, int h,
                      const lv_font_t *font, const char *text)
{
    lv_obj_t *o = box(parent,x,y,w,h,15,PANEL);
    link_key(o,key);
    lv_obj_t *l = label(o, 0, 0, w-4, font, WHITE, text);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
    return o;
}

static void chip_color(lv_obj_t *o, uint32_t bg, uint32_t fg)
{
    if (!lv_color_eq(lv_color_hex(bg), lv_obj_get_style_bg_color(o, LV_PART_MAIN)))
        lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_t *l = lv_obj_get_child(o,0);
    if (!lv_color_eq(lv_color_hex(fg), lv_obj_get_style_text_color(l, LV_PART_MAIN)))
        lv_obj_set_style_text_color(l, lv_color_hex(fg), 0);
}

#include "screen_start.inc"
#include "screen_waterfall.inc"

static void build_watch(lv_obj_t *base)
{
    watch_page = box(base,0,0,720,1147,0,BG);
    lv_obj_set_style_bg_opa(watch_page, LV_OPA_TRANSP, 0);
    box(watch_page,0,660,720,487,0,BG);
    watch_head = box(watch_page,0,0,720,660,0,BG);
    label(watch_head,26,25,462,FONT(22),ACCENT,"TAB5    /    ANALOG FPV");
    watch_power = right(watch_head,482,25,210,FONT(20),MUTED);
    label(watch_head,22,70,420,FONT(48),WHITE,"4CH WATCH");
    watch_state = right(watch_head,432,92,258,FONT(24),ACCENT);
    watch_help = label(watch_head,28,151,664,&ui_ja,MUTED,"");
    watch_rate = label(watch_page,27,831,662,FONT(22),MUTED,"");
    watch_tip = label(watch_page,27,885,666,&ui_ja,WHITE,"");
    watch_age = right(watch_page,351,666,340,FONT(18),MUTED);
    watch_mode = label(watch_page,27,664,313,FONT(20),WHITE,"");
    for (int i = 0; i < W4_SLOTS; ++i) {
        card_t *c = &cards[i];
        c->panel = box(watch_page,0,0,328,286,18,PANEL);
        link_key(c->panel, KEY_PIN+i);
        c->name = label(c->panel,17,14,76,FONT(32),trace_color[i],"");
        c->freq = label(c->panel,93,23,150,FONT(20),WHITE,"");
        c->signal = right(c->panel,244,18,65,FONT(24),WHITE);
        c->plot = box(c->panel,16,63,296,160,8,0x0a1a29);
        for (unsigned k = 1; k <= 3; ++k)
            box(c->plot,0,0,296,1,0,LINE);
        c->path = lv_line_create(c->plot);
        lv_obj_remove_flag(c->path, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_line_color(c->path, lv_color_hex(trace_color[i]), 0);
        lv_obj_set_style_line_rounded(c->path, true, 0);
        lv_obj_set_style_line_width(c->path, 3, 0);
        c->marker = box(c->plot,283,0,9,9,5,trace_color[i]);
        c->indicator = label(c->panel,18,236,290,FONT(18),MUTED,"");
    }
    auto_key = chip(watch_page, KEY_WATCH,24,1004,202,120,FONT(28),"AUTO");
    monitor_key = chip(watch_page, KEY_MONITOR,240,1004,268,120,FONT(24),"4CH MONITOR");
    wf_key = chip(watch_page, KEY_WF,522,1004,174,120,FONT(22),"WATERFALL");
    watch_setup = chip(watch_page, KEY_EDIT,522,1004,174,120,&ui_ja,"局の設定");
    home_key = chip(base, KEY_HOME,250,1158,220,96,FONT(22),"4CH WATCH");
    visible(home_key,false);
    visible(watch_page,false);
}

static void build_editor(lv_obj_t *base)
{
    editor = box(base,0,0,720,1280,0,BG);
    lv_obj_add_flag(editor, LV_OBJ_FLAG_CLICKABLE);
    label(editor,26,23,655,FONT(22),ACCENT,"4CH WATCH    /    CHANNELS");
    label(editor,25,77,672,&ui_ja,WHITE,"変更する枠を選んで、下の局をタップします。");
    for (unsigned i = 0; i < W4_SLOTS; ++i)
        editor_slot[i] = chip(editor,KEY_SLOT+i,24+i*171,139,159,126,FONT(24),"");
    for (unsigned i = 0; i < W4_CHANNELS; ++i) {
        char name[3], caption[24];
        watch_name(i,name);
        snprintf(caption,sizeof(caption),"%s\n%d",name,watch_mhz(i));
        editor_channel[i] = chip(editor,KEY_CHANNEL+i,24+(i%8)*85,303+(i/8)*108,77,100,FONT(20),caption);
    }
    editor_note = label(editor,28,989,666,&ui_ja,WHITE,"");
    chip(editor,KEY_CANCEL,24,1144,213,106,&ui_ja,"戻る");
    chip(editor,KEY_DEFAULTS,250,1144,213,106,&ui_ja,"初期の４局");
    editor_save = chip(editor,KEY_SAVE,476,1144,220,106,&ui_ja,"保存");
    build_credits(editor);
}

static void refresh_editor(const watch_t *w)
{
    if (!editor) build_editor(lv_screen_active());
    for (unsigned i = 0; i < W4_SLOTS; ++i) {
        char name[3];
        watch_name(w->draft[i], name);
        chip_color(editor_slot[i], i == w->cursor ? trace_color[i] : PANEL, BG);
        update(lv_obj_get_child(editor_slot[i],0),i == w->cursor ? BG : trace_color[i],
               "%u    %s\n%d", i+1, name, watch_mhz(w->draft[i]));
    }
    for (unsigned j = 0; j < W4_CHANNELS; ++j) {
        bool picked = w->draft[w->cursor] == j, taken = false;
        for (unsigned k = 0; k < W4_SLOTS; ++k)
            if (k != w->cursor && watch_mhz(w->draft[k]) == watch_mhz(j)) taken = true;
        chip_color(editor_channel[j],picked ? trace_color[w->cursor] : PANEL,
                   picked ? BG : taken ? AMBER : WHITE);
    }
    bool ok = watch_valid(w->draft);
    chip_color(editor_save, ok ? ACCENT : LINE, ok ? BG : MUTED);
    update(editor_note, !ok || w->config == CFG_STORAGE ? RED : MUTED, "%s",
           !ok ? "同じ周波数の局があります。\n別の周波数に変更してください。" :
           w->config == CFG_STORAGE ? "保存エラー。前の設定を使用しています。" :
           "数字は周波数（MHz）。黄色は他の枠で使用中です。\n保存先は Tab5 本体です。");
}

static void card_trace(card_t *c, const watch_t *w, unsigned i, bool small)
{
    int h = small ? 47 : 156;
    lv_obj_set_height(c->plot, h);
    for (int k = 0; k < 3; ++k)
        lv_obj_set_y(lv_obj_get_child(c->plot,k), (k+1)*h/4);
    for (int k = 0; k < WATCH_HISTORY; ++k) {
        unsigned at = (w->step + k) % WATCH_HISTORY;
        c->xy[k].x = 7 + k*281/(WATCH_HISTORY-1);
        c->xy[k].y = h-7 - w->history[i][at]*(h-14)/100;
    }
    lv_line_set_points(c->path, c->xy, WATCH_HISTORY);
    lv_obj_set_pos(c->marker, 284, (int)c->xy[WATCH_HISTORY-1].y-4);
    lv_obj_invalidate(c->plot);
}

static void watch_refresh(const bench_t *b, bool powered, bool small)
{
    const watch_t *w = &b->watch;
    bool active = bench_active(b);
    bool failed = b->phase == FAILED;
    bool scan = b->phase == WATCHING;
    bool pinned = w->mode == WATCH_FIXED;
    bool monitor = w->mode == WATCH_MONITOR;
    bool wf = active && w->mode == WATCH_WATERFALL;
    visible(wf_key,active);
    refresh_waterfall(b,wf,small);
    update(lv_obj_get_child(wf_key,0),wf && !small ? BG : WHITE,"%s",
           wf && small ? "BACK / WF" : "WATERFALL");
    chip_color(wf_key,wf && !small ? ACCENT : PANEL,wf && !small ? BG : WHITE);
    visible(watch_head,!small && !wf);
    visible(watch_age,small && !wf);
    visible(watch_mode,small && !wf);
    bool booting = b->phase==POWER_WAIT || b->phase==CONNECT || (b->phase==IDENTIFY && !small);
    visible(watch_rate,!small && !wf && !booting);
    visible(watch_help,!booting);
    visible(watch_tip,!small && !wf);
    visible(watch_setup,!active);
    update(watch_power, powered ? AMBER : MUTED, "USB-A   %s", powered ? "ON" : "OFF");
    bool adjusting = w->busy || w->deferrals;
    bool waiting = scan && (adjusting || w->retries);
    const bool cooling = b->phase == POWER_WAIT;
    const bool connecting = b->phase == CONNECT;
    const bool starting = cooling || connecting || b->phase == IDENTIFY;
    const bool recovery = starting && b->recovery_cause != NONE;
    update(watch_state, failed ? RED : waiting ? AMBER : scan ? GREEN : active ? AMBER : MUTED, "%s",
           failed ? fault_name(b) : waiting ? adjusting ? "C5 BUSY" : "RETRY" :
           scan ? w->tuning ? "TUNING" : "SCANNING" :
           cooling ? "RESTARTING" : connecting ? "STARTING" :
           active ? phase_name(b->phase) : b->phase == STOPPED ? "STOPPED" : "READY");
    int32_t remain = (int32_t)((cooling ? b->deadline : b->powered_at + C5_ENUM_MS) - w->now);
    if (cooling || (connecting && remain > 0))
        update(watch_help, ACCENT, cooling ? "C5 の給電を再開するまで   %d 秒" :
               "C5 を起動中。USB の認識開始まで   %d 秒", remain > 0 ? (int)((remain+999)/1000) : 0);
    else update(watch_help, MUTED, "%s", failed ? "C5 の給電を停止しました。" :
                scan ? "波形をタップすると、その局を受信します。" :
                connecting ? "USB で C5 を検出しています。" :
                powered ? "C5 の応答を確認しています。" :
                "４局から映像を自動選局。局をタップして固定もできます。");
    if (small) {
        update(watch_mode, pinned ? AMBER : GREEN,"%s",pinned ? "FIXED  /  1CH" : "AUTO  /  VIDEO");
        unsigned ago = (w->now-w->last_round)/1000;
        if (w->rounds) update(watch_age, MUTED, "HOLD    %u s", ago);
        else update(watch_age, MUTED, "MANUAL");
    }
    if (failed)
        update(watch_rate, RED, "%s", b->fault == WATCH_FIRMWARE ? "C5VRX-5    /    WATCH4 REQUIRED" : fault_name(b));
    else if (recovery) update(watch_rate, AMBER, "C5   /   RETRY  1 of 1    /    %s",
                              fault_label(b->recovery_cause));
    else if (starting)
        update(watch_rate, ACCENT, "%s   /   C5", pinned ? "FIXED" : monitor ? "4CH MONITOR" : "AUTO");
    else if (w->rounds)
        update(watch_rate,MUTED,"SWEEPS   %u      LAST   %u ms      /      %s",
               (unsigned)w->rounds,(unsigned)w->interval,scan && !waiting ? "LIVE" : "HOLD");
    else update(watch_rate, ACCENT, "%s", w->config == CFG_SAVED ? "CHANNELS SAVED" :
                w->config == CFG_DEFAULTS ? "PRESET    /    4 CHANNELS" : "TAB5    /    4 CHANNELS");
    const char *tip =
        failed && b->fault == WATCH_FIRMWARE ?
        "４局用の C5 ファームが必要です。\n標準版は LIVE で保存局を受信できます。" :
        failed && b->fault == WRONG_CLOCK ?
        "C5 の Clock Pin D10 を確認してください。\n設定を有効にしてから AUTO で再開します。" :
        failed ? "USB ケーブルと C5 を確認してください。\nAUTO で再試行できます。" :
        recovery ? "C5 だけを再起動しています。\n再試行をやめるには STOP を押します。" :
        starting && !pinned && !monitor ?
        "C5 の起動後、自動で４局を巡回します。\n局の変更は STOP → 局の設定 から。" :
        starting ? "起動後に選んだモードで受信を始めます。\n局の変更は STOP → 局の設定 から。" :
        w->config == CFG_STORAGE || w->config == CFG_INVALID ?
        "保存済みの局を読み込めません。\n表示中の４局で受信します。" :
        !active ? "AUTO は映像が出た局へ自動で切り替えます。\n4CH MONITOR は波形のみを表示します。" :
        monitor ? "信号の強さを表示中。映像に自動で切り替えません。\n局をタップすると、その局に固定します。" :
        "２周続けて映像を検出した局の同期を確認します。\n複数の局があるときは表示順に選びます。";
    update(watch_tip, failed ? AMBER : WHITE, "%s",tip);
    static int was_small = -1;
    static unsigned displayed_round = UINT32_MAX;
    bool refresh = displayed_round != w->rounds || was_small != (int)small;
    for (unsigned i = 0; i < W4_SLOTS; ++i) {
        card_t *c = &cards[i];
        visible(c->panel,!wf);
        if (wf) continue;
        if (was_small != (int)small) {
            lv_obj_set_pos(c->panel,24+(i%2)*344,(small ? 700 : 213)+(i/2)*(small ? 143 : 299));
            lv_obj_set_height(c->panel, small ? 132 : 283);
            visible(c->indicator,!small);
        }
        bool selected = small && w->selected == (int)i;
        bool candidate = w->streak[i] != 0;
        uint32_t bg = selected ? 0x183c49 : PANEL;
        if (!lv_color_eq(lv_color_hex(bg),lv_obj_get_style_bg_color(c->panel,LV_PART_MAIN)))
            lv_obj_set_style_bg_color(c->panel,lv_color_hex(bg),0);
        char name[3];
        watch_name(w->id[i],name);
        update(c->name,trace_color[i],"%s",name);
        update(c->freq,selected ? WHITE : MUTED,"%d MHz",watch_mhz(w->id[i]));
        if (w->rounds) update(c->signal,candidate ? GREEN : WHITE,"%d",w->level[i]);
        else update(c->signal,MUTED,"--");
        if (!small)
            update(c->indicator,candidate ? GREEN : MUTED,"%s",
                   !w->rounds ? "STANDBY" : w->streak[i] == 2 ? "VIDEO" :
                   candidate ? "CHECKING" : "SIGNAL LEVEL");
        if (refresh) card_trace(c,w,i,small);
    }
    was_small = wf ? -1 : (int)small;
    displayed_round = w->rounds;
    chip_color(auto_key,!active || w->mode == WATCH_AUTO ? ACCENT : PANEL,
               !active || w->mode == WATCH_AUTO ? BG : WHITE);
    chip_color(monitor_key,active && monitor ? ACCENT : PANEL,active && monitor ? BG : WHITE);
}
