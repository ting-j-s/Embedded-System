#define LOG_TAG "paitune"
#include <rtthread.h>
#include <finsh.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mem_section.h"
#include "pb_paitune.h"
#include "pb_http.h"
#include "pb_net.h"
#include "pb_ui.h"
#include "pb_power.h"
#include "pb_log.h"

#define PT_PORT         18080
#define PT_STACK_SIZE   6144
#define PT_THREAD_PRIO  16
#define PT_MQ_LEN       6

typedef enum {
    PT_CMD_SYNC         = 0,
    PT_CMD_CTRL         = 1,
    PT_CMD_AI           = 2,
    PT_CMD_QUEUE        = 3,
    PT_CMD_PLAY_QUEUE   = 4,
    PT_CMD_PLAY_HISTORY = 5,
    PT_CMD_LYRIC        = 6
} pt_cmd_type_t;

typedef struct {
    uint8_t type;
    int value;
    int64_t queue_id;
    char action[20];
    char app[MUSIC_PKG_MAX];
    char text[96];
} pt_cmd_t;

/* 栈、消息队列缓冲与静态状态全部放入 PSRAM (0x600xxxxx)，零内部 SRAM 堆占用 */
L2_CACHE_NON_RET_BSS_SECT_BEGIN(pb_pt_psram)
ALIGN(8) static uint8_t s_pt_stack[PT_STACK_SIZE] L2_CACHE_NON_RET_BSS_SECT(pb_pt_psram);
ALIGN(4) static uint8_t s_pt_mq_pool[(sizeof(pt_cmd_t) + sizeof(void *)) * PT_MQ_LEN] L2_CACHE_NON_RET_BSS_SECT(pb_pt_psram);
static music_fsm_t s_fsm L2_CACHE_NON_RET_BSS_SECT(pb_pt_psram);
static music_queue_t s_queue L2_CACHE_NON_RET_BSS_SECT(pb_pt_psram);
static music_queue_t s_queue_parse_buf L2_CACHE_NON_RET_BSS_SECT(pb_pt_psram);
static music_lyric_t s_lyric L2_CACHE_NON_RET_BSS_SECT(pb_pt_psram);
static music_lyric_t s_lyric_parse_buf L2_CACHE_NON_RET_BSS_SECT(pb_pt_psram);
L2_CACHE_NON_RET_BSS_SECT_END

static struct rt_thread s_pt_thread;
static struct rt_messagequeue s_pt_mq_obj;
static rt_mq_t s_pt_mq;
static rt_mutex_t s_pt_lock;
static volatile bool s_lyric_inflight;
static char s_host[32] = "192.168.44.1";

static void push_ui_update(void)
{
    music_fsm_t snap;
    pb_paitune_get_snapshot(&snap);
    pb_ui_set_music(
        snap.status.selected_name[0] ? snap.status.selected_name : "未选中听歌软件",
        snap.status.title[0] ? snap.status.title : "等待同步曲目...",
        snap.status.artist,
        snap.status.playing,
        snap.status.volume,
        music_state_str(snap.state),
        snap.last_error);
}

