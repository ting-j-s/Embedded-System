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
#include "pb_power.h"
#include "pb_chat.h"
#include "mem_section.h"

#define UI_MAX_IDLE_MS 30
#define UI_QUEUE_LEN 32
typedef enum { UI_MSG_STATUS, UI_MSG_EMOTION, UI_MSG_CHAT, UI_MSG_ACTIVATION,
               UI_MSG_BRIGHTNESS, UI_MSG_BATTERY, UI_MSG_INFO, UI_MSG_MUSIC,
               UI_MSG_QUEUE, UI_MSG_SCREEN, UI_MSG_LYRIC } ui_msg_type_t;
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
#define UI_MAX_Q_ROWS 6
static lv_obj_t *s_status, *s_battery, *s_face, *s_activation, *s_chat;
static lv_obj_t *s_music_app_lbl, *s_music_title_lbl, *s_music_meta_lbl, *s_music_play_lbl;
static lv_obj_t *s_tileview, *s_tile_lyric, *s_tile_main, *s_tile_list, *s_sleep_overlay;
static lv_obj_t *s_q_header_lbl, *s_q_now_lbl, *s_q_list_box, *s_q_empty_lbl;
static lv_obj_t *s_l_title_lbl, *s_l_prev_lbl, *s_l_cur_lbl, *s_l_next_lbl;
static lv_obj_t *s_q_row_btns[UI_MAX_Q_ROWS];
static lv_obj_t *s_q_row_lbls[UI_MAX_Q_ROWS];
static bool s_sleeping;
static lv_indev_t *s_touch_indev;
static lv_point_t s_press_pt, s_last_pt;
static bool s_was_pressed;
static uint8_t s_sleep_taps;
static uint8_t s_q_offset;
static lv_timer_t *s_tap_timer;
static lv_timer_t *s_lyric_timer;
static void render_queue_rows(void);
L2_CACHE_NON_RET_BSS_SECT_BEGIN(pb_ui_q_psram)
static music_queue_t s_ui_q L2_CACHE_NON_RET_BSS_SECT(pb_ui_q_psram);
static music_lyric_t s_ui_lyric L2_CACHE_NON_RET_BSS_SECT(pb_ui_q_psram);
L2_CACHE_NON_RET_BSS_SECT_END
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
void pb_ui_notify_queue_updated(void)
{
    ui_post(UI_MSG_QUEUE, 0, 0, RT_NULL);
}
void pb_ui_notify_lyric_updated(void)
{
    ui_post(UI_MSG_LYRIC, 0, 0, RT_NULL);
}
void pb_ui_screen_off(void)
{
    ui_post(UI_MSG_SCREEN, 0, 0, RT_NULL);
}
void pb_ui_screen_on(void)
{
    ui_post(UI_MSG_SCREEN, 1, 0, RT_NULL);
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
    lv_obj_set_style_text_letter_space(obj,3,0);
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
        case 8: pb_paitune_fetch_queue(); break;
        default: break;
    }
}

static void on_lyric_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (s_sleeping || pb_chat_state() > PB_CHAT_IDLE) return;
    if (s_tileview && lv_tileview_get_tile_active(s_tileview) == s_tile_lyric) {
        pb_paitune_fetch_lyric();
    }
}

static void refresh_lyric_ui(void)
{
    if (!s_l_cur_lbl) return;
    pb_paitune_get_lyric_snapshot(&s_ui_lyric);
    if (s_l_title_lbl) {
        if (s_ui_lyric.title[0]) {
            lv_label_set_text(s_l_title_lbl, s_ui_lyric.title);
        } else {
            lv_label_set_text(s_l_title_lbl, "歌词");
        }
    }
    if (s_l_prev_lbl) lv_label_set_text(s_l_prev_lbl, s_ui_lyric.prev);
    lv_label_set_text(s_l_cur_lbl, s_ui_lyric.line[0] ? s_ui_lyric.line : "正在获取歌词...");
    if (s_l_next_lbl) lv_label_set_text(s_l_next_lbl, s_ui_lyric.next);
}

