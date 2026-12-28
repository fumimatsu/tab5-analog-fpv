#include "bench.h"
#include "check.h"
#include "touch_guard.h"
#include <string.h>

static const uint8_t ids[] = {25, 24, 34, 36};

static void packet_test(void)
{
    char packet[W4_PACKET];
    uint8_t channels[4];
    watch_defaults(channels);
    CHECK(watch_valid(channels) && !memcmp(channels, ids, sizeof(ids)));
    for (unsigned k = 0; k < W4_CHANNELS; ++k) {
        channels[0] = k;
        for (unsigned n = 1; n <= 4; n += 3) {
            unsigned len = w4_encode(packet,k%32,channels,n);
            CHECK(len && len < W4_PACKET && packet[0] == ':' && packet[len-1] == '\n');
            unsigned cmd = (unsigned)w4_decode(packet+1,len-2);
            CHECK(cmd & W4_COMMAND);
            CHECK(((cmd >> 24) & 31) == k%32 && !!(cmd & W4_SWEEP) == (n == 4));
            for (unsigned i = 0; i < n; ++i) CHECK(((cmd >> (6*i)) & 63) == channels[i]);
            for (unsigned i = 1; i < len-1; ++i) {
                char c = packet[i];
                packet[i] = c == '9' ? '0' : c+1;
                CHECK(!w4_decode(packet+1,len-2));
                packet[i] = c;
                CHECK(!w4_decode(packet+1,i-1));
            }
        }
    }
    channels[0] = 48;
    CHECK(!w4_encode(packet,0,channels,1));
    CHECK(!w4_encode(packet,32,ids,4));
    CHECK(!w4_encode(packet,0,ids,2));
    CHECK(!w4_decode("123456789",9));
}

static c5_message_t parse(const char *line)
{
    c5_parser_t p = {0};
    c5_message_t m = {0};
    for (; *line; ++line) CHECK(!c5_feed(&p, (uint8_t)*line, &m));
    CHECK(c5_feed(&p, '\n', &m));
    return m;
}

static c5_message_t response(const watch_t *w, unsigned confidence)
{
    char line[W4_REPLY];
    w4_report_t r = {.seq = w->seq, .count = w->tuning ? 1 : W4_SLOTS};
    for (int i = 0; i < r.count; ++i) {
        uint8_t id = w->id[w->tuning ? w->target : i];
        r.item[i] = (w4_item_t){.mhz=(uint16_t)watch_mhz(id), .id=id, .level=53,
            .confidence=(uint8_t)(i == 3 ? 19 : confidence), .offset=i ? 0 : 3001};
    }
    CHECK(w4_format(line,&r));
    c5_message_t m = parse(line);
    CHECK(m.kind == C5_WATCH && m.report.seq == r.seq && m.report.count == r.count);
    return m;
}

static action_t deliver(bench_t *b, unsigned t, unsigned confidence)
{
    c5_message_t m = response(&b->watch, confidence);
    return bench_tick(b,t,&m,NULL);
}

static void reply_test(void)
{
    watch_t w;
    watch_begin(&w,ids,KEY_WATCH);
    for (unsigned i = 0; i < 2; ++i) {
        w.tuning = i != 0;
        w.target = 2;
        w.seq = 31;
        w4_report_t r = response(&w, 100).report, actual;
        r.item[0].offset = INT16_MIN;
        r.item[r.count-1].offset = INT16_MAX;
        char line[W4_REPLY];
        CHECK(w4_format(line,&r));
        unsigned n = (unsigned)strlen(line);
        CHECK(n+2 < 64 && w4_parse(line,n,&actual));
        CHECK(actual.item[r.count-1].offset == INT16_MAX);
        if (!i) CHECK(actual.item[0].offset == INT16_MIN);
        for (unsigned j = 0; j < n; ++j) {
            CHECK(!w4_parse(line,j,&actual));
            char c = line[j];
            line[j] = c == '0' ? '1' : '0';
            CHECK(!w4_parse(line,n,&actual));
            line[j] = c;
        }
        r.item[0].level = 101;
        CHECK(!w4_format(line,&r));
    }
}