static void handle_cmd(const pt_cmd_t *cmd)
{
    char url[96];
    char req_body[256];
    char *resp = RT_NULL;
    size_t resp_len = 0;
    int code = -1;
    rt_uint32_t t0 = rt_tick_get_millisecond();

    if (cmd->type == PT_CMD_SYNC) {
        rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
        int ok = music_fsm_begin_sync(&s_fsm);
        rt_mutex_release(s_pt_lock);
        if (ok != 0) {
            push_ui_update();
            return;
        }
        rt_snprintf(url, sizeof(url), "http://%s:%d/api/status", s_host, PT_PORT);
        code = pb_http_get(url, &resp, &resp_len);
    } else if (cmd->type == PT_CMD_CTRL) {
        char target_app[MUSIC_PKG_MAX];
        rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
        if (cmd->app[0]) {
            rt_snprintf(target_app, sizeof(target_app), "%s", cmd->app);
        } else {
            rt_snprintf(target_app, sizeof(target_app), "%s", s_fsm.status.selected_app);
        }
        int ok = music_fsm_begin_send(&s_fsm);
        rt_mutex_release(s_pt_lock);
        if (ok != 0) {
            PB_LOGW("ctrl '%s' while offline -> trigger reconnect", cmd->action);
            if (!pb_net_is_up()) pb_net_request_pan();
            push_ui_update();
            return;
        }
        if (music_build_control_json(target_app, cmd->action, cmd->value, req_body, sizeof(req_body)) <= 0) {
            rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
            music_fsm_on_response(&s_fsm, -2, NULL);
            rt_mutex_release(s_pt_lock);
            push_ui_update();
            return;
        }
        rt_snprintf(url, sizeof(url), "http://%s:%d/api/control", s_host, PT_PORT);
        code = pb_http_post_json(url, req_body, &resp, &resp_len);
    } else if (cmd->type == PT_CMD_PLAY_HISTORY) {
        char target_app[MUSIC_PKG_MAX];
        rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
        rt_snprintf(target_app, sizeof(target_app), "%s", s_fsm.status.selected_app);
        int ok = music_fsm_begin_send(&s_fsm);
        rt_mutex_release(s_pt_lock);
        if (ok != 0) {
            if (!pb_net_is_up()) pb_net_request_pan();
            push_ui_update();
            return;
        }
        if (music_build_history_play_json(target_app, cmd->text, cmd->value, req_body, sizeof(req_body)) <= 0) {
            rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
            music_fsm_on_response(&s_fsm, -2, NULL);
            rt_mutex_release(s_pt_lock);
            push_ui_update();
            return;
        }
        rt_snprintf(url, sizeof(url), "http://%s:%d/api/control", s_host, PT_PORT);
        code = pb_http_post_json(url, req_body, &resp, &resp_len);
    } else if (cmd->type == PT_CMD_AI) {
        rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
        int ok = music_fsm_begin_send(&s_fsm);
        rt_mutex_release(s_pt_lock);
        if (ok != 0) {
            PB_LOGW("ctrl '%s' while offline -> trigger reconnect", cmd->action);
            if (!pb_net_is_up()) pb_net_request_pan();
            push_ui_update();
            return;
        }
        if (music_build_ai_json(cmd->text, req_body, sizeof(req_body)) <= 0) {
            rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
            music_fsm_on_response(&s_fsm, -2, NULL);
            rt_mutex_release(s_pt_lock);
            push_ui_update();
            return;
        }
        pb_ui_set_chat("DeepSeek 正在解析音乐指令...", false);
        rt_snprintf(url, sizeof(url), "http://%s:%d/api/ai", s_host, PT_PORT);
        code = pb_http_post_json(url, req_body, &resp, &resp_len);
    } else if (cmd->type == PT_CMD_QUEUE) {
        rt_snprintf(url, sizeof(url), "http://%s:%d/api/queue", s_host, PT_PORT);
        code = pb_http_get(url, &resp, &resp_len);
        rt_uint32_t rtt = rt_tick_get_millisecond() - t0;
        PB_LOGI("cmd=3 action=queue http=%d rtt=%u ms len=%u", code, (unsigned)rtt, (unsigned)resp_len);
        if (code == 200 && resp) {
            if (music_parse_queue_json(resp, &s_queue_parse_buf) == 0) {
                rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
                s_queue = s_queue_parse_buf;
                rt_mutex_release(s_pt_lock);
                pb_ui_notify_queue_updated();
            }
        }
        if (resp) rt_free(resp);
        return;
    } else if (cmd->type == PT_CMD_LYRIC) {
        rt_snprintf(url, sizeof(url), "http://%s:%d/api/lyric", s_host, PT_PORT);
        code = pb_http_get(url, &resp, &resp_len);
        if (code == 200 && resp) {
            if (music_parse_lyric_json(resp, &s_lyric_parse_buf) == 0) {
                rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
                s_lyric = s_lyric_parse_buf;
                rt_mutex_release(s_pt_lock);
                pb_ui_notify_lyric_updated();
            }
        }
        if (resp) rt_free(resp);
        s_lyric_inflight = false;
        return;
    } else if (cmd->type == PT_CMD_PLAY_QUEUE) {
        char target_app[MUSIC_PKG_MAX];
        rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
        rt_snprintf(target_app, sizeof(target_app), "%s", s_fsm.status.selected_app);
        int ok = music_fsm_begin_send(&s_fsm);
        rt_mutex_release(s_pt_lock);
        if (ok != 0) {
            if (!pb_net_is_up()) pb_net_request_pan();
            push_ui_update();
            return;
        }
        if (music_build_queue_play_json(target_app, cmd->queue_id, req_body, sizeof(req_body)) <= 0) {
            rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
            music_fsm_on_response(&s_fsm, -2, NULL);
            rt_mutex_release(s_pt_lock);
            push_ui_update();
            return;
        }
        rt_snprintf(url, sizeof(url), "http://%s:%d/api/control", s_host, PT_PORT);
        code = pb_http_post_json(url, req_body, &resp, &resp_len);
    } else if (cmd->type == PT_CMD_PLAY_HISTORY) {
        char target_app[MUSIC_PKG_MAX];
        rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
        rt_snprintf(target_app, sizeof(target_app), "%s", s_fsm.status.selected_app);
        int ok = music_fsm_begin_send(&s_fsm);
        rt_mutex_release(s_pt_lock);
        if (ok != 0) {
            if (!pb_net_is_up()) pb_net_request_pan();
            push_ui_update();
            return;
        }
        if (music_build_history_play_json(target_app, cmd->text, cmd->value, req_body, sizeof(req_body)) <= 0) {
            rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
            music_fsm_on_response(&s_fsm, -2, NULL);
            rt_mutex_release(s_pt_lock);
            push_ui_update();
            return;
        }
        rt_snprintf(url, sizeof(url), "http://%s:%d/api/control", s_host, PT_PORT);
        code = pb_http_post_json(url, req_body, &resp, &resp_len);
    }

    rt_uint32_t rtt = rt_tick_get_millisecond() - t0;
    PB_LOGI("cmd=%u action=%s http=%d rtt=%u ms len=%u",
            (unsigned)cmd->type, cmd->action, code, (unsigned)rtt, (unsigned)resp_len);

    rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
    int rc = music_fsm_on_response(&s_fsm, code, resp);
    rt_mutex_release(s_pt_lock);

    if (cmd->type == PT_CMD_AI) {
        if (rc == 0) {
            pb_ui_set_chat("DeepSeek 已执行手机音乐指令", false);
        } else {
            pb_ui_set_chat("DeepSeek 执行失败，请检查手机端配置", false);
        }
    }

    if (resp) {
        rt_free(resp);
    }
    push_ui_update();
    if ((cmd->type == PT_CMD_PLAY_QUEUE || cmd->type == PT_CMD_PLAY_HISTORY) && rc == 0) {
        pb_paitune_fetch_queue();
    }
}