static void on_tile_changed_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    pb_power_kick();
    lv_obj_t *act = lv_tileview_get_tile_active(s_tileview);
    if (act == s_tile_list) {
        pb_paitune_fetch_queue();
        if (s_lyric_timer) lv_timer_pause(s_lyric_timer);
    } else if (act == s_tile_lyric) {
        pb_paitune_fetch_lyric();
        if (s_lyric_timer) {
            lv_timer_reset(s_lyric_timer);
            lv_timer_resume(s_lyric_timer);
        }
    } else {
        if (s_lyric_timer) lv_timer_pause(s_lyric_timer);
    }
}

static void on_sleep_tap_timer_cb(lv_timer_t *t)
{
    (void)t;
    uint8_t taps = s_sleep_taps;
    s_sleep_taps = 0;
    if (s_tap_timer) {
        lv_timer_pause(s_tap_timer);
    }
    if (!s_sleeping) return;
    if (taps == 2) {
        PB_LOGI("sleep double-tap -> next");
        pb_paitune_control_silent("next", RT_NULL, 0);
    } else if (taps >= 3) {
        PB_LOGI("sleep triple-tap -> prev");
        pb_paitune_control_silent("prev", RT_NULL, 0);
    }
}

static void poll_touch_gesture_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_touch_indev) {
        lv_indev_t *indev = lv_indev_get_next(NULL);
        while (indev) {
            if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) {
                s_touch_indev = indev;
                break;
            }
            indev = lv_indev_get_next(indev);
        }
        if (!s_touch_indev) return;
    }

    lv_indev_state_t st = lv_indev_get_state(s_touch_indev);
    lv_point_t pt;
    lv_indev_get_point(s_touch_indev, &pt);

    if (st == LV_INDEV_STATE_PRESSED) {
        if (!s_was_pressed) {
            s_was_pressed = true;
            s_press_pt = pt;
        }
        s_last_pt = pt;
    } else if (s_was_pressed) {
        s_was_pressed = false;
        int32_t dx = (int32_t)s_last_pt.x - (int32_t)s_press_pt.x;
        int32_t dy = (int32_t)s_last_pt.y - (int32_t)s_press_pt.y;
        int32_t adx = dx < 0 ? -dx : dx;
        int32_t ady = dy < 0 ? -dy : dy;

        if (!s_sleeping) {
            lv_obj_t *act = s_tileview ? lv_tileview_get_tile_active(s_tileview) : RT_NULL;
            bool on_list = (act == s_tile_list);
            bool on_lyric = (act == s_tile_lyric);
            if (!on_list && !on_lyric) {
                /* 主页向下滑（>=50px 且纵向大于横向）立即息屏 */
                if (dy >= 50 && ady > adx) {
                    PB_LOGI("swipe down (dy=%d) -> sleep", (int)dy);
                    pb_power_sleep_now();
                }
            } else if (on_list && ady >= 30 && ady > adx && s_ui_q.count > UI_MAX_Q_ROWS) {
                /* 歌单页上下滑：复用 6 个固定按钮滑动翻看全部最多 12 首曲目 */
                uint8_t max_off = (uint8_t)(s_ui_q.count - UI_MAX_Q_ROWS);
                int step = (ady >= 130) ? 4 : 2;
                int next_off = (int)s_q_offset + ((dy < 0) ? step : -step);
                if (next_off < 0) next_off = 0;
                if (next_off > (int)max_off) next_off = (int)max_off;
                if ((uint8_t)next_off != s_q_offset) {
                    s_q_offset = (uint8_t)next_off;
                    render_queue_rows();
                }
            }
        } else {
            /* 息屏态：上滑亮屏；下滑静默暂停/继续；轻点计次（双击下一首，三击上一首） */
            if (dy <= -50 && ady > adx) {
                s_sleep_taps = 0;
                if (s_tap_timer) lv_timer_pause(s_tap_timer);
                PB_LOGI("swipe up (dy=%d) -> wake", (int)dy);
                pb_power_kick();
            } else if (dy >= 50 && ady > adx) {
                s_sleep_taps = 0;
                if (s_tap_timer) lv_timer_pause(s_tap_timer);
                PB_LOGI("sleep swipe-down (dy=%d) -> play_pause", (int)dy);
                pb_paitune_control_silent("play_pause", RT_NULL, 0);
            } else if (adx < 40 && ady < 40) {
                if (s_sleep_taps < 5) s_sleep_taps++;
                if (s_tap_timer) {
                    lv_timer_reset(s_tap_timer);
                    lv_timer_resume(s_tap_timer);
                }
            }
        }
    }
}

