/* Each receiver reply contains four discrete measurements. Keep a small
 * LVGL-owned snapshot and invalidate only columns that actually changed. */
static struct {
    lv_obj_t *top, *pages[WF_ALL+1], *grid, *state, *foot, *progress, *legend;
    lv_obj_t *live, *signal, *plot, *sync, *lines, *route;
    uint8_t id[W4_CHANNELS], row[WF_ROWS][W4_CHANNELS], level[W4_CHANNELS], hits[W4_CHANNELS];
    uint8_t rf[LIVE_RF_SAMPLES], rf_count;
    unsigned page, first, columns, bands;
    int selected;
    bool compact;
} waterfall;
static uint32_t heat_color(unsigned level)
{
    static const uint32_t stops[] = {
        0x122863,0x155bcc,0x00bde7,0x22daa1,0xa1e745,0xffdb37,0xff852f,0xee3445
    };
    unsigned pos = level*7, k = pos/100, frac = pos%100;
    if (k >= 7) return stops[7];
    uint32_t a = stops[k], b = stops[k+1], result = 0;
    for (int shift=0; shift<24; shift+=8)
        result |= (((a>>shift & 255)*(100-frac)+(b>>shift & 255)*frac)/100)<<shift;
    return result;
}

static void wf_text(lv_layer_t *layer, int x, int y, int width, const lv_font_t *font,
                    uint32_t color, const char *text)
{
    lv_area_t area = {x,y,x+width-1,y+lv_font_get_line_height(font)-1};
    if (area.y1>layer->_clip_area.y2 || area.y2<layer->_clip_area.y1) return;
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font=font;
    d.text=text;
    d.text_local=1;
    d.align=LV_TEXT_ALIGN_CENTER;
    d.color=lv_color_hex(color);
    lv_draw_label(layer,&d,&area);
}


static void wf_rect(lv_layer_t *layer, int x, int y, int width, int height, uint32_t color)
{
    lv_area_t a={x,y,x+width-1,y+height-1};
    if (a.y1>layer->_clip_area.y2 || a.y2<layer->_clip_area.y1 ||
        a.x1>layer->_clip_area.x2 || a.x2<layer->_clip_area.x1) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color=lv_color_hex(color);
    d.bg_opa=LV_OPA_COVER;
    lv_draw_rect(layer,&d,&a);
}

/* The text stays legible on both dark blue and bright yellow cells. */
static void wf_header(lv_layer_t *layer, int x, int y, unsigned i, const char *name)
{
    unsigned v=waterfall.level[i];
    bool fresh=v!=WF_EMPTY;
    uint32_t bg=fresh ? heat_color(v) : 0x1b2b3a;
    uint32_t fg=!fresh ? MUTED : v<24 || v>=96 ? WHITE : 0x03101f;
    wf_rect(layer,x+2,y,80,26,bg);
    if (!fresh) {
        wf_text(layer,x+2,y+1,80,FONT(20),fg,name);
    } else {
        char number[5];
        snprintf(number,sizeof(number),"%u",v);
        wf_text(layer,x+3,y+1,38,FONT(20),fg,name);
        wf_text(layer,x+40,y+2,41,FONT(18),fg,number);
    }
    for (int k=0;k<WF_HITS;++k)
        wf_rect(layer,x+2+27*k,y+28,25,4,k<waterfall.hits[i] ? GREEN : LINE);
}