static c5_message_t status(int i)
{
    c5_message_t m = {.kind=C5_STATUS, .clock_ok=true, .watch4=true, .version=W4_VERSION};
    watch_name(ids[i],m.channel);
    m.freq = watch_mhz(ids[i]);
    return m;
}

static void startup(bench_t *b, int key)
{
    bench_begin(b,0);
    b->mode = VIEW_LIVE;
    b->usb = true;
    watch_begin(&b->watch,ids,key);
    CHECK(bench_tick(b,0,NULL,NULL) == NO_ACTION);
    CHECK(bench_tick(b,1800,NULL,NULL) == ASK_STATUS);
}

static void test_auto(void)
{
    bench_t b;
    startup(&b,KEY_WATCH);
    c5_message_t m = status(1);
    CHECK(bench_tick(&b,1810,&m,NULL) == NO_ACTION && b.phase == WATCHING);
    CHECK(bench_tick(&b,1820,NULL,NULL) == SEND_WATCH);
    for (unsigned r = 0; r < 2; ++r) {
        /* Strong, off-centre E2 must be ignored. E1 and F3 both
         * qualify. Prefer E1 by display order, never by rank. */
        CHECK(deliver(&b,1950 + 150*r,61) == SEND_WATCH);
        CHECK(b.watch.rounds == r+1 && b.watch.tuning == (r == 1));
    }
    CHECK(b.watch.target == 1 && !b.watch.streak[0] && !b.watch.streak[3]);
    CHECK(deliver(&b,2150,0) == ASK_STATUS);
    CHECK(b.watch.selected == 1 && b.watch.transitions == 1);
    CHECK(bench_tick(&b,2170,&m,NULL) == NO_ACTION && b.phase == VIDEO_SOURCE);
    c5_message_t source = {.kind=C5_OUTPUT, .live=true};
    CHECK(bench_tick(&b,2180,&source,NULL) == NO_ACTION && b.phase == SETTLE);
    CHECK(bench_tick(&b,2380,NULL,NULL) == ARM_RX && b.phase == MEASURE);
    CHECK(!watch_release(&b.watch,3499,false,0));
    CHECK(watch_release(&b.watch,3500,false,0));
    watch_resume(&b.watch,3500);
    CHECK(watch_poll(&b.watch,3500,NULL) == WATCH_SEND && b.watch.target == 2);
    b.phase = WATCHING;
    CHECK(deliver(&b,3540,0) == ASK_STATUS);
    CHECK(!watch_release(&b.watch,3800,true,3800));
    CHECK(!watch_release(&b.watch,4219,false,3800));
    CHECK(watch_release(&b.watch,4220,false,3800));
    watch_resume(&b.watch,4220);
    CHECK(watch_poll(&b.watch,4221,NULL) == WATCH_SEND && !b.watch.tuning);
}