static void pt_thread_entry(void *param)
{
    (void)param;
    pt_cmd_t cmd;
    PB_LOGI("paitune worker started (host=%s:%d)", s_host, PT_PORT);
    while (1) {
        if (rt_mq_recv(s_pt_mq, &cmd, sizeof(cmd), RT_WAITING_FOREVER) == RT_EOK) {
            handle_cmd(&cmd);
        }
    }
}

rt_err_t pb_paitune_init(void)
{
    if (s_pt_mq) return RT_EOK;
    s_pt_lock = rt_mutex_create("pt_lock", RT_IPC_FLAG_PRIO);
    if (!s_pt_lock) return -RT_ENOMEM;
    music_fsm_init(&s_fsm);

    if (rt_mq_init(&s_pt_mq_obj, "pt_mq", s_pt_mq_pool, sizeof(pt_cmd_t),
                   sizeof(s_pt_mq_pool), RT_IPC_FLAG_FIFO) != RT_EOK) {
        return -RT_ENOMEM;
    }
    s_pt_mq = &s_pt_mq_obj;

    rt_err_t rc = rt_thread_init(&s_pt_thread, "pt_net", pt_thread_entry, RT_NULL,
                                 s_pt_stack, sizeof(s_pt_stack), PT_THREAD_PRIO, 10);
    if (rc != RT_EOK) return rc;
    rt_thread_startup(&s_pt_thread);
    return RT_EOK;
}

