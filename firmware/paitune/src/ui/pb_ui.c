/* Tutorial PDF chapter 6 pp.160-164; omitted glue and diagnostics locally completed. */
#define LOG_TAG "ui"
#include <rtdevice.h>
#include <rthw.h>
#include <finsh.h>
#include <stdlib.h>
#include <string.h>
#include <lvgl.h>
#include <littlevgl2rtt.h>
#ifdef GUI_APP_PM
#include <gui_app_pm.h>
#endif
#include "pb_log.h"
#include "pb_ui.h"
#include "pb_ui_face.h"
#include "pb_paitune.h"

#define UI_MAX_IDLE_MS 30
#define UI_QUEUE_LEN 32
typedef enum { UI_MSG_STATUS, UI_MSG_EMOTION, UI_MSG_CHAT, UI_MSG_ACTIVATION,
               UI_MSG_BRIGHTNESS, UI_MSG_BATTERY, UI_MSG_INFO, UI_MSG_MUSIC } ui_msg_type_t;
typedef struct {
    char app_name[48];
    char title[96];
    char artist[64];
    char state_str[16];
    char error_text[64];
    bool playing;
    uint8_t volume;
} ui_music_payload_t;
typedef struct { uint8_t type, flag; int16_t value; char *text; } ui_msg_t;
static rt_mq_t s_ui_mq;
static lv_obj_t *s_status, *s_battery, *s_face, *s_activation, *s_chat;
static lv_obj_t *s_music_app_lbl, *s_music_title_lbl, *s_music_meta_lbl, *s_music_play_lbl;
static lv_font_t *s_font_20, *s_font_24, *s_font_48;
static volatile bool s_ready;
static volatile bool s_pm_ready;
static rt_device_t s_lcd;
static volatile unsigned int s_drops;
static unsigned int s_processed, s_loops, s_bright=100, s_bright_errors;
static bool s_user;
extern const unsigned char pb_font_cn[];
extern const int pb_font_cn_size;

static void note_drop(void)
{
    rt_base_t level=rt_hw_interrupt_disable();
    s_drops++;
    rt_hw_interrupt_enable(level);
}

static void ui_post(ui_msg_type_t type, uint8_t flag, int16_t value, const char *text)
{
    ui_msg_t msg = { .type=(uint8_t)type, .flag=flag, .value=value, .text=RT_NULL };
    if (!s_ui_mq) { note_drop(); return; }
    if (text)
    {
        msg.text=rt_strdup(text);
        if (!msg.text) { note_drop(); return; }
    }
    if (rt_mq_send(s_ui_mq,&msg,sizeof(msg))!=RT_EOK)
    {
        PB_LOGW("ui queue full, drop msg %d",(int)type);
        rt_free(msg.text);
        note_drop();
    }
}

