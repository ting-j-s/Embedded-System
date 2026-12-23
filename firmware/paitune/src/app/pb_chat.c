#define LOG_TAG "chat"
#include <string.h>
#include <finsh.h>
#include "pb_chat.h"
#include "pb_board.h"
#include "pb_ui.h"
#include "pb_voice.h"
#include "pb_kws.h"
#include "pb_ws.h"
#include "pb_power.h"
#include "pb_paitune.h"
#include "pb_log.h"

#ifdef PAIBOT_AEC_REALTIME
#define REALTIME_DEFAULT 1
#else
#define REALTIME_DEFAULT 0
#endif

static pb_chat_fsm_t s_fsm;
static char s_session[64];
static bool s_request_active;
static bool s_drop_stale_tts;
static bool s_wake_verify;

bool pb_chat_is_wake_verifying(void) { return s_wake_verify; }

static bool contains_ci(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i]) {
            char a = p[i];
            char b = needle[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static bool is_singer_wake_word(const char *text)
{
    if (!text || !text[0]) return false;
    if (contains_ci(text, "singer") || contains_ci(text, "sing")) return true;
    static const char *const k_wake[] = {
        "辛格", "森格", "森哥", "星格", "欣格"
    };
    for (size_t i = 0; i < sizeof(k_wake) / sizeof(k_wake[0]); i++) {
        if (strstr(text, k_wake[i]) != NULL) return true;
    }
    return false;
}

static uint32_t now_ms(void)
{
    return (uint32_t)rt_tick_get_millisecond();
}

static void send_json(char *json)
{
    if (!json)
        return;
    PB_LOGI(">> %s", json);
    if (pb_ws_is_connected())
        pb_ws_send_text(json);
    pb_protocol_free(json);
}

static void on_enter(pb_chat_state_t state, pb_chat_state_t from)
{
    switch (state)
    {
    case PB_CHAT_BOOT:
        pb_ui_set_status("启动中");
        pb_led_set_mode(PB_LED_BOOT);
        break;
    case PB_CHAT_CONNECTING:
        pb_ui_set_status("连接中");
        pb_ui_set_emotion("sleepy");
        pb_led_set_mode(PB_LED_CONNECTING);
        break;
    case PB_CHAT_IDLE:
        pb_ui_set_status("待命");
        pb_ui_set_emotion("neutral");
        pb_led_set_mode(PB_LED_OFF);
        if (from == PB_CHAT_CONNECTING)
            pb_ui_set_chat("喊“singer”唤醒，或左滑看歌单", false);
        s_wake_verify = false;
        pb_kws_start();
        break;
    case PB_CHAT_LISTENING:
        pb_kws_stop();
        pb_ui_set_status(s_fsm.mode == PB_CHAT_MODE_REALTIME ? "实时聆听中" :
                         (s_fsm.mode == PB_CHAT_MODE_AUTO ? "自动聆听中" : "聆听中"));
        pb_ui_set_emotion("neutral");
        pb_led_set_mode(PB_LED_LISTENING);
        break;
    case PB_CHAT_THINKING:
        pb_kws_stop();
        pb_ui_set_status("思考中");
        pb_ui_set_emotion("thinking");
        pb_led_set_mode(PB_LED_THINKING);
        break;
    case PB_CHAT_SPEAKING:
        pb_kws_stop();
        pb_ui_set_status("说话中");
        pb_led_set_mode(PB_LED_SPEAKING);
        break;
    default:
        break;
    }
}

/* Execute actions strictly from low bit to high bit: stop -> send -> start. */
static void run_actions(uint32_t act)
{
    const char *mode = pb_chat_mode_name(s_fsm.mode);

    if (act & PB_CHAT_ACT_CAPTURE_STOP)
        pb_voice_capture_stop();
    if (act & PB_CHAT_ACT_DOWNLINK_ABORT)
    {
        s_request_active = false;
        s_drop_stale_tts = true;
        pb_voice_downlink_abort();
    }
    if (act & PB_CHAT_ACT_SEND_ABORT)
    {
        if (s_session[0])
            send_json(pb_protocol_build_abort(s_session, RT_NULL));
        s_drop_stale_tts = true;
    }
    if (act & PB_CHAT_ACT_LISTEN_STOP)
    {
        if (s_session[0])
            send_json(pb_protocol_build_listen(s_session, "stop", RT_NULL));
    }
    if (act & PB_CHAT_ACT_DOWNLINK_FINISH)
        pb_voice_downlink_finish();
    if (act & PB_CHAT_ACT_DOWNLINK_OPEN)
        pb_voice_downlink_open();
    if (act & PB_CHAT_ACT_LISTEN_START)
    {
        s_request_active = true;
        if (s_session[0])
            send_json(pb_protocol_build_listen(s_session, "start", mode));
    }
    if (act & PB_CHAT_ACT_CAPTURE_START)
    {
        pb_kws_stop();
        pb_voice_set_full_duplex(s_fsm.mode == PB_CHAT_MODE_REALTIME);
        pb_voice_capture_start();
    }
}

static void apply_step(pb_chat_input_t in, pb_chat_step_t step)
{
    if (!step.handled)
        return;
    PB_LOGI("%s --%s--> %s (act 0x%02x)",
            pb_chat_state_name(step.from), pb_chat_input_name(in),
            pb_chat_state_name(step.to), (unsigned)step.actions);
    if (in == PB_CHAT_IN_TIMEOUT)
        PB_LOGW("%s timeout -> %s", pb_chat_state_name(step.from), pb_chat_state_name(step.to));

    run_actions(step.actions);

    if (step.to == PB_CHAT_IDLE)
    {
        s_request_active = false;
        if (!(step.actions & (PB_CHAT_ACT_DOWNLINK_ABORT | PB_CHAT_ACT_SEND_ABORT)))
            s_drop_stale_tts = false;
    }
    if (step.to != step.from)
        on_enter(step.to, step.from);
}

static void feed(pb_chat_input_t in)
{
    pb_chat_step_t step = pb_chat_fsm_feed(&s_fsm, in, now_ms());
    apply_step(in, step);
}

void pb_chat_init(void)
{
    pb_chat_timeouts_t cfg = {
        .listen_timeout_ms = 5000U, /* 唤醒后最长等待 5 秒无指令自动退回待命 */
        .think_timeout_ms  = PAIBOT_CHAT_THINK_TIMEOUT_MS,
        .speak_timeout_ms  = PAIBOT_CHAT_SPEAK_TIMEOUT_MS,
        .drain_timeout_ms  = PAIBOT_CHAT_DRAIN_TIMEOUT_MS
    };
    pb_chat_fsm_init(&s_fsm, &cfg);
    pb_chat_fsm_set_realtime(&s_fsm, REALTIME_DEFAULT != 0);
    s_session[0] = '\0';
    s_request_active = false;
    s_drop_stale_tts = false;
    feed(PB_CHAT_IN_BOOT_DONE);
}

void pb_chat_link_up(const char *session_id)
{
    s_session[0] = '\0';
    if (session_id)
        rt_strncpy(s_session, session_id, sizeof(s_session) - 1);
    s_request_active = false;
    s_drop_stale_tts = false;
    feed(PB_CHAT_IN_LINK_UP);
}

void pb_chat_link_down(void)
{
    pb_kws_stop();
    s_request_active = false;
    s_drop_stale_tts = false;
    feed(PB_CHAT_IN_LINK_DOWN);
}

void pb_chat_on_server_msg(const pb_server_msg_t *msg)
{
    if (!msg)
        return;
    switch (msg->type)
    {
    case PB_MSG_STT:
        if (!s_request_active)
        {
            PB_LOGI("drop stt without active request");
            break;
        }
        /* KWS 本地能量检测(600ms)+ADC切换(~150ms)会吃掉句首“小音小音”前缀，
         * 因此若转写正文已命中明确音乐控制意图，直接放行给 DeepSeek 并中止小智播报。 */
        if (msg->text && msg->text[0] && pb_paitune_try_voice_text(msg->text))
        {
            s_wake_verify = false;
            pb_ui_set_chat(msg->text, true);
            PB_LOGI("music intent intercepted -> abort Xiaozhi TTS, handled by DeepSeek");
            s_drop_stale_tts = true;
            feed(PB_CHAT_IN_TOGGLE);
            break;
        }
        if (s_wake_verify)
        {
            s_wake_verify = false;
            if (!is_singer_wake_word(msg->text))
            {
                PB_LOGI("wake rejected (need singer): %s", msg->text ? msg->text : "");
                feed(PB_CHAT_IN_TOGGLE); /* 静默中止并回到 IDLE 重新监听 */
                break;
            }
            PB_LOGI("wake confirmed (singer): %s", msg->text);
            pb_power_kick(); /* 确认喊了“singer”才亮屏 */
            pb_ui_set_chat("已唤醒「singer」，进入对话...", false);
        }
        else
        {
            pb_power_kick();
        }
        s_drop_stale_tts = false;
        if (msg->text && msg->text[0])
        {
            pb_ui_set_chat(msg->text, true);
        }
        feed(PB_CHAT_IN_STT);
        break;
    case PB_MSG_LLM:
        if (msg->emotion[0])
            pb_ui_set_emotion(msg->emotion);
        break;
    case PB_MSG_TTS:
        if (s_drop_stale_tts)
        {
            PB_LOGI("drop stale tts message after abort");
            break;
        }
        if (!strcmp(msg->state, "start"))
            feed(PB_CHAT_IN_TTS_START);
        else if (!strcmp(msg->state, "sentence_start") && msg->text && msg->text[0])
            pb_ui_set_chat(msg->text, false);
        else if (!strcmp(msg->state, "stop"))
            feed(PB_CHAT_IN_TTS_STOP);
        break;
    case PB_MSG_ALERT:
        if (msg->emotion[0])
            pb_ui_set_emotion(msg->emotion);
        if (msg->text && msg->text[0])
            pb_ui_set_chat(msg->text, false);
        break;
    default:
        break;
    }
}

bool pb_chat_on_event(const pb_event_t *evt)
{
    if (!evt)
        return false;
    switch (evt->type)
    {
    case PB_EVT_KEY_LONG:
        if (evt->arg != PB_KEY2)
            return false;
        s_wake_verify = false;
        if (s_fsm.state == PB_CHAT_CONNECTING)
        {
            pb_ui_set_chat("还没连上云端，请稍候", false);
            return true;
        }
        feed(PB_CHAT_IN_PTT_DOWN);
        return true;
    case PB_EVT_KEY_LONG_UP:
        if (evt->arg != PB_KEY2)
            return false;
        feed(PB_CHAT_IN_PTT_UP);
        return true;
    case PB_EVT_KEY_CLICK:
        if (evt->arg != PB_KEY2)
            return false;
        s_wake_verify = false;
        if (s_fsm.state == PB_CHAT_CONNECTING)
        {
            pb_ui_set_chat("还没连上云端，请稍候", false);
            return true;
        }
        feed(PB_CHAT_IN_TOGGLE);
        return true;
    case PB_EVT_VAD_SPEECH_START:
        if (evt->arg == PB_VOICE_VAD_ARG_BARGE_IN)
        {
            feed(PB_CHAT_IN_VOICE);
            return true;
        }
        if (s_fsm.state == PB_CHAT_LISTENING)
        {
            pb_ui_set_status("聆听中 · 有人说话");
            pb_ui_set_emotion("happy");
            PB_LOGI("VAD: speech start");
        }
        return true;
    case PB_EVT_WAKE_WORD:
        if (s_fsm.state == PB_CHAT_IDLE)
        {
            /* 静默进入 STT 校验：只有识别到“小音小音”才亮屏并进入正式 AI 对话 */
            s_wake_verify = true;
            PB_LOGI("kws candidate -> verifying 'singer' via STT");
            feed(PB_CHAT_IN_TOGGLE);
        }
        return true;
    case PB_EVT_VAD_SPEECH_END:
        if (s_fsm.state == PB_CHAT_LISTENING)
        {
            pb_ui_set_status("聆听中 · 安静");
            pb_ui_set_emotion("neutral");
            PB_LOGI("VAD: speech end");
        }
        return true;
    case PB_EVT_PLAY_DONE:
        if (evt->arg != pb_voice_stream_id())
        {
            PB_LOGI("stale PLAY_DONE #%u (current #%u)",
                    (unsigned)evt->arg, (unsigned)pb_voice_stream_id());
            return true;
        }
        feed(PB_CHAT_IN_PLAY_DONE);
        return true;
    case PB_EVT_TICK:
    {
        pb_chat_step_t step = pb_chat_fsm_tick(&s_fsm, now_ms());
        apply_step(PB_CHAT_IN_TIMEOUT, step);
        return false; /* Let pb_app also process hello timeout. */
    }
    default:
        return false;
    }
}

pb_chat_state_t pb_chat_state(void) { return s_fsm.state; }

static int cmd_pb_chat(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "ptt"))
    {
        pb_event_post(PB_EVT_KEY_LONG, PB_KEY2, RT_NULL);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "release"))
    {
        pb_event_post(PB_EVT_KEY_LONG_UP, PB_KEY2, RT_NULL);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "toggle"))
    {
        pb_event_post(PB_EVT_KEY_CLICK, PB_KEY2, RT_NULL);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "rt"))
    {
        bool en = !strcmp(argv[2], "on");
        pb_chat_fsm_set_realtime(&s_fsm, en);
        rt_kprintf("realtime AEC: %s\n", en ? "on" : "off");
        return 0;
    }
    if (argc != 1)
    {
        rt_kprintf("usage: pb_chat [ptt|release|toggle|rt on|rt off]\n");
        return -RT_EINVAL;
    }
    int32_t rem = s_fsm.has_deadline ? (int32_t)(s_fsm.deadline_ms - now_ms()) : -1;
    rt_kprintf("chat state  : %s (%s)\n",
               pb_chat_state_name(s_fsm.state), pb_chat_mode_name(s_fsm.mode));
    rt_kprintf("session     : %s\n", s_session[0] ? s_session : "none");
    rt_kprintf("stream id   : #%u, req_active=%u, drop_tts=%u\n",
               (unsigned)pb_voice_stream_id(), (unsigned)s_request_active, (unsigned)s_drop_stale_tts);
    if (rem >= 0)
        rt_kprintf("timeout in  : %d ms\n", (int)rem);
    else
        rt_kprintf("timeout in  : none\n");
    return 0;
}
MSH_CMD_EXPORT_ALIAS(cmd_pb_chat, pb_chat, inspect chat FSM or inject ptt/release/toggle);