void pb_paitune_on_net(bool up, uint32_t ipv4_addr)
{
    if (!s_pt_lock) return;
    rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
    if (up && ipv4_addr != 0U) {
        unsigned a = (unsigned)(ipv4_addr & 0xFFU);
        unsigned b = (unsigned)((ipv4_addr >> 8) & 0xFFU);
        unsigned c = (unsigned)((ipv4_addr >> 16) & 0xFFU);
        rt_snprintf(s_host, sizeof(s_host), "%u.%u.%u.1", a, b, c);
        PB_LOGI("auto phone gateway host=%s:%d", s_host, PT_PORT);
    }
    music_fsm_on_net(&s_fsm, up);
    rt_mutex_release(s_pt_lock);
    push_ui_update();
    if (up) {
        pb_paitune_sync();
    }
}

void pb_paitune_sync(void)
{
    if (!s_pt_mq) return;
    if (s_pt_lock) {
        rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
        bool busy = (s_fsm.state == MUSIC_STATE_SYNCING || s_fsm.state == MUSIC_STATE_SENDING);
        rt_mutex_release(s_pt_lock);
        if (busy) return;
    }
    pt_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = PT_CMD_SYNC;
    rt_snprintf(cmd.action, sizeof(cmd.action), "status");
    (void)rt_mq_send(s_pt_mq, &cmd, sizeof(cmd));
}

static void enqueue_control(const char *action, const char *app, int value, bool wake)
{
    if (!s_pt_mq || !action || !action[0]) return;
    if (wake) pb_power_kick();
    if (!pb_net_is_up()) {
        PB_LOGI("control '%s' while net down -> request PAN", action);
        pb_net_request_pan();
        push_ui_update();
        return;
    }
    pt_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = PT_CMD_CTRL;
    cmd.value = value;
    rt_snprintf(cmd.action, sizeof(cmd.action), "%s", action);
    if (app && app[0]) {
        rt_snprintf(cmd.app, sizeof(cmd.app), "%s", app);
    }
    if (rt_mq_send(s_pt_mq, &cmd, sizeof(cmd)) != RT_EOK) {
        PB_LOGW("pt_mq full, drop control %s", action);
    }
}

void pb_paitune_control(const char *action, const char *app, int value)
{
    enqueue_control(action, app, value, true);
}

void pb_paitune_control_silent(const char *action, const char *app, int value)
{
    enqueue_control(action, app, value, false);
}

void pb_paitune_cycle_app(void)
{
    if (!s_pt_lock) return;
    pb_power_kick();
    char next_pkg[MUSIC_PKG_MAX];
    next_pkg[0] = '\0';
    rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
    const char *pkg = music_fsm_cycle_app(&s_fsm);
    if (pkg) {
        rt_snprintf(next_pkg, sizeof(next_pkg), "%s", pkg);
    }
    rt_mutex_release(s_pt_lock);

    if (next_pkg[0]) {
        push_ui_update();
        pb_paitune_control("select_app", next_pkg, 0);
    } else {
        pb_paitune_sync();
    }
}