static void test_selection(void)
{
    bench_t b;
    startup(&b,KEY_MONITOR);
    c5_message_t m = status(1);
    CHECK(bench_tick(&b,1900,&m,NULL) == NO_ACTION);
    CHECK(bench_tick(&b,1910,NULL,NULL) == SEND_WATCH);
    for (unsigned r = 0; r < 71; ++r) {
        CHECK(deliver(&b,2000+150*r,50) == SEND_WATCH);
        CHECK(!b.watch.tuning && b.watch.rounds == r+1);
    }
    CHECK(b.watch.step == 7 && b.watch.history[3][6] == 53);
    CHECK(watch_choose(&b.watch,KEY_PIN+1));
    CHECK(deliver(&b,12700,0) == SEND_WATCH);
    CHECK(b.watch.tuning && b.watch.target == 1);
    CHECK(watch_choose(&b.watch,KEY_PIN+3));
    CHECK(deliver(&b,12750,0) == SEND_WATCH);
    CHECK(b.watch.target == 3 && deliver(&b,12800,0) == ASK_STATUS);
    CHECK(!watch_release(&b.watch,30000,false,0));
    CHECK(watch_choose(&b.watch,KEY_MONITOR) && watch_release(&b.watch,30001,true,30001));
    watch_resume(&b.watch,30001);
    CHECK(watch_poll(&b.watch,30002,NULL) == WATCH_SEND && !b.watch.tuning);
    uint8_t before = b.watch.seq;
    c5_message_t busy = parse("W4 refused BUSY");
    CHECK(busy.kind == C5_WATCH_BUSY);
    CHECK(watch_poll(&b.watch,30012,&busy) == WATCH_IDLE && b.watch.busy);
    CHECK(watch_poll(&b.watch,30511,NULL) == WATCH_IDLE);
    CHECK(watch_poll(&b.watch,30512,NULL) == WATCH_SEND && b.watch.seq != before);
    CHECK(!b.watch.busy && b.watch.busy_waits == 1 && !b.watch.retries);
    for (unsigned i=0; i<8; ++i) {
        unsigned t = 30522+510*i;
        CHECK(watch_poll(&b.watch,t,&busy) == WATCH_IDLE);
        CHECK(watch_poll(&b.watch,t+500,NULL) == WATCH_SEND);
    }
    CHECK(b.watch.deferrals == 9 && b.watch.retransmits == 0);
    c5_message_t ok = response(&b.watch,0);
    CHECK(watch_poll(&b.watch,34700,&ok) == WATCH_SEND && !b.watch.deferrals);
    CHECK(watch_poll(&b.watch,36200,NULL) == WATCH_SEND && b.watch.retransmits == 1);
    CHECK(watch_poll(&b.watch,37700,NULL) == WATCH_SEND && b.watch.retransmits == 2);
    CHECK(watch_poll(&b.watch,39200,NULL) == WATCH_TIMEOUT);
    watch_begin(&b.watch,ids,KEY_PIN);
    uint32_t start = UINT32_MAX-500;
    CHECK(watch_poll(&b.watch,start,NULL) == WATCH_SEND);
    for (unsigned i=0; i<=16; ++i) {
        uint32_t t = start+10+510*i;
        CHECK(watch_poll(&b.watch,t,&busy) == WATCH_IDLE);
        CHECK(watch_poll(&b.watch,t+500,NULL) == (i==16 ? WATCH_ERROR : WATCH_SEND));
    }
    CHECK(watch_poll(&b.watch,34502,NULL) == WATCH_ERROR);
}

/* Decode the actual USB bytes with the same decoder as the unchanged C5.
 * The simulated receiver knows nothing about pages or the saved slots. */
static c5_message_t w4_reply(const watch_t *w)
{
    unsigned cmd = w4_decode(w->packet+1,w->length-2);
    CHECK((cmd&W4_COMMAND) && w->pending);
    w4_report_t r = {.seq=(cmd>>24)&31u, .count=(cmd&W4_SWEEP) ? 4 : 1};
    for (int i=0;i<r.count;++i) {
        unsigned id=(cmd>>(6*i)) & 63;
        CHECK(id<W4_CHANNELS);
        r.item[i]=(w4_item_t){.id=id,.mhz=watch_mhz(id),.level=id+1,.confidence=100};
    }
    char line[W4_REPLY];
    CHECK(w4_format(line,&r));
    return parse(line);
}