void pb_ui_set_status(const char *text) { ui_post(UI_MSG_STATUS,0,0,text ? text : ""); }
void pb_ui_set_emotion(const char *text) { ui_post(UI_MSG_EMOTION,0,0,text ? text : "neutral"); }
void pb_ui_set_chat(const char *text,bool user) { ui_post(UI_MSG_CHAT,user,0,text ? text : ""); }
void pb_ui_set_activation(const char *text) { ui_post(UI_MSG_ACTIVATION,0,0,text ? text : ""); }
/* Tutorial p.246: the code is the only text on the hidden-face label. */
void pb_ui_show_activation(const char *code) {
    pb_ui_set_activation(code);
    pb_ui_set_chat("请到 xiaozhi.me 控制台输入上方激活码",false);
}
void pb_ui_set_brightness(unsigned int value) { ui_post(UI_MSG_BRIGHTNESS,0,value>100 ? 100 : value,RT_NULL); }
unsigned int pb_ui_get_brightness(void) { return s_bright; }
void pb_ui_set_battery(unsigned int value,bool charging) { ui_post(UI_MSG_BATTERY,charging,value>100 ? 100 : value,RT_NULL); }
void pb_ui_set_music(const char *app_name, const char *title, const char *artist,
                     bool playing, unsigned int volume, const char *state_str,
                     const char *error_text)
{
    if (!s_ui_mq) { note_drop(); return; }
    ui_music_payload_t *p = rt_malloc(sizeof(*p));
    if (!p) { note_drop(); return; }
    memset(p, 0, sizeof(*p));
    rt_snprintf(p->app_name, sizeof(p->app_name), "%s", app_name ? app_name : "");
    rt_snprintf(p->title, sizeof(p->title), "%s", title ? title : "");
    rt_snprintf(p->artist, sizeof(p->artist), "%s", artist ? artist : "");
    rt_snprintf(p->state_str, sizeof(p->state_str), "%s", state_str ? state_str : "");
    rt_snprintf(p->error_text, sizeof(p->error_text), "%s", error_text ? error_text : "");
    p->playing = playing;
    p->volume = (uint8_t)(volume > 100 ? 100 : volume);

    ui_msg_t msg = { .type = UI_MSG_MUSIC, .flag = 0, .value = 0, .text = (char *)p };
    if (rt_mq_send(s_ui_mq, &msg, sizeof(msg)) != RT_EOK) {
        rt_free(p);
        note_drop();
    }
}
void pb_ui_screen_off(void)
{
#ifdef GUI_APP_PM
    if (s_pm_ready) gui_pm_fsm(GUI_PM_ACTION_SLEEP);
#endif
}
void pb_ui_screen_on(void)
{
#ifdef GUI_APP_PM
    if (s_pm_ready) gui_pm_fsm(GUI_PM_ACTION_WAKEUP);
#endif
}
#ifdef GUI_APP_PM
static void on_gui_pm_event(gui_pm_event_type_t event)
{
    (void)event;
}
static void check_suspend(void)
{
    bool busy = false;
    if (!s_pm_ready || !gui_is_force_close())
        return;
    if (s_lcd)
        rt_device_control(s_lcd, RTGRAPHIC_CTRL_GET_BUSY, &busy);
    if (busy)
        return;
    PB_LOGI("screen off, ui thread suspended");
    gui_suspend();
    PB_LOGI("screen on, redraw");
    lv_obj_invalidate(lv_screen_active());
    lv_display_trigger_activity(NULL);
}
#else
static void check_suspend(void) {}
#endif

static lv_obj_t *make_label(lv_obj_t *parent,const lv_font_t *font,uint32_t color)
{
    lv_obj_t *obj=lv_label_create(parent);
    lv_obj_set_style_text_font(obj,font,0);
    lv_obj_set_style_text_color(obj,lv_color_hex(color),0);
    lv_obj_set_style_text_align(obj,LV_TEXT_ALIGN_CENTER,0);
    return obj;
}

static void on_music_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    intptr_t id = (intptr_t)lv_event_get_user_data(e);
    switch (id) {
        case 1: pb_paitune_cycle_app(); break;
        case 2: pb_paitune_control("prev", RT_NULL, 0); break;
        case 3: pb_paitune_control("play_pause", RT_NULL, 0); break;
        case 4: pb_paitune_control("next", RT_NULL, 0); break;
        case 5: pb_paitune_control("vol_down", RT_NULL, 0); break;
        case 6: pb_paitune_sync(); break;
        case 7: pb_paitune_control("vol_up", RT_NULL, 0); break;
        default: break;
    }
}

static lv_obj_t *make_music_btn(lv_obj_t *parent, const char *text, const lv_font_t *font,
                                int w, int h, uint32_t bg_hex, intptr_t id, lv_obj_t **out_lbl)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 18, 0);
    lv_obj_set_style_pad_all(btn, 2, 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, on_music_btn_cb, LV_EVENT_CLICKED, (void *)id);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(lbl, text);
    lv_obj_center(lbl);
    if (out_lbl) *out_lbl = lbl;
    return btn;
}