static void on_queue_item_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    /* 若手指从按下到抬起移动 >= 20px，视为滑动翻页/翻歌，屏蔽按钮点击防误触 */
    int32_t dx = (int32_t)s_last_pt.x - (int32_t)s_press_pt.x;
    int32_t dy = (int32_t)s_last_pt.y - (int32_t)s_press_pt.y;
    if ((dx < 0 ? -dx : dx) >= 20 || (dy < 0 ? -dy : dy) >= 20) return;

    intptr_t row = (intptr_t)lv_event_get_user_data(e);
    int idx = (int)s_q_offset + (int)row;
    if (idx >= 0 && (uint8_t)idx < s_ui_q.count) {
        int64_t qid = s_ui_q.items[idx].id;
        if (s_q_now_lbl) {
            lv_label_set_text_fmt(s_q_now_lbl, "正在切至: %s...", s_ui_q.items[idx].title);
        }
        if (qid >= 0) {
            pb_paitune_play_queue_item(qid);
        } else {
            pb_paitune_play_history_item(s_ui_q.items[idx].title, idx);
        }
    }
}

static void render_queue_rows(void)
{
    if (!s_q_list_box) return;
    uint8_t total = s_ui_q.count;
    if (total > UI_MAX_Q_ROWS) {
        uint8_t max_off = (uint8_t)(total - UI_MAX_Q_ROWS);
        if (s_q_offset > max_off) s_q_offset = max_off;
    } else {
        s_q_offset = 0;
    }

    if (s_q_header_lbl) {
        if (total > UI_MAX_Q_ROWS) {
            lv_label_set_text_fmt(s_q_header_lbl, "%s %u-%u/%u",
                                  s_ui_q.app_name[0] ? s_ui_q.app_name : "歌单",
                                  (unsigned)(s_q_offset + 1),
                                  (unsigned)(s_q_offset + UI_MAX_Q_ROWS),
                                  (unsigned)total);
        } else {
            lv_label_set_text_fmt(s_q_header_lbl, "%s · %s",
                                  s_ui_q.app_name[0] ? s_ui_q.app_name : "听歌列表",
                                  s_ui_q.is_real_queue ? "队列" : "最近");
        }
    }

    if (s_q_empty_lbl) {
        if (total == 0) lv_obj_remove_flag(s_q_empty_lbl, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_q_empty_lbl, LV_OBJ_FLAG_HIDDEN);
    }

    for (uint8_t i = 0; i < UI_MAX_Q_ROWS; i++) {
        if (!s_q_row_btns[i] || !s_q_row_lbls[i]) continue;
        uint8_t idx = (uint8_t)(s_q_offset + i);
        if (idx < total) {
            lv_label_set_text_fmt(s_q_row_lbls[i], "%u. %s", (unsigned)(idx + 1), s_ui_q.items[idx].title);
            lv_obj_remove_flag(s_q_row_btns[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_q_row_btns[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void refresh_queue_list_ui(void)
{
    if (!s_q_list_box) return;
    pb_paitune_get_queue_snapshot(&s_ui_q);

    if (s_q_now_lbl) {
        if (s_ui_q.title[0]) {
            lv_label_set_text_fmt(s_q_now_lbl, "%s %s",
                                  s_ui_q.playing ? "正在播:" : "已暂停:",
                                  s_ui_q.title);
        } else {
            lv_label_set_text(s_q_now_lbl, "暂无播放曲目");
        }
    }
    render_queue_rows();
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
    lv_obj_set_style_text_letter_space(lbl, 4, 0);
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

    /* 三页水平滑动 TileView：0=歌词页(右滑) | 1=主控页(默认) | 2=歌单页(左滑) */
    s_tileview = lv_tileview_create(scr);
    lv_obj_set_size(s_tileview, 390, 450);
    lv_obj_set_style_bg_color(s_tileview, lv_color_hex(0x0D1117), 0);
    lv_obj_set_style_bg_opa(s_tileview, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(s_tileview, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_tileview, on_tile_changed_cb, LV_EVENT_VALUE_CHANGED, RT_NULL);

    s_tile_lyric = lv_tileview_add_tile(s_tileview, 0, 0, LV_DIR_RIGHT);
    s_tile_main  = lv_tileview_add_tile(s_tileview, 1, 0, LV_DIR_HOR);
    s_tile_list  = lv_tileview_add_tile(s_tileview, 2, 0, LV_DIR_LEFT);
    lv_tileview_set_tile(s_tileview, s_tile_main, LV_ANIM_OFF);
    lv_obj_remove_flag(s_tile_lyric, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_tile_main, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_tile_list, LV_OBJ_FLAG_SCROLLABLE);

    /* ==================== 第 0 页：右滑实时歌词页 ==================== */
    s_l_title_lbl = make_label(s_tile_lyric, s_font_20, 0x58A6FF);
    lv_obj_set_size(s_l_title_lbl, 330, 30);
    lv_obj_set_style_text_letter_space(s_l_title_lbl, 4, 0);
    lv_label_set_long_mode(s_l_title_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(s_l_title_lbl, LV_ALIGN_TOP_MID, 0, 32);
    lv_label_set_text(s_l_title_lbl, "歌词");

    s_l_prev_lbl = make_label(s_tile_lyric, s_font_20, 0x6E7681);
    lv_obj_set_size(s_l_prev_lbl, 340, 56);
    lv_obj_set_style_text_letter_space(s_l_prev_lbl, 4, 0);
    lv_obj_align(s_l_prev_lbl, LV_ALIGN_CENTER, 0, -76);
    lv_label_set_text(s_l_prev_lbl, "");

    s_l_cur_lbl = make_label(s_tile_lyric, s_font_20, 0xFFFFFF);
    lv_obj_set_size(s_l_cur_lbl, 346, 76);
    lv_obj_set_style_text_letter_space(s_l_cur_lbl, 4, 0);
    lv_obj_align(s_l_cur_lbl, LV_ALIGN_CENTER, 0, 0);
    lv_label_set_text(s_l_cur_lbl, "右滑主页查看实时歌词");

    s_l_next_lbl = make_label(s_tile_lyric, s_font_20, 0x8B949E);
    lv_obj_set_size(s_l_next_lbl, 340, 56);
    lv_obj_set_style_text_letter_space(s_l_next_lbl, 4, 0);
    lv_obj_align(s_l_next_lbl, LV_ALIGN_CENTER, 0, 78);
    lv_label_set_text(s_l_next_lbl, "");

    lv_obj_t *l_hint = make_label(s_tile_lyric, s_font_20, 0x6E7681);
    lv_obj_align(l_hint, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_label_set_text(l_hint, "左滑返回主控页");

    /* 隐藏顶部冗余状态行，仅保留隐藏对象兼容旧 API */
    s_status=make_label(s_tile_main,s_font_20,0x8B949E);
    lv_obj_add_flag(s_status,LV_OBJ_FLAG_HIDDEN);

    s_battery=make_label(s_tile_main,LV_FONT_DEFAULT,0x80FF80);
    lv_obj_align(s_battery,LV_ALIGN_TOP_RIGHT,-36,16);
    lv_label_set_text(s_battery,"");

    s_face = RT_NULL;

    s_activation=make_label(s_tile_main,s_font_48,0xFFD24D);
    lv_obj_align(s_activation,LV_ALIGN_CENTER,0,-30);
    lv_obj_add_flag(s_activation,LV_OBJ_FLAG_HIDDEN);

    /* 1. 目标听歌软件切换胶囊（24pt 大字 + 4px 字距） */
    lv_obj_t *btn_app = make_music_btn(s_tile_main, "切换软件", s_font_24, 286, 54, 0x1F6FEB, 1, &s_music_app_lbl);
    lv_obj_align(btn_app, LV_ALIGN_TOP_MID, 0, 44);

    /* 隐藏暂不展示的曲目标题行 */
    s_music_title_lbl = make_label(s_tile_main, s_font_24, 0xFFFFFF);
    lv_obj_add_flag(s_music_title_lbl, LV_OBJ_FLAG_HIDDEN);

    /* 2. 仅显示音量（24pt 大字清晰居中） */
    s_music_meta_lbl = make_label(s_tile_main, s_font_24, 0x58A6FF);
    lv_obj_set_width(s_music_meta_lbl, 290);
    lv_label_set_long_mode(s_music_meta_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(s_music_meta_lbl, LV_ALIGN_TOP_MID, 0, 114);
    lv_label_set_text(s_music_meta_lbl, "音量 --%");

    /* 3. 主播控行：大符号按钮 */
    lv_obj_t *b_prev = make_music_btn(s_tile_main, LV_SYMBOL_PREV, LV_FONT_DEFAULT, 88, 72, 0x21262D, 2, RT_NULL);
    lv_obj_align(b_prev, LV_ALIGN_TOP_MID, -100, 166);

    lv_obj_t *b_play = make_music_btn(s_tile_main, LV_SYMBOL_PLAY, LV_FONT_DEFAULT, 96, 72, 0x238636, 3, &s_music_play_lbl);
    lv_obj_align(b_play, LV_ALIGN_TOP_MID, 0, 166);

    lv_obj_t *b_next = make_music_btn(s_tile_main, LV_SYMBOL_NEXT, LV_FONT_DEFAULT, 88, 72, 0x21262D, 4, RT_NULL);
    lv_obj_align(b_next, LV_ALIGN_TOP_MID, 100, 166);

    /* 4. 音量与同步行：简洁 - / 同步 / + */
    lv_obj_t *b_vdn = make_music_btn(s_tile_main, LV_SYMBOL_MINUS, LV_FONT_DEFAULT, 88, 56, 0x30363D, 5, RT_NULL);
    lv_obj_align(b_vdn, LV_ALIGN_TOP_MID, -100, 256);

    lv_obj_t *b_sync = make_music_btn(s_tile_main, "同步", s_font_20, 96, 56, 0x30363D, 6, RT_NULL);
    lv_obj_align(b_sync, LV_ALIGN_TOP_MID, 0, 256);

    lv_obj_t *b_vup = make_music_btn(s_tile_main, LV_SYMBOL_PLUS, LV_FONT_DEFAULT, 88, 56, 0x30363D, 7, RT_NULL);
    lv_obj_align(b_vup, LV_ALIGN_TOP_MID, 100, 256);

    /* 5. 底部简洁语音唤醒提示区 */
    s_chat=make_label(s_tile_main,s_font_20,0x8B949E);
    lv_obj_set_size(s_chat,284,60);
    lv_label_set_long_mode(s_chat,LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(s_chat,LV_ALIGN_BOTTOM_MID,0,-26);
    lv_label_set_text(s_chat,"右滑歌词 · 左滑歌单");

    /* ==================== 第 2 页：左滑歌曲列表页 ==================== */
    s_q_header_lbl = make_label(s_tile_list, s_font_20, 0x58A6FF);
    lv_obj_set_width(s_q_header_lbl, 240);
    lv_obj_set_style_text_align(s_q_header_lbl, LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_long_mode(s_q_header_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(s_q_header_lbl, LV_ALIGN_TOP_LEFT, 24, 24);
    lv_label_set_text(s_q_header_lbl, "当前歌曲列表");

    lv_obj_t *b_qref = make_music_btn(s_tile_list, "刷新", s_font_20, 76, 38, 0x21262D, 8, RT_NULL);
    lv_obj_align(b_qref, LV_ALIGN_TOP_RIGHT, -22, 18);

    /* 当前播放曲目卡片 */
    lv_obj_t *now_card = lv_obj_create(s_tile_list);
    lv_obj_set_size(now_card, 346, 52);
    lv_obj_align(now_card, LV_ALIGN_TOP_MID, 0, 68);
    lv_obj_set_style_bg_color(now_card, lv_color_hex(0x161B22), 0);
    lv_obj_set_style_bg_opa(now_card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(now_card, 14, 0);
    lv_obj_set_style_border_width(now_card, 1, 0);
    lv_obj_set_style_border_color(now_card, lv_color_hex(0x1F6FEB), 0);
    lv_obj_set_style_pad_hor(now_card, 12, 0);
    lv_obj_remove_flag(now_card, LV_OBJ_FLAG_SCROLLABLE);

    s_q_now_lbl = make_label(now_card, s_font_20, 0xFFFFFF);
    lv_obj_set_size(s_q_now_lbl, 318, 28);
    lv_obj_set_style_text_align(s_q_now_lbl, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_letter_space(s_q_now_lbl, 4, 0);
    lv_label_set_long_mode(s_q_now_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(s_q_now_lbl, LV_ALIGN_LEFT_MID, 0, 0);
    lv_label_set_text(s_q_now_lbl, "等待同步当前曲目...");

    /* 固定 6 行窗口容器（关闭原生滚动避免抢手势，靠上下滑切换窗口偏移） */
    s_q_list_box = lv_obj_create(s_tile_list);
    lv_obj_set_size(s_q_list_box, 350, 282);
    lv_obj_align(s_q_list_box, LV_ALIGN_TOP_MID, 0, 128);
    lv_obj_set_style_bg_opa(s_q_list_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_q_list_box, 0, 0);
    lv_obj_set_style_pad_all(s_q_list_box, 4, 0);
    lv_obj_set_style_pad_row(s_q_list_box, 8, 0);
    lv_obj_set_flex_flow(s_q_list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(s_q_list_box, LV_OBJ_FLAG_SCROLLABLE);

    s_q_empty_lbl = make_label(s_q_list_box, s_font_20, 0x8B949E);
    lv_obj_set_width(s_q_empty_lbl, 326);
    lv_label_set_text(s_q_empty_lbl, "暂无曲目记录，切歌后点刷新");

    for (uint8_t i = 0; i < UI_MAX_Q_ROWS; i++) {
        lv_obj_t *row = lv_button_create(s_q_list_box);
        lv_obj_set_size(row, 336, 48);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x161B22), 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x1F6FEB), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(row, 14, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_hor(row, 12, 0);
        lv_obj_add_event_cb(row, on_queue_item_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *lbl = lv_label_create(row);
        lv_obj_set_style_text_font(lbl, s_font_20, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xF0F6FC), 0);
        lv_obj_set_style_text_letter_space(lbl, 4, 0);
        lv_obj_set_size(lbl, 306, 28);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_DOTS);
        lv_label_set_text(lbl, "");
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 0, 0);

        s_q_row_btns[i] = row;
        s_q_row_lbls[i] = lbl;
    }

    lv_obj_t *q_hint = make_label(s_tile_list, s_font_20, 0x6E7681);
    lv_obj_align(q_hint, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_label_set_text(q_hint, "上下滑翻歌 · 右滑返回");

    /* 全屏纯黑软息屏遮罩（AMOLED 像素不发光 + 保留触摸芯片以支持双击唤醒） */
    s_sleep_overlay = lv_obj_create(scr);
    lv_obj_set_size(s_sleep_overlay, 390, 450);
    lv_obj_set_pos(s_sleep_overlay, 0, 0);
    lv_obj_set_style_bg_color(s_sleep_overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_sleep_overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_sleep_overlay, 0, 0);
    lv_obj_set_style_radius(s_sleep_overlay, 0, 0);
    lv_obj_remove_flag(s_sleep_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_sleep_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_sleep_overlay, LV_OBJ_FLAG_HIDDEN);

    /* 息屏连击判别定时器（380ms 窗口：双击下一首，三击上一首） */
    s_tap_timer = lv_timer_create(on_sleep_tap_timer_cb, 380, RT_NULL);
    if (s_tap_timer) lv_timer_pause(s_tap_timer);

    /* 歌词页自动轮询定时器（2s 刷新一次，仅在歌词页且亮屏时运行） */
    s_lyric_timer = lv_timer_create(on_lyric_timer_cb, 2000, RT_NULL);
    if (s_lyric_timer) lv_timer_pause(s_lyric_timer);

    /* 25ms 轮询触摸输入状态与坐标，100% 捕获滑动与息屏连击（不受 tileview 吞事件影响） */
    lv_timer_create(poll_touch_gesture_cb, 25, RT_NULL);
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
                    lv_label_set_text(s_music_meta_lbl, "手机未连接");
                    lv_obj_set_style_text_color(s_music_meta_lbl, lv_color_hex(0xF85149), 0);
                } else {
                    lv_label_set_text_fmt(s_music_meta_lbl, "音量 %u%%", (unsigned int)p->volume);
                    lv_obj_set_style_text_color(s_music_meta_lbl, lv_color_hex(0x58A6FF), 0);
                }
            }
            if (s_music_play_lbl) {
                lv_label_set_text(s_music_play_lbl, p->playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
            }
        }
        break;
    }
    case UI_MSG_QUEUE:
        refresh_queue_list_ui();
        break;
    case UI_MSG_LYRIC:
        refresh_lyric_ui();
        break;
    case UI_MSG_SCREEN:
    {
        bool on = (msg->flag != 0);
        if (!on) {
            s_sleeping = true;
            s_sleep_taps = 0;
            if (s_tap_timer) lv_timer_pause(s_tap_timer);
            if (s_sleep_overlay) lv_obj_remove_flag(s_sleep_overlay, LV_OBJ_FLAG_HIDDEN);
        } else {
            s_sleeping = false;
            s_sleep_taps = 0;
            if (s_tap_timer) lv_timer_pause(s_tap_timer);
            if (s_sleep_overlay) lv_obj_add_flag(s_sleep_overlay, LV_OBJ_FLAG_HIDDEN);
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
    /* 复用单一 20pt TinyTTF 实例并硬性限制字形缓存上限为 48 字，彻底防止滚动歌词撑爆内部 SRAM */
    s_font_20=lv_tiny_ttf_create_data_ex(pb_font_cn,pb_font_cn_size,20,LV_FONT_KERNING_NONE,48);
    s_font_24=s_font_20;
    s_font_48=s_font_20;
    if (!s_font_20)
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

L2_CACHE_NON_RET_BSS_SECT_BEGIN(pb_ui_psram)
ALIGN(8) static uint8_t s_ui_stack[12288] L2_CACHE_NON_RET_BSS_SECT(pb_ui_psram);
L2_CACHE_NON_RET_BSS_SECT_END
static struct rt_thread s_ui_thread;

rt_err_t pb_ui_init(void)
{
    if (s_ui_mq) return -RT_ERROR;
    s_ui_mq=rt_mq_create("pb_uiq",sizeof(ui_msg_t),UI_QUEUE_LEN,RT_IPC_FLAG_FIFO);
    if (!s_ui_mq) return -RT_ENOMEM;
    rt_err_t rc = rt_thread_init(&s_ui_thread,"pb_ui",ui_thread_entry,RT_NULL,
        s_ui_stack,sizeof(s_ui_stack),PAIBOT_UI_THREAD_PRIORITY,10);
    if (rc != RT_EOK) { rt_mq_delete(s_ui_mq); s_ui_mq=RT_NULL; return rc; }
    return rt_thread_startup(&s_ui_thread);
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