static void wf_draw(lv_event_t *event)
{
    lv_layer_t *layer=lv_event_get_layer(event);
    lv_area_t bounds;
    lv_obj_get_coords(waterfall.grid,&bounds);
    bool all=waterfall.bands>1;
    int width=672/waterfall.columns;
    int band_h=lv_area_get_height(&bounds)/waterfall.bands;
    int bar_h=all ? 3 : 22;
    for (unsigned band=0;band<waterfall.bands;++band) {
        int top=bounds.y1+band*band_h;
        if (top>layer->_clip_area.y2 || top+band_h<=layer->_clip_area.y1) continue;
        for (unsigned col=0;col<waterfall.columns;++col) {
            int i=waterfall.first+band*waterfall.columns+col;
            int left=bounds.x1+col*width;
            if (left>layer->_clip_area.x2 || left+width<=layer->_clip_area.x1) continue;
            char name[3], buf[16];
            watch_name(waterfall.id[i],name);
            if (waterfall.compact) {
                bool chosen=waterfall.selected==i;
                wf_rect(layer,left+2,top,width-4,band_h,chosen ? ACCENT : PANEL);
                wf_text(layer,left,top+12,width,FONT(28),chosen ? BG : WHITE,name);
                snprintf(buf,sizeof(buf),"%d",watch_mhz(waterfall.id[i]));
                wf_text(layer,left,top+51,width,FONT(20),chosen ? BG : MUTED,buf);
                continue;
            }
            if (all) {
                wf_header(layer,left,top,i,name);
            } else {
                wf_text(layer,left,top+3,width,FONT(28),WHITE,name);
                snprintf(buf,sizeof(buf),"%d",watch_mhz(waterfall.id[i]));
                wf_text(layer,left,top+40,width,FONT(20),MUTED,buf);
                if (waterfall.row[0][i]!=WF_EMPTY)
                    snprintf(buf,sizeof(buf),"%u",waterfall.row[0][i]);
                else strcpy(buf,"--");
                wf_text(layer,left,top+77,width,FONT(24),ACCENT,buf);
            }
            for (int age=0;age<WF_ROWS;++age) {
                int y=top+band_h-(all ? 2 : 4)-(age+1)*bar_h;
                uint8_t v=waterfall.row[age][i];
                uint32_t color=v!=WF_EMPTY ? heat_color(v) : age%4 ? PANEL : 0x162d41;
                wf_rect(layer,left+2,y,width-4,bar_h,color);
            }
        }
    }
}

/* A bar represents one new, channel-checked C5 status report. The 250 ms
 * label refresh never creates samples or assigns a time scale to the chart. */
static void wf_rf_plot(lv_event_t *event)
{
    lv_layer_t *layer=lv_event_get_layer(event);
    lv_area_t b;
    lv_obj_get_coords(waterfall.plot,&b);
    int bottom=b.y2-3;
    for (unsigned i=0;i<3;++i)
        wf_rect(layer,b.x1,b.y1+23+i*22,lv_area_get_width(&b),1,LINE);
    for (unsigned j=0;j<waterfall.rf_count;++j) {
        unsigned value=waterfall.rf[j];
        int height=2+(int)value*84/100;
        int left=b.x1+3+15*(LIVE_RF_SAMPLES-waterfall.rf_count+j);
        wf_rect(layer,left,bottom-height+1,11,height,j+1==waterfall.rf_count ? GREEN : 0x2ea6b9);
    }
}

static void wf_touch(lv_event_t *e)
{
    (void)e;
    if (!on_key || !lv_indev_active()) return;
    lv_point_t pt;
    lv_indev_get_point(lv_indev_active(),&pt);
    lv_area_t area;
    lv_obj_get_coords(waterfall.grid,&area);
    if (pt.x<area.x1 || pt.x>area.x2 || pt.y<area.y1 || pt.y>area.y2) return;
    unsigned col=(pt.x-area.x1)*waterfall.columns/672;
    unsigned band=(pt.y-area.y1)*waterfall.bands/lv_area_get_height(&area);
    unsigned i=waterfall.first+band*waterfall.columns+col;
    on_key(KEY_WF_TUNE + waterfall.page*W4_CHANNELS + i);
}