static void build_screen(void)
{
    lv_obj_t *scr=lv_screen_active();
    lv_obj_set_style_bg_color(scr,lv_color_hex(0x0D1117),0);
    lv_obj_set_style_bg_opa(scr,LV_OPA_COVER,0);
    lv_obj_remove_flag(scr,LV_OBJ_FLAG_SCROLLABLE);

    /* 顶部状态与电量（留足圆角边距） */
    s_status=make_label(scr,s_font_20,0x8B949E);
    lv_obj_set_width(s_status,210);
    lv_label_set_long_mode(s_status,LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_align(s_status,LV_ALIGN_TOP_MID,-10,20);
    lv_label_set_text(s_status,"PaiTune");

    s_battery=make_label(scr,LV_FONT_DEFAULT,0x80FF80);
    lv_obj_align(s_battery,LV_ALIGN_TOP_RIGHT,-36,24);
    lv_label_set_text(s_battery,"");

    s_face = RT_NULL;

    s_activation=make_label(scr,s_font_48,0xFFD24D);
    lv_obj_align(s_activation,LV_ALIGN_CENTER,0,-30);
    lv_obj_add_flag(s_activation,LV_OBJ_FLAG_HIDDEN);

    /* 1. 目标听歌软件切换胶囊（宽 284，圆角安全区内） */
    lv_obj_t *btn_app = make_music_btn(scr, "切换听歌软件", s_font_20, 284, 44, 0x1F6FEB, 1, &s_music_app_lbl);
    lv_obj_align(btn_app, LV_ALIGN_TOP_MID, 0, 58);

    /* 2. 当前曲目与播放状态/音量 */
    s_music_title_lbl = make_label(scr, s_font_24, 0xFFFFFF);
    lv_obj_set_width(s_music_title_lbl, 296);
    lv_label_set_long_mode(s_music_title_lbl, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_align(s_music_title_lbl, LV_ALIGN_TOP_MID, 0, 114);
    lv_label_set_text(s_music_title_lbl, "等待同步手机...");

    s_music_meta_lbl = make_label(scr, s_font_20, 0x58A6FF);
    lv_obj_set_width(s_music_meta_lbl, 296);
    lv_label_set_long_mode(s_music_meta_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(s_music_meta_lbl, LV_ALIGN_TOP_MID, 0, 150);
    lv_label_set_text(s_music_meta_lbl, "本地未连接");

    /* 3. 主播控行：大符号按钮，彻底消除中文挤压 */
    lv_obj_t *b_prev = make_music_btn(scr, LV_SYMBOL_PREV, LV_FONT_DEFAULT, 88, 66, 0x21262D, 2, RT_NULL);
    lv_obj_align(b_prev, LV_ALIGN_TOP_MID, -100, 194);

    lv_obj_t *b_play = make_music_btn(scr, LV_SYMBOL_PLAY, LV_FONT_DEFAULT, 96, 66, 0x238636, 3, &s_music_play_lbl);
    lv_obj_align(b_play, LV_ALIGN_TOP_MID, 0, 194);

    lv_obj_t *b_next = make_music_btn(scr, LV_SYMBOL_NEXT, LV_FONT_DEFAULT, 88, 66, 0x21262D, 4, RT_NULL);
    lv_obj_align(b_next, LV_ALIGN_TOP_MID, 100, 194);

    /* 4. 音量与同步行：精简 2 字标签，宽松留白 */
    lv_obj_t *b_vdn = make_music_btn(scr, "音 -", s_font_20, 88, 52, 0x30363D, 5, RT_NULL);
    lv_obj_align(b_vdn, LV_ALIGN_TOP_MID, -100, 276);

    lv_obj_t *b_sync = make_music_btn(scr, "同步", s_font_20, 96, 52, 0x30363D, 6, RT_NULL);
    lv_obj_align(b_sync, LV_ALIGN_TOP_MID, 0, 276);

    lv_obj_t *b_vup = make_music_btn(scr, "音 +", s_font_20, 88, 52, 0x30363D, 7, RT_NULL);
    lv_obj_align(b_vup, LV_ALIGN_TOP_MID, 100, 276);

    /* 5. 底部简洁语音提示区 */
    s_chat=make_label(scr,s_font_20,0x8B949E);
    lv_obj_set_size(s_chat,284,60);
    lv_label_set_long_mode(s_chat,LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(s_chat,LV_ALIGN_BOTTOM_MID,0,-24);
    lv_label_set_text(s_chat,"按住 KEY2 语音控歌");
}

static void apply_msg(ui_msg_t *msg)
{
    s_processed++;
    switch (msg->type)
    {
    case UI_MSG_STATUS:
        if (strstr(msg->text, "云端配置失败") || strstr(msg->text, "云端连接失败")) {
            lv_label_set_text(s_status, "PaiTune · 本地触控");
        } else {
            lv_label_set_text(s_status, msg->text);
        }
        break;
    case UI_MSG_EMOTION: if (s_face) pb_face_set_emotion(msg->text); break;
    case UI_MSG_CHAT:
        if (strstr(msg->text, "云端配置获取失败")) {
            lv_label_set_text(s_chat, "本地触控可用（语音云端离线）");
            lv_obj_set_style_text_color(s_chat, lv_color_hex(0x8B949E), 0);
            break;
        }
        s_user=msg->flag;
        lv_label_set_text(s_chat,msg->text);
        lv_obj_set_style_text_color(s_chat,lv_color_hex(s_user ? 0x80CFFF : 0xC9D1D9),0);
        break;
    case UI_MSG_ACTIVATION:
        lv_label_set_text(s_activation,msg->text);
        if (msg->text[0])
        {
            if (s_face) lv_obj_add_flag(s_face,LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_activation,LV_OBJ_FLAG_HIDDEN);
        }
        else
        {
            if (s_face) lv_obj_remove_flag(s_face,LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_activation,LV_OBJ_FLAG_HIDDEN);
        }
        break;
    case UI_MSG_BRIGHTNESS:
    {
        uint8_t percent=(uint8_t)msg->value;
        rt_device_t lcd=rt_device_find("lcd");
        if (lcd && rt_device_control(lcd,RTGRAPHIC_CTRL_SET_BRIGHTNESS,&percent)==RT_EOK)
            s_bright=percent;
        else { s_bright_errors++; PB_LOGE("set brightness failed"); }
        break;
    }
    case UI_MSG_BATTERY:
        lv_label_set_text_fmt(s_battery,"%s%u%%",msg->flag ? LV_SYMBOL_CHARGE : "",(unsigned int)msg->value);
        break;
    case UI_MSG_MUSIC:
    {
        ui_music_payload_t *p = (ui_music_payload_t *)msg->text;
        if (p) {
            if (s_music_app_lbl) {
                lv_label_set_text_fmt(s_music_app_lbl, "%s", p->app_name[0] ? p->app_name : "切换听歌软件");
            }
            if (s_music_title_lbl) {
                if (p->artist[0]) {
                    lv_label_set_text_fmt(s_music_title_lbl, "%s - %s", p->title, p->artist);
                } else {
                    lv_label_set_text(s_music_title_lbl, p->title);
                }
            }
            if (s_music_meta_lbl) {
                if (p->error_text[0]) {
                    lv_label_set_text_fmt(s_music_meta_lbl, "请打开手机 PaiTune (%s)", p->state_str);
                    lv_obj_set_style_text_color(s_music_meta_lbl, lv_color_hex(0xF85149), 0);
                } else {
                    lv_label_set_text_fmt(s_music_meta_lbl, "%s · 音量 %u%%",
                                          p->playing ? "播放中" : "已暂停",
                                          (unsigned int)p->volume);
                    lv_obj_set_style_text_color(s_music_meta_lbl, lv_color_hex(0x58A6FF), 0);
                }
            }
            if (s_music_play_lbl) {
                lv_label_set_text(s_music_play_lbl, p->playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
            }
        }
        break;
    }
    case UI_MSG_INFO:
        /* Local diagnostics executed by the LVGL owner, no cross-thread object reads. */
        rt_kprintf("ui ready=%u size=%dx%d processed=%u drop=%u loops=%u blinks=%u bright=%u errors=%u\n",
            s_ready,(int)lv_display_get_horizontal_resolution(NULL),
            (int)lv_display_get_vertical_resolution(NULL),s_processed,s_drops,s_loops,
            pb_face_blinks(),s_bright,s_bright_errors);
        rt_kprintf("ui status=%s emotion=%s user=%u chat=%s\n",
                   lv_label_get_text(s_status),pb_face_emotion(),s_user,lv_label_get_text(s_chat));
        break;
    }
    rt_free(msg->text);
}

static void ui_thread_entry(void *param)
{
    (void)param;
    ui_msg_t msg;
    if (littlevgl2rtt_init("lcd")!=RT_EOK)
    { PB_LOGE("littlevgl2rtt_init failed, UI disabled"); goto failed; }
    s_font_20=lv_tiny_ttf_create_data(pb_font_cn,pb_font_cn_size,20);
    s_font_24=lv_tiny_ttf_create_data(pb_font_cn,pb_font_cn_size,24);
    s_font_48=s_font_24;
    if (!s_font_20 || !s_font_24)
    { PB_LOGE("Chinese font allocation failed, UI disabled"); goto failed; }
    build_screen();
    s_lcd=rt_device_find("lcd");
#ifdef GUI_APP_PM
    if (s_lcd)
    {
        gui_ctx_init();
        gui_pm_init(s_lcd, on_gui_pm_event);
        s_pm_ready=true;
    }
#endif
    s_ready=true;
    PB_LOGI("LVGL ready, %dx%d",(int)lv_display_get_horizontal_resolution(NULL),
            (int)lv_display_get_vertical_resolution(NULL));
    while (1)
    {
        check_suspend();
        uint32_t idle_ms=lv_timer_handler();
        s_loops++;
        if (idle_ms>UI_MAX_IDLE_MS) idle_ms=UI_MAX_IDLE_MS;
        if (rt_mq_recv(s_ui_mq,&msg,sizeof(msg),rt_tick_from_millisecond(idle_ms))==RT_EOK)
        {
            apply_msg(&msg);
            while (rt_mq_recv(s_ui_mq,&msg,sizeof(msg),0)==RT_EOK) apply_msg(&msg);
        }
    }
failed:
    /* Retain a draining consumer on init failure, so queued string copies do not leak. */
    while (rt_mq_recv(s_ui_mq,&msg,sizeof(msg),RT_WAITING_FOREVER)==RT_EOK)
    { rt_free(msg.text); note_drop(); }
}

rt_err_t pb_ui_init(void)
{
    if (s_ui_mq) return -RT_ERROR;
    s_ui_mq=rt_mq_create("pb_uiq",sizeof(ui_msg_t),UI_QUEUE_LEN,RT_IPC_FLAG_FIFO);
    if (!s_ui_mq) return -RT_ENOMEM;
    rt_thread_t thread=rt_thread_create("pb_ui",ui_thread_entry,RT_NULL,
        PAIBOT_UI_THREAD_STACK_SIZE,PAIBOT_UI_THREAD_PRIORITY,10);
    if (!thread) { rt_mq_delete(s_ui_mq); s_ui_mq=RT_NULL; return -RT_ENOMEM; }
    return rt_thread_startup(thread);
}

static char *join_args(int argc,char **argv)
{
    if (argc<2) return RT_NULL;
    size_t len=1;
    for (int i=1;i<argc;i++) len+=strlen(argv[i])+1;
    char *text=rt_malloc(len);
    if (!text) return RT_NULL;
    text[0]=0;
    for (int i=1;i<argc;i++) { if (i>1) strcat(text," "); strcat(text,argv[i]); }
    return text;
}
static int pb_ui_emotion(int argc,char **argv)
{
    if (argc==1) rt_kprintf("neutral happy laughing sad angry surprised thinking sleepy loving\n");
    else pb_ui_set_emotion(argv[1]);
    return 0;
}
MSH_CMD_EXPORT(pb_ui_emotion, list or set face emotion);
static int pb_ui_text(int argc,char **argv)
{
    char *text=join_args(argc,argv);
    if (!text) return -RT_ERROR;
    pb_ui_set_chat(text,false); rt_free(text); return 0;
}
MSH_CMD_EXPORT(pb_ui_text, set assistant text with spaces);
static int pb_ui_status(int argc,char **argv)
{
    char *text=join_args(argc,argv);
    if (!text) return -RT_ERROR;
    pb_ui_set_status(text); rt_free(text); return 0;
}
MSH_CMD_EXPORT(pb_ui_status, set status text);
static int pb_bright(int argc,char **argv)
{
    if (argc!=2) return -RT_ERROR;
    char *end;
    long value=strtol(argv[1],&end,10);
    if (!argv[1][0] || *end || value<0 || value>100) return -RT_ERROR;
    pb_ui_set_brightness(value); return 0;
}
MSH_CMD_EXPORT(pb_bright, set brightness percent 0 to 100);
static int pb_ui_info(int argc,char **argv)
{
    (void)argc; (void)argv;
    if (!s_ready) { rt_kprintf("ui ready=0 drop=%u\n",s_drops); return -RT_ERROR; }
    ui_post(UI_MSG_INFO,0,0,RT_NULL); return 0;
}
MSH_CMD_EXPORT(pb_ui_info, local UI queue and state diagnostics);