static void test_progressive(void)
{
    watch_t w;
    uint32_t tick=UINT32_MAX-250;
    watch_begin(&w,ids,KEY_MONITOR);
    CHECK(watch_poll(&w,tick,NULL)==WATCH_SEND);
    c5_message_t r=w4_reply(&w);
    r.report.item[1].level=84;
    CHECK(watch_poll(&w,tick+=100,&r)==WATCH_SEND);
    CHECK(watch_recent(&w,24)->level==84 && watch_recent(&w,24)->hits==1);
    CHECK(watch_choose(&w,KEY_WF_PAGE+WF_ALL));
    r=w4_reply(&w);
    r.report.item[1].level=91;
    CHECK(watch_poll(&w,tick+=100,&r)==WATCH_SEND);
    CHECK(watch_recent(&w,24)->level==84 && !w.wf.batches);
    CHECK(!watch_recent(&w,0) && wf_sample(&w.wf,0,0)==WF_EMPTY);
    CHECK(wf_sample(&w.wf,48,0)==WF_EMPTY && wf_sample(&w.wf,0,WF_ROWS)==WF_EMPTY);
    for (unsigned pass=0;pass<WF_ROWS+2;++pass) {
        for (unsigned col=0;col<W4_CHANNELS;col+=W4_SLOTS) {
            r=w4_reply(&w);
            for (unsigned i=0;i<W4_SLOTS;++i) {
                w4_item_t *v=&r.report.item[i];
                v->level=pass+i;
                if (i==1) v->confidence=19;
                if (i==2) v->offset=3001;
                if (i==3) v->offset=pass==2 ? -3001 : -3000;
            }
            CHECK(watch_poll(&w,tick+=100,&r)==WATCH_SEND);
            CHECK(w.wf.batches==pass*12+col/4+1 && w.wf.updated==tick);
            CHECK(w.wf.lines==pass+(col==44));
            for (unsigned id=0;id<W4_CHANNELS;++id) {
                int last=(int)pass-(id>=col+4);
                for (unsigned age=0;age<WF_ROWS;++age) {
                    unsigned expect=last<(int)age ? WF_EMPTY : (unsigned)last+id%4-age;
                    CHECK(wf_sample(&w.wf,id,age)==expect);
                }
            }
            /* E1 and F5 also have one valid observation from MONITOR. */
            unsigned streak=pass+1+(col==24 || col==36);
            CHECK(watch_recent(&w,col)->hits==(streak<WF_HITS ? streak : WF_HITS));
            CHECK(!watch_recent(&w,col+1)->hits && !watch_recent(&w,col+2)->hits);
            if (pass==2 || pass==3) CHECK(watch_recent(&w,col+3)->hits==pass-2);
        }
    }
    CHECK(w.wf.used==WF_ROWS && w.wf.head==2 && w.wf.elapsed==1200);
    w.now=tick+WF_FRESH_MS;
    CHECK(watch_recent(&w,47) && !watch_recent(&w,43));
    ++w.now;
    CHECK(!watch_recent(&w,47) && !watch_recent(&w,W4_CHANNELS));
    CHECK(wf_sample(&w.wf,47,0)==WF_ROWS+4);
    /* A response for a superseded query cannot increment hits. */
    r=w4_reply(&w);
    CHECK(watch_choose(&w,KEY_WF_TUNE+WF_ALL*W4_CHANNELS+1));
    CHECK(watch_poll(&w,++w.now,&r)==WATCH_SEND);
    r=w4_reply(&w);
    CHECK(watch_poll(&w,++w.now,&r)==WATCH_LOCK);
    CHECK(!watch_recent(&w,1) && !watch_recent(&w,47));
}