static void build_waterfall(void)
{
    lv_obj_t *top=waterfall.top=box(watch_page,0,0,720,990,0,BG);
    label(top,24,20,384,FONT(20),ACCENT,"TAB5    /    ANALOG FPV");
    label(top,22,57,391,FONT(48),WHITE,"WATERFALL");
    waterfall.state=right(top,396,78,300,FONT(22),GREEN);
    static const char *const filters[]={"4CH","R","A","B","E","F","L","ALL"};
    for (unsigned i=0;i<=WF_ALL;++i)
        waterfall.pages[i]=chip(top,KEY_WF_PAGE+i,24+i*85,133,77,85,FONT(22),filters[i]);
    label(top,24,898,246,FONT(18),MUTED,"LEVEL    0");
    for (int i=0;i<64;++i)
        box(top,126+5*i,901,5,16,0,heat_color(i*100/63));
    label(top,457,898,54,FONT(18),MUTED,"100");
    update(right(top,520,898,174,FONT(18),ACCENT),ACCENT,"LATEST   " LV_SYMBOL_DOWN);
    waterfall.foot=label(top,24,942,672,&ui_ja,WHITE,"");
    waterfall.legend=box(top,24,935,285,44,0,BG);
    for (int k=0;k<WF_HITS;++k)
        box(waterfall.legend,2+27*k,16,25,5,0,GREEN);
    label(waterfall.legend,97,5,182,FONT(20),MUTED,"VIDEO HITS");
    waterfall.progress=right(top,309,941,386,FONT(20),WHITE);

    /* The single receiver remains tuned. Leave one row for fast channel
     * changes and use the rest for measurements from this channel only. */
    waterfall.live=box(watch_page,0,660,720,218,0,BG);
    lv_obj_t *rf=box(waterfall.live,24,14,407,186,16,PANEL);
    label(rf,21,23,182,FONT(20),MUTED,"RF LEVEL");
    waterfall.signal=right(rf,178,15,208,FONT(28),ACCENT);
    waterfall.plot=box(rf,21,70,365,94,0,0x0a1a29);
    lv_obj_add_event_cb(waterfall.plot,wf_rf_plot,LV_EVENT_DRAW_MAIN,NULL);
    lv_obj_t *sync=box(waterfall.live,445,14,251,186,16,PANEL);
    waterfall.sync=centered(sync,0,20,251,FONT(22),GREEN,"");
    waterfall.lines=centered(sync,0,69,251,FONT(32),WHITE,"");
    waterfall.route=centered(sync,0,129,251,FONT(18),MUTED,"H-SYNC LINES");

    waterfall.grid=box(watch_page,24,236,672,648,0,BG);
    lv_obj_add_flag(waterfall.grid,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(waterfall.grid,wf_draw,LV_EVENT_DRAW_MAIN,NULL);
    lv_obj_add_event_cb(waterfall.grid,wf_touch,LV_EVENT_SHORT_CLICKED,NULL);
    visible(waterfall.grid,false);
    visible(waterfall.live,false);
    visible(top,false);
}

static void wf_live(const bench_t *b)
{
    const monitor_stats_t *m=&b->monitor;
    bool locked=b->phase==MEASURE && m->locked;
    unsigned n=b->phase==MEASURE && b->watch.now-m->last_beat<=LIVE_RF_TIMEOUT_MS ?
        m->rf_count : 0;
    if (n) update(waterfall.signal,ACCENT,"%u / 100",m->rf[n-1]);
    else update(waterfall.signal,MUTED,"-- / 100");
    if (n!=waterfall.rf_count || memcmp(waterfall.rf,m->rf,n)) {
        waterfall.rf_count=n;
        memcpy(waterfall.rf,m->rf,n);
        lv_obj_invalidate(waterfall.plot);
    }
    update(waterfall.sync,locked ? GREEN : AMBER,"%s",locked ? "SYNC LOCK" :
           b->phase==MEASURE ? "NO SYNC" : "TUNING");
    unsigned rows=m->signal.rows, missing=m->signal.missing;
    if (locked && rows && missing<=rows)
        update(waterfall.lines,missing ? AMBER : WHITE,"%u / %u",rows-missing,rows);
    else update(waterfall.lines,MUTED,"-- / --");
}

static void refresh_waterfall(const bench_t *b, bool show, bool small)
{
    if (!waterfall.top && !show) return;
    if (!waterfall.top) build_waterfall();
    bool entering=lv_obj_has_flag(waterfall.grid,LV_OBJ_FLAG_HIDDEN);
    visible(waterfall.top,show && !small);
    visible(waterfall.grid,show);
    visible(waterfall.live,show && small);
    if (!show) return;
    const watch_t *w=&b->watch;
    const waterfall_t *wf=&w->wf;
    bool all=wf->page==WF_ALL;
    bool layout=entering || small!=waterfall.compact || wf->page!=waterfall.page;
    if (layout) {
        for (unsigned i=0;i<=WF_ALL;++i)
            chip_color(waterfall.pages[i],wf->page==i ? ACCENT : PANEL,wf->page==i ? BG : WHITE);
        waterfall.compact=small;
        waterfall.page=wf->page;
        waterfall.columns=wf->page==WF_SAVED ? 4 : 8;
        waterfall.bands=!small && all ? 6 : 1;
        lv_obj_set_y(waterfall.grid,small ? 885 : 236);
        lv_obj_set_height(waterfall.grid,small ? 96 : 648);
        visible(waterfall.legend,all);
        visible(waterfall.progress,all);
        visible(waterfall.foot,!all);
        for (unsigned i=0;i<wf_width(wf->page);++i) waterfall.id[i]=wf_channel(w,i);
    }
    if (small) {
        wf_live(b);
        int chosen=-1;
        for (unsigned i=0;i<wf_width(wf->page);++i)
            if (wf_channel(w,i)==watch_channel(w,w->selected)) chosen=(int)i;
        waterfall.first=all && chosen>=0 ? chosen/8*8 : 0;
        if (layout || chosen!=waterfall.selected) lv_obj_invalidate(waterfall.grid);
        waterfall.selected=chosen;
        return;
    }
    waterfall.first=0;
    waterfall.selected=-1;
    int peak=-1;
    lv_area_t bounds;
    lv_obj_get_coords(waterfall.grid,&bounds);
    for (unsigned i=0;i<wf_width(wf->page);++i) {
        const watch_reading_t *v=all ? watch_recent(w,i) : NULL;
        uint8_t level=v ? v->level : WF_EMPTY;
        uint8_t hits=v ? v->hits : 0;
        bool changed=waterfall.level[i]!=level || waterfall.hits[i]!=hits;
        waterfall.level[i]=level;
        waterfall.hits[i]=hits;
        if (v && level && (peak<0 || level>waterfall.level[peak] ||
            (level==waterfall.level[peak] && hits>waterfall.hits[peak]))) peak=(int)i;
        for (unsigned age=0;age<WF_ROWS;++age) {
            uint8_t cell=wf_sample(wf,i,age);
            if (waterfall.row[age][i]!=cell) changed=true;
            waterfall.row[age][i]=cell;
        }
        if (!layout && changed) {
            int x=bounds.x1+i%waterfall.columns*(672/waterfall.columns);
            int y=bounds.y1+i/waterfall.columns*(648/waterfall.bands);
            lv_area_t a={x,y,x+672/(int)waterfall.columns-1,y+648/(int)waterfall.bands-1};
            lv_obj_invalidate_area(waterfall.grid,&a);
        }
    }
    if (layout) lv_obj_invalidate(waterfall.grid);
    if (w->busy || w->deferrals || w->retries || w->tuning)
        update(waterfall.state,AMBER,"%s",w->tuning ? "TUNING" : w->retries ? "RETRY" : "C5 BUSY");
    else if (all && peak>=0) {
        char name[3];
        watch_name(peak,name);
        update(waterfall.state,ACCENT,"PEAK    %s    %u",name,waterfall.level[peak]);
    } else if (all)
        update(waterfall.state,MUTED,"PEAK    --");
    else if (wf->used)
        update(waterfall.state,GREEN,"%u ms   /   %u CH",(unsigned)wf->elapsed,wf_width(wf->page));
    else update(waterfall.state,ACCENT,"SCAN    %u / %u",wf->offset,wf_width(wf->page));
    if (all) {
        unsigned done=wf->offset ? wf->offset : wf->lines ? W4_CHANNELS : 0;
        if (wf->used) update(waterfall.progress,WHITE,"SCAN   %u / 48      %u ms",done,(unsigned)wf->elapsed);
        else update(waterfall.progress,WHITE,"SCAN   %u / 48",done);
    } else update(waterfall.foot,WHITE,"局をタップして固定受信   /   %u 行   /   %u 局   (MHz)",wf->used,wf_width(wf->page));
}