void pb_paitune_ai(const char *text)
{
    if (!s_pt_mq || !text || !text[0]) return;
    pb_power_kick();
    pt_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = PT_CMD_AI;
    rt_snprintf(cmd.action, sizeof(cmd.action), "ai");
    rt_snprintf(cmd.text, sizeof(cmd.text), "%s", text);
    (void)rt_mq_send(s_pt_mq, &cmd, sizeof(cmd));
}

bool pb_paitune_try_voice_text(const char *stt_text)
{
    if (!stt_text || !stt_text[0]) return false;
    static const char *const k_words[] = {
        "音乐", "歌", "播放", "暂停", "停播", "下一首", "上一首", "切歌", "首",
        "列表", "歌单", "第", "听", "播", "切到", "换成",
        "音量", "声音", "大声", "小声", "网易云", "酷狗", "QQ", "汽水", "酷我"
    };
    for (size_t i = 0; i < sizeof(k_words) / sizeof(k_words[0]); i++) {
        if (strstr(stt_text, k_words[i]) != NULL) {
            PB_LOGI("voice music intent matched -> DeepSeek: %s", stt_text);
            pb_paitune_ai(stt_text);
            return true;
        }
    }
    return false;
}

void pb_paitune_get_snapshot(music_fsm_t *out)
{
    if (!out || !s_pt_lock) return;
    rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
    *out = s_fsm;
    rt_mutex_release(s_pt_lock);
}

bool pb_paitune_is_ready(void)
{
    if (!s_pt_lock) return false;
    rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
    bool ready = (s_fsm.state == MUSIC_STATE_READY);
    rt_mutex_release(s_pt_lock);
    return ready;
}

void pb_paitune_fetch_queue(void)
{
    if (!s_pt_mq) return;
    pt_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = PT_CMD_QUEUE;
    rt_snprintf(cmd.action, sizeof(cmd.action), "queue");
    (void)rt_mq_send(s_pt_mq, &cmd, sizeof(cmd));
}

void pb_paitune_play_queue_item(int64_t queue_id)
{
    if (!s_pt_mq || queue_id < 0) return;
    pb_power_kick();
    pt_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = PT_CMD_PLAY_QUEUE;
    cmd.queue_id = queue_id;
    rt_snprintf(cmd.action, sizeof(cmd.action), "play_queue_item");
    (void)rt_mq_send(s_pt_mq, &cmd, sizeof(cmd));
}

void pb_paitune_play_history_item(const char *title, int index)
{
    if (!s_pt_mq || !title || !title[0]) return;
    pb_power_kick();
    pt_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = PT_CMD_PLAY_HISTORY;
    cmd.value = index;
    rt_snprintf(cmd.action, sizeof(cmd.action), "play_history");
    rt_snprintf(cmd.text, sizeof(cmd.text), "%s", title);
    (void)rt_mq_send(s_pt_mq, &cmd, sizeof(cmd));
}

void pb_paitune_get_queue_snapshot(music_queue_t *out)
{
    if (!out || !s_pt_lock) return;
    rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
    *out = s_queue;
    rt_mutex_release(s_pt_lock);
}

void pb_paitune_fetch_lyric(void)
{
    if (!s_pt_mq || !pb_net_is_up() || s_lyric_inflight) return;
    s_lyric_inflight = true;
    pt_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = PT_CMD_LYRIC;
    rt_snprintf(cmd.action, sizeof(cmd.action), "lyric");
    if (rt_mq_send(s_pt_mq, &cmd, sizeof(cmd)) != RT_EOK) {
        s_lyric_inflight = false;
    }
}

void pb_paitune_get_lyric_snapshot(music_lyric_t *out)
{
    if (!out || !s_pt_lock) return;
    rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
    *out = s_lyric;
    rt_mutex_release(s_pt_lock);
}

