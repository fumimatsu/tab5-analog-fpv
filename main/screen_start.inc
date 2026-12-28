/* The receiver's own splash is independent. This display follows the Tab5
 * controller's actual state, including recovery; never delay enumeration. */
#ifdef ESP_PLATFORM
#include "esp_app_desc.h"
#endif

static lv_obj_t *boot_shield, *boot_title, *boot_detail, *boot_source, *boot_steps[3];

static const char *firmware_version(void)
{
#ifdef ESP_PLATFORM
    return esp_app_get_description()->version;
#else
    return TAB5_PREVIEW_VERSION;
#endif
}

static lv_obj_t *centered(lv_obj_t *o, int x, int y, int w, const lv_font_t *font,
                          uint32_t color, const char *text)
{
    lv_obj_t *l = label(o,x,y,w,font,color,text);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
    return l;
}

static void build_start(lv_obj_t *base)
{
    boot_shield = box(base,0,0,720,1280,0,0x010914);
    lv_obj_set_style_bg_opa(boot_shield,LV_OPA_60,0);
    lv_obj_add_flag(boot_shield, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *card = box(boot_shield,48,320,624,528,24,0x14283b);
    lv_obj_set_style_border_width(card,2,0);
    lv_obj_set_style_border_color(card,lv_color_hex(0x38566c),0);
    const int bars[] = {14,30,42,26,12};
    for (int i=0; i<5; ++i)
        box(card,69+i*14,61-bars[i]/2,7,bars[i],4,trace_color[i%4]);
    label(card,153,36,468,FONT(48),WHITE,"MAD FPV Monitor");
    update(centered(card,0,106,620,FONT(22),MUTED,""),MUTED,
           "Tab5 v%s    /    GPL-3.0-only",firmware_version());
    boot_title = centered(card,0,182,620,&ui_ja,ACCENT,"");
    for (int i=0; i<3; ++i) boot_steps[i] = box(card,72+162*i,240,154,9,4,LINE);
    boot_detail = centered(card,0,282,620,&ui_ja,WHITE,"");
    box(card,56,354,510,1,0,0x355169);
    centered(card,0,389,620,FONT(24),MUTED,"C5VRX by Twotoz & contributors");
    boot_source = centered(card,0,441,620,FONT(20),MUTED,"");
    lv_obj_t *stop = chip(boot_shield,'X',24,1158,428,96,&ui_ja,"STOP    /    停止");
    chip_color(stop,AMBER,BG);
    lv_obj_add_event_cb(stop,watch_tap,LV_EVENT_LONG_PRESSED,(void *)(intptr_t)'X');
    visible(boot_shield,false);
}

static void toggle_credits(lv_event_t *event)
{
    lv_obj_t *page=lv_event_get_user_data(event);
    visible(page,lv_obj_has_flag(page,LV_OBJ_FLAG_HIDDEN));
}

/* Owned by the idle channel editor, so no modal state can leak into RX. */
static void build_credits(lv_obj_t *parent)
{
    lv_obj_t *open=box(parent,520,10,176,66,12,PANEL);
    centered(open,0,20,176,FONT(20),ACCENT,"LICENSES");
    lv_obj_t *page=box(parent,0,0,720,1280,0,BG);
    lv_obj_add_flag(page,LV_OBJ_FLAG_CLICKABLE);
    label(page,26,28,668,FONT(22),ACCENT,"TAB5    /    LICENSES");
    update(label(page,24,89,672,FONT(36),WHITE,""),WHITE,"MAD FPV Monitor   v%s",firmware_version());
    static const char *const groups[][2]={
        {"Tab5 app   /   GPL-3.0-only", "MAD FPV Monitor and WATCH4 additions"},
        {"C5VRX   /   GPL-3.0-only", "Twotoz and the C5VRX contributors\nWATCH4 is an unofficial extension."},
        {"Device support", "Espressif ESP-IDF and M5Stack drivers\nApache-2.0, CC0-1.0 and component notices"},
        {"LVGL   /   MIT", "LVGL Kft"},
        {"Type and symbols   /   OFL 1.1","Noto Sans JP, Montserrat and Font Awesome Free"}
    };
    for (unsigned i=0;i<sizeof(groups)/sizeof(groups[0]);++i) {
        lv_obj_t *block=box(page,24,174+i*162,672,146,15,PANEL);
        label(block,22,20,628,FONT(24),ACCENT,groups[i][0]);
        label(block,22,66,628,FONT(22),WHITE,groups[i][1]);
    }
    label(page,28,1028,664,FONT(20),MUTED,"Full notices in the package\nLICENSE   /   licenses/THIRD_PARTY.md");
    lv_obj_t *back=box(page,24,1144,672,106,15,ACCENT);
    centered(back,0,36,672,&ui_ja,BG,"戻る");
    lv_obj_add_flag(open,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(back,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(open,toggle_credits,LV_EVENT_SHORT_CLICKED,page);
    lv_obj_add_event_cb(back,toggle_credits,LV_EVENT_SHORT_CLICKED,page);
    visible(page,false);
}

static void refresh_start(const bench_t *b, bool powered)
{
    bool pause = b->phase == POWER_WAIT;
    bool identify = b->phase == IDENTIFY && b->watch.selected < 0;
    bool show = b->watch.enabled && (pause || b->phase == CONNECT || identify);
    visible(boot_shield,show);
    if (!show) return;
    uint32_t now = b->watch.now;
    int32_t left = (int32_t)((pause ? b->deadline : b->powered_at+C5_ENUM_MS) - now);
    int stage = pause ? -1 : identify ? 2 : left > 0 ? 0 : 1;
    for (int i=0; i<3; ++i) {
        lv_color_t c = lv_color_hex(i<=stage ? ACCENT : LINE);
        if (!lv_color_eq(c,lv_obj_get_style_bg_color(boot_steps[i],0)))
            lv_obj_set_style_bg_color(boot_steps[i],c,0);
    }
    update(boot_title,ACCENT,"%s",pause ? "C5 を再起動中" : identify ?
           "C5 の応答を確認中" : stage ? "USB 接続中" : "C5 を起動中");
    if (pause || stage == 0)
        update(boot_detail,WHITE,pause ? "給電の再開まで   %d 秒" : "USB の認識開始まで   %d 秒",
               left > 0 ? (int)((left+999)/1000) : 0);
    else update(boot_detail,WHITE,"%s",identify ? "WATCH4 と D10 を確認しています。" :
                "USB で C5 を検出しています。");
    if (b->recovery_cause != NONE)
        update(boot_source,AMBER,"RETRY  1/1    /    %s",fault_label(b->recovery_cause));
    else update(boot_source,MUTED,"WATCH4   /   UNOFFICIAL    /    USB-A  %s",powered ? "ON":"OFF");
}