static void test_waterfall(void)
{
    watch_t w;
    for (int p=0;p<=WF_ALL;++p) {
        watch_begin(&w,ids,KEY_WF_PAGE+p);
        unsigned width = p==0 ? 4 : p==WF_ALL ? 48 : 8;
        unsigned start = UINT32_MAX-207;
        CHECK(watch_poll(&w,start,NULL)==WATCH_SEND);
        for (int row=0;row<WF_ROWS+2;++row) {
            for (unsigned col=0;col<width;col+=4) {
                CHECK(w.wf.lines==(unsigned)row && w.wf.offset==col);
                c5_message_t m=w4_reply(&w);
                CHECK(m.report.count==4 && !w.tuning);
                for (unsigned i=0;i<4;++i) {
                    unsigned expected=p==0 ? ids[i] : (p==WF_ALL ? 0 : (p-1)*8)+col+i;
                    CHECK(m.report.item[i].id==expected);
                }
                start+=100;
                CHECK(watch_poll(&w,start,&m)==WATCH_SEND);
            }
            CHECK(w.wf.lines==(unsigned)row+1 && w.wf.elapsed==width/4*100);
            for (unsigned i=0;i<width;++i)
                CHECK(w.wf.row[row%WF_ROWS][i]==wf_channel(&w,i)+1);
        }
        CHECK(w.wf.used==WF_ROWS && w.wf.head==2 && w.rounds==0);
        CHECK(!memcmp(ids,w.id,sizeof(ids)) && watch_resume_key(&w)==KEY_WF_PAGE+p);
        for (unsigned i=0;i<width;++i) {
            int key=KEY_WF_TUNE+p*W4_CHANNELS+(int)i;
            c5_message_t old=w4_reply(&w);
            CHECK(watch_choose(&w,key));
            CHECK(watch_poll(&w,++start,&old)==WATCH_SEND);
            CHECK(w.wf.lines==WF_ROWS+2 && w.wf.offset==0);
            c5_message_t ack=w4_reply(&w);
            CHECK(ack.report.count==1 && ack.report.item[0].id==wf_channel(&w,i));
            CHECK(watch_poll(&w,++start,&ack)==WATCH_LOCK);
            CHECK(watch_resume_key(&w)==key && !watch_release(&w,start+2000,false,0));
            CHECK(watch_choose(&w,KEY_WF) && watch_release(&w,start,true,start));
            watch_resume(&w,start);
            CHECK(watch_poll(&w,++start,NULL)==WATCH_SEND && !w.tuning && !w.wf.offset);
        }
    }
    CHECK(!watch_choose(&w,KEY_WF_TUNE+4) && !watch_choose(&w,KEY_WF_PAGE+WF_ALL+1));
    CHECK(!watch_choose(&w,KEY_WF_TUNE+W4_CHANNELS+8));
    CHECK(!watch_choose(&w,KEY_WF_TUNE+(WF_ALL+1)*W4_CHANNELS));

    /* Change the band halfway through an ALL sweep, then change the
     * desired tune before the ACK. Neither previous result may leak. */
    watch_begin(&w,ids,KEY_WF_PAGE+WF_ALL);
    CHECK(watch_poll(&w,1,NULL)==WATCH_SEND);
    c5_message_t m=w4_reply(&w);
    CHECK(watch_poll(&w,100,&m)==WATCH_SEND && w.wf.offset==4);
    CHECK(watch_choose(&w,KEY_WF_PAGE+WF_ALL) && !w.discard && w.wf.offset==4);
    m=w4_reply(&w);
    CHECK(watch_choose(&w,KEY_WF_PAGE+2) && watch_poll(&w,200,&m)==WATCH_SEND);
    CHECK(w.wf.page==2 && !w.wf.used && !w.wf.offset);
    m=w4_reply(&w);
    CHECK(m.report.item[0].id==8);
    CHECK(watch_choose(&w,KEY_WF_TUNE+2*W4_CHANNELS+1));
    CHECK(watch_poll(&w,300,&m)==WATCH_SEND);
    m=w4_reply(&w);
    CHECK(m.report.item[0].id==9 && m.report.count==1);
    CHECK(watch_choose(&w,KEY_WF_TUNE+2*W4_CHANNELS+2));
    CHECK(watch_poll(&w,400,&m)==WATCH_SEND && w.selected<0);
    m=w4_reply(&w);
    CHECK(m.report.item[0].id==10 && watch_poll(&w,450,&m)==WATCH_LOCK);
    CHECK(watch_choose(&w,KEY_WATCH) && watch_release(&w,500,true,500));
    watch_resume(&w,500);
    CHECK(watch_poll(&w,501,NULL)==WATCH_SEND);
    m=w4_reply(&w);
    CHECK(m.report.count==4 && m.report.item[0].id==ids[0]);
    CHECK(watch_choose(&w,KEY_WF));
    CHECK(watch_poll(&w,550,&m)==WATCH_SEND);
    m=w4_reply(&w);
    CHECK(watch_poll(&w,560,&m)==WATCH_SEND && w.wf.offset==4);
    CHECK(watch_poll(&w,2060,NULL)==WATCH_SEND && w.retries==1 && w.wf.offset==4);
    m=w4_reply(&w);
    CHECK(m.report.item[0].id==12);
    m.report.item[2].mhz++;
    CHECK(watch_poll(&w,2070,&m)==WATCH_ERROR && !w.wf.used);

    /* Recovery restores the temporary channel, never the wrong saved
     * slot. A valid tune ACK cannot override a mismatched status. */
    bench_t b;
    int pin=KEY_WF_TUNE+WF_ALL*W4_CHANNELS+47;
    bench_prepare(&b,pin,ids,CFG_OK,0,C5_OFF_MS,NONE);
    CHECK(b.watch.enabled && b.watch.wf.page==WF_ALL && b.watch.pin==W4_SLOTS+47);
    bench_fail(&b,USB_LOST);
    CHECK(bench_restart_key(&b,false)==pin);
    startup(&b,pin);
    m=status(1);
    CHECK(bench_tick(&b,1810,&m,NULL)==NO_ACTION && b.phase==WATCHING);
    CHECK(bench_tick(&b,1820,NULL,NULL)==SEND_WATCH);
    c5_message_t ack=w4_reply(&b.watch);
    CHECK(ack.report.count==1 && ack.report.item[0].id==47);
    CHECK(bench_tick(&b,1850,&ack,NULL)==ASK_STATUS);
    CHECK(!strcmp(b.expected,"L8"));
    CHECK(bench_tick(&b,1870,&m,NULL)==NO_ACTION && b.fault==TUNE_FAILED);
}