/* ==================== MSH 调试与验收命令 ==================== */
static int cmd_pt_status(int argc, char **argv)
{
    (void)argc; (void)argv;
    pb_paitune_sync();
    rt_thread_mdelay(400);
    music_fsm_t snap;
    pb_paitune_get_snapshot(&snap);
    rt_kprintf("host=%s:%d state=%s playing=%d vol=%u%% err=%s\n",
               s_host, PT_PORT, music_state_str(snap.state),
               snap.status.playing ? 1 : 0, (unsigned)snap.status.volume,
               snap.last_error);
    rt_kprintf("selected=%s (%s) title=%s artist=%s apps=%u\n",
               snap.status.selected_name, snap.status.selected_app,
               snap.status.title, snap.status.artist, (unsigned)snap.status.app_count);
    for (uint8_t i = 0; i < snap.status.app_count; i++) {
        rt_kprintf("  [%u] %s (%s) playing=%d\n", (unsigned)i,
                   snap.status.apps[i].name, snap.status.apps[i].package,
                   snap.status.apps[i].playing ? 1 : 0);
    }
    return 0;
}
MSH_CMD_EXPORT_ALIAS(cmd_pt_status, pt_status, sync and show PaiTune music status);

static int cmd_pt_ctrl(int argc, char **argv)
{
    if (argc < 2) {
        rt_kprintf("usage: pt_ctrl <play|pause|play_pause|next|prev|vol_up|vol_down|vol_set|select_app> [app] [val]\n");
        return -RT_EINVAL;
    }
    const char *app = (argc >= 3 && strcmp(argv[2], "-") != 0) ? argv[2] : NULL;
    int val = (argc >= 4) ? atoi(argv[3]) : 50;
    pb_paitune_control(argv[1], app, val);
    return 0;
}
MSH_CMD_EXPORT_ALIAS(cmd_pt_ctrl, pt_ctrl, send PaiTune music control command);

static int cmd_pt_ai(int argc, char **argv)
{
    if (argc < 2) {
        rt_kprintf("usage: pt_ai <natural language instruction>\n");
        return -RT_EINVAL;
    }
    char buf[128];
    size_t pos = 0;
    buf[0] = '\0';
    for (int i = 1; i < argc && pos + 2 < sizeof(buf); i++) {
        if (i > 1) buf[pos++] = ' ';
        int n = rt_snprintf(buf + pos, sizeof(buf) - pos, "%s", argv[i]);
        if (n > 0) pos += (size_t)n;
    }
    pb_paitune_ai(buf);
    return 0;
}
MSH_CMD_EXPORT_ALIAS(cmd_pt_ai, pt_ai, send natural language music instruction to DeepSeek);

static int cmd_pt_host(int argc, char **argv)
{
    if (argc == 2) {
        rt_snprintf(s_host, sizeof(s_host), "%s", argv[1]);
        rt_kprintf("PaiTune host set to %s:%d\n", s_host, PT_PORT);
        pb_paitune_sync();
    } else {
        rt_kprintf("PaiTune host = %s:%d\n", s_host, PT_PORT);
    }
    return 0;
}
MSH_CMD_EXPORT_ALIAS(cmd_pt_host, pt_host, get or set Android companion IP);

static int cmd_pt_queue(int argc, char **argv)
{
    (void)argc; (void)argv;
    pb_paitune_fetch_queue();
    rt_thread_mdelay(450);
    rt_mutex_take(s_pt_lock, RT_WAITING_FOREVER);
    rt_kprintf("app=%s source=%s now=%s - %s count=%u\n",
               s_queue.app_name, s_queue.is_real_queue ? "queue" : "history",
               s_queue.title, s_queue.artist, (unsigned)s_queue.count);
    for (uint8_t i = 0; i < s_queue.count; i++) {
        rt_kprintf("  [%u] id=%d %s - %s\n", (unsigned)i,
                   (int)s_queue.items[i].id, s_queue.items[i].title, s_queue.items[i].artist);
    }
    rt_mutex_release(s_pt_lock);
    return 0;
}
MSH_CMD_EXPORT_ALIAS(cmd_pt_queue, pt_queue, fetch and print current app song list);