static void test_guards(void)
{
    bench_t b;
    startup(&b,KEY_WATCH);
    c5_message_t m = status(1);
    m.watch4 = false;
    CHECK(bench_tick(&b,1850,&m,NULL) == NO_ACTION && b.fault == WATCH_FIRMWARE);
    startup(&b,KEY_PIN);
    m = status(1);
    CHECK(bench_tick(&b,1850,&m,NULL) == NO_ACTION);
    CHECK(bench_tick(&b,1860,NULL,NULL) == SEND_WATCH);
    CHECK(deliver(&b,1900,0) == ASK_STATUS);
    CHECK(bench_tick(&b,1920,&m,NULL) == NO_ACTION && b.fault == TUNE_FAILED);
    CHECK(parse("W4 refused RESTORE").kind == C5_WATCH_ERROR);
    startup(&b,KEY_WATCH);
    CHECK(bench_tick(&b,1850,&m,NULL) == NO_ACTION);
    CHECK(bench_tick(&b,1860,NULL,NULL) == SEND_WATCH);
    CHECK(deliver(&b,1950,45) == SEND_WATCH && b.watch.streak[1] == 1);
    c5_message_t late = response(&b.watch,45);
    CHECK(bench_tick(&b,3450,NULL,NULL) == SEND_WATCH && !b.watch.streak[1]);
    CHECK(bench_tick(&b,3451,&late,NULL) == NO_ACTION && b.watch.rounds == 1);
    CHECK(deliver(&b,3600,45) == SEND_WATCH && !b.watch.tuning && b.watch.retries == 0);
    m = response(&b.watch,45);
    m.report.item[0].level = 99;
    ++m.report.item[3].mhz;
    CHECK(bench_tick(&b,3700,&m,NULL) == NO_ACTION && b.fault == WATCH_FAILED);
    CHECK(b.watch.level[0] == 53 && b.watch.rounds == 2);
    watch_t w = {0};
    watch_defaults(w.id);
    CHECK(!watch_configure(&w,KEY_EDIT) && w.editing);
    watch_configure(&w,KEY_CHANNEL+6);
    watch_configure(&w,KEY_SLOT+1);
    watch_configure(&w,KEY_CHANNEL+39); /* R7 = F8 */
    CHECK(!watch_configure(&w,KEY_SAVE) && !watch_valid(w.draft));
    watch_configure(&w,KEY_CHANNEL+16);
    CHECK(watch_configure(&w,KEY_SAVE) && watch_valid(w.draft));
    watch_configure(&w,KEY_CANCEL);
    CHECK(!w.editing && !memcmp(w.id,ids,sizeof(ids)));
}

static void test_touch_guard(void)
{
    touch_guard_t g = {0};
    /* Ignore a single sample and a moving contact, including crossing
     * two cards before release. Repeated samples in one tick don't count. */
    CHECK(touch_sample(&g,1,true,340,219,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,17,false,0,0,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,33,true,480,310,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,49,true,340,219,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,65,true,480,310,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,81,false,0,0,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,99,true,720,0,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,115,false,0,0,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,UINT32_MAX-20,true,131,1045,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,UINT32_MAX-20,true,134,1046,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,UINT32_MAX-5,true,132,1045,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,12,true,133,1048,720,1280) == TOUCH_DOWN);
    CHECK(touch_sample(&g,540,true,133,1048,720,1280) == TOUCH_DOWN);
    CHECK(touch_sample(&g,552,true,340,219,720,1280) == TOUCH_CANCEL);
    CHECK(touch_sample(&g,567,true,133,1048,720,1280) == TOUCH_IDLE);
    CHECK(touch_sample(&g,582,false,0,0,720,1280) == TOUCH_IDLE);
    CHECK(!g.active && !g.blocked && !g.count);
}

static void test_power(void)
{
    bench_t b = {.step = -1};
    const uint8_t custom[] = {24, 25, 36, 34};
    CHECK(bench_boot_key(&b) == KEY_WATCH);
    b.fault = POWER_ERROR;
    CHECK(!bench_boot_key(&b));
    bench_fail(&b, STARTUP_ERROR);
    CHECK(!bench_boot_key(&b) && !bench_restart_key(&b, false));
    bench_prepare(&b, KEY_WATCH, custom, CFG_OK, 130, C5_OFF_MS, NONE);
    CHECK(!bench_boot_key(&b) && b.phase == CONNECT && b.watch.enabled);
    CHECK(b.watch.mode == WATCH_AUTO && b.watch.selected == -1 && b.watch.pin == -1);
    CHECK(!memcmp(b.watch.id, custom, sizeof(custom)) && bench_can_restart(&b));
    CHECK(bench_tick(&b,12130,NULL,NULL) == NO_ACTION && b.fault == USB_MISSING);
    CHECK(bench_restart_key(&b,false) == KEY_WATCH);
    uint32_t t = UINT32_MAX-700;
    bench_prepare(&b, KEY_WATCH, b.watch.id, CFG_OK, t, 0, b.fault);
    CHECK(b.phase == POWER_WAIT && bench_active(&b) && !bench_can_restart(&b));
    CHECK(!memcmp(b.watch.id, custom, sizeof(custom)));
    CHECK(bench_tick(&b,t+C5_OFF_MS-1,NULL,NULL) == NO_ACTION && b.phase == POWER_WAIT);
    CHECK(bench_tick(&b,t+C5_OFF_MS,NULL,NULL) == POWER_ON_C5 && b.phase == CONNECT);
    CHECK(b.powered_at == t+C5_OFF_MS && b.recovery_cause == USB_MISSING);
    CHECK(bench_tick(&b,b.deadline,NULL,NULL) == NO_ACTION && b.fault == USB_MISSING);
    CHECK(!bench_restart_key(&b,false) && !bench_boot_key(&b));

    /* STOP can cancel a pending restart. A quick new press of AUTO waits
     * only the remainder of the off interval and is a new user request. */
    bench_prepare(&b,KEY_WATCH,ids,CFG_SAVED,t,0,USB_LOST);
    b.phase = STOPPED;
    CHECK(!bench_active(&b) && !bench_boot_key(&b) && !bench_restart_key(&b,false));
    CHECK(bench_tick(&b,t+C5_OFF_MS,NULL,NULL) == NO_ACTION);
    bench_prepare(&b,KEY_WATCH,ids,CFG_SAVED,t,700,NONE);
    CHECK(b.phase == POWER_WAIT && b.deadline == t+C5_OFF_MS-700);
    CHECK(bench_tick(&b,b.deadline,NULL,NULL) == POWER_ON_C5 && b.watch.config == CFG_SAVED);
    const int modes[] = {KEY_WATCH, KEY_MONITOR, KEY_PIN, KEY_PIN+1, KEY_PIN+2, KEY_PIN+3, 'L'};
    for (unsigned i = 0; i < sizeof(modes)/sizeof(modes[0]); ++i) {
        int key = modes[i];
        bench_prepare(&b,key,ids,CFG_OK,0,C5_OFF_MS,NONE);
        CHECK(bench_can_restart(&b) && !bench_restart_key(&b,true));
        b.phase = STOPPED;
        CHECK(bench_restart_key(&b,true) == key && !bench_restart_key(&b,false));
        for (int f = USB_MISSING; f <= WATCH_NO_REPLY; ++f) {
            bench_fail(&b,(fault_t)f);
            bool retry = f == USB_MISSING || f == USB_LOST || f == USB_TX || f == USB_OVERFLOW ||
                         f == STATUS_TIMEOUT || f == WATCH_NO_REPLY || f == REBOOT_C5;
            CHECK(bench_restart_key(&b,false) == (retry ? key : 0));
            CHECK(!bench_restart_key(&b,true));
        }
    }
    for (const char *key = "SR12"; *key; ++key) {
        bench_prepare(&b,*key,ids,CFG_OK,t,C5_OFF_MS,NONE);
        b.phase = STOPPED;
        CHECK(!bench_can_restart(&b) && !bench_restart_key(&b,true));
        bench_fail(&b,USB_LOST);
        CHECK(!bench_restart_key(&b,false));
    }
}

static void test_recovery(void)
{
    bench_t b;
    startup(&b,KEY_WATCH);
    c5_message_t m = status(1);
    CHECK(bench_tick(&b,1810,&m,NULL) == NO_ACTION);
    CHECK(bench_tick(&b,1820,NULL,NULL) == SEND_WATCH);
    b.recovery_cause = USB_LOST;
    for (unsigned t = 2000; t < C5_REARM_MS; t += 200) {
        CHECK(deliver(&b,t,0) == SEND_WATCH && b.recovery_cause == USB_LOST);
        CHECK(b.phase == WATCHING && b.watch.selected == -1);
    }
    CHECK(deliver(&b,C5_REARM_MS,0) == SEND_WATCH && b.recovery_cause == NONE);
    for (unsigned i=1; i<=2; ++i)
        CHECK(bench_tick(&b,b.watch.deadline,NULL,NULL) == SEND_WATCH && b.watch.retries == i);
    CHECK(bench_tick(&b,b.watch.deadline,NULL,NULL) == NO_ACTION && b.fault == WATCH_NO_REPLY);
    CHECK(bench_restart_key(&b,false) == KEY_WATCH);
    startup(&b,KEY_MONITOR);
    CHECK(bench_tick(&b,1810,&m,NULL) == NO_ACTION);
    CHECK(bench_tick(&b,1820,NULL,NULL) == SEND_WATCH && deliver(&b,2000,0) == SEND_WATCH);
    b.recovery_cause = WATCH_NO_REPLY;
    CHECK(bench_tick(&b,C5_REARM_MS,NULL,NULL) == SEND_WATCH && b.recovery_cause == WATCH_NO_REPLY);
    b.usb = false;
    CHECK(bench_tick(&b,C5_REARM_MS+1,NULL,NULL) == NO_ACTION && b.fault == USB_LOST);
    CHECK(!bench_restart_key(&b,false));
    bench_prepare(&b,KEY_PIN+1,ids,CFG_OK,0,C5_OFF_MS,USB_LOST);
    b.usb = true;
    b.phase = MEASURE;
    b.deadline = C5_REARM_MS+1000;
    b.monitor.last_beat = C5_REARM_MS;
    CHECK(bench_tick(&b,C5_REARM_MS,NULL,NULL) == NO_ACTION && b.recovery_cause == USB_LOST);
    b.rx.samples = SAMPLE_HZ;
    CHECK(bench_tick(&b,C5_REARM_MS+1,NULL,NULL) == NO_ACTION && b.recovery_cause == NONE);
    bench_fail(&b,USB_LOST);
    CHECK(bench_restart_key(&b,false) == KEY_PIN+1);
}

int main(void)
{
    test_power();
    test_recovery();
    test_touch_guard();
    packet_test();
    test_auto();
    test_waterfall();
    test_progressive();
    test_selection();
    reply_test();
    test_guards();
    puts("OK - WATCH4, boot, recovery, AUTO, MONITOR, waterfall pages, tune, expiry and settings");
    return 0;
}
