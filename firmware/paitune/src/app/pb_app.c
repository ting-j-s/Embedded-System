#define LOG_TAG "app"
#include <stdlib.h>
#include <string.h>
#include <finsh.h>
#include "pb_app.h"
#include "pb_event.h"
#include "pb_log.h"
#include "pb_board.h"
#include "pb_ui.h"
#include "pb_recorder.h"
#include "pb_voice.h"
#include "pb_chat.h"
#include "pb_mcp_bridge.h"
#include "pb_power.h"
#include "pb_kws.h"
#include "pb_net.h"
#include "pb_protocol.h"
#include "pb_ws.h"
#include "pb_ws_bridge.h"
#include "pb_cloud.h"
#include "pb_paitune.h"
#define APP_STACK_SIZE 4096
#define APP_TICK_MS 1000
#define HELLO_TIMEOUT_MS 10000
static rt_thread_t s_app_thread;
static rt_timer_t s_tick_timer;
static volatile uint32_t s_event_count;
static bool s_wait_hello;
static rt_tick_t s_hello_tick;
static char s_session_id[64];
static unsigned int s_ws_retry;
uint32_t pb_app_event_count(void) { return s_event_count; }
const char *pb_app_session_id(void) { return s_session_id; }
static void on_tick_timer(void *param)
{
    (void)param;pb_event_post(PB_EVT_TICK,rt_tick_get(),RT_NULL);
}
static void handle_ws_connected(void)
{
    char *hello=pb_protocol_build_hello();
    if (!hello) { PB_LOGE("build hello failed");pb_ws_close();return; }
    PB_LOGI(">> %s",hello);
    if (pb_ws_send_text(hello)==RT_EOK)
    {
        s_wait_hello=true;s_hello_tick=rt_tick_get();pb_ui_set_status("握手中");
    }
    else pb_ws_close();
    pb_protocol_free(hello);
}
static void handle_ws_text(const char *text,uint32_t length)
{
    if (!text || strlen(text)!=length) { PB_LOGW("invalid text event");return; }
    rt_kprintf("WS << %.*s\n",(int)(length>512?512:length),text);
    pb_server_msg_t msg;
    if (pb_protocol_parse(text,&msg)!=RT_EOK) { PB_LOGW("invalid server message");return; }
    switch (msg.type)
    {
    case PB_MSG_HELLO:
        if (strcmp(msg.transport,"websocket")!=0)
        {
            PB_LOGW("unexpected transport '%s'",msg.transport);break;
        }
        rt_strncpy(s_session_id,msg.session_id,sizeof(s_session_id)-1);
        s_wait_hello=false;s_ws_retry=0;
        PB_LOGI("server hello: session=%s sample_rate=%u frame=%ums",
            s_session_id,(unsigned)msg.sample_rate,(unsigned)msg.frame_duration);
        if (msg.sample_rate) pb_voice_set_server_rate(msg.sample_rate);
        pb_chat_link_up(s_session_id);
        break;
    case PB_MSG_STT:
        pb_chat_on_server_msg(&msg);
        break;
    case PB_MSG_TTS:
    case PB_MSG_LLM:
    case PB_MSG_ALERT:
        if (!pb_chat_is_wake_verifying())
            pb_power_kick();
        pb_chat_on_server_msg(&msg);
        break;
    case PB_MSG_MCP:
        if (!msg.mcp_payload)
            PB_LOGW("mcp message without payload");
        else if (pb_mcp_bridge_submit(s_session_id, msg.mcp_payload) != RT_EOK)
            PB_LOGW("mcp request dropped");
        break;
    default:
        PB_LOGD("ignored server message");break;
    }
    pb_protocol_msg_free(&msg);
}
static void handle_event(const pb_event_t *evt)
{
    s_event_count++;
    switch (evt->type)
    {
    case PB_EVT_NET_UP:
    {
        char text[48];uint32_t address=evt->arg;
        rt_snprintf(text,sizeof(text),"已联网 %u.%u.%u.%u",(unsigned)(address&255),
            (unsigned)((address>>8)&255),(unsigned)((address>>16)&255),(unsigned)((address>>24)&255));
        pb_ui_set_status(text);pb_ui_set_emotion("happy");pb_led_set_mode(PB_LED_CONNECTING);
        s_ws_retry=0;s_wait_hello=false;
        PB_LOGI("NET_UP -> %s",text);
        pb_paitune_on_net(true, address);
        pb_cloud_start(0);break;
    }
    case PB_EVT_NET_DOWN:
        s_wait_hello=false;pb_chat_link_down();pb_ui_set_status("网络已断开");
        pb_paitune_on_net(false, 0);
        pb_ui_set_emotion("sad");pb_led_set_mode(PB_LED_CONNECTING);PB_LOGW("NET_DOWN");break;
    case PB_EVT_WS_CONNECTED:
        handle_ws_connected();break;
    case PB_EVT_WS_CLOSED:
        s_wait_hello=false;pb_chat_link_down();
        PB_LOGW("WebSocket closed; network=%s",pb_net_is_up() ? "UP":"DOWN");
        if (!pb_net_is_up() || pb_ws_is_shutdown()) break;
        if (s_ws_retry<PAIBOT_WS_RETRY_MAX)
        {
            s_ws_retry++;pb_ui_set_status("云端重连");pb_led_set_mode(PB_LED_CONNECTING);
            pb_cloud_start(s_ws_retry*5000U);
        }
        else { pb_ui_set_status("云端连接失败");pb_led_set_mode(PB_LED_ERROR); }
        break;
    case PB_EVT_WS_TEXT:
        handle_ws_text((const char *)evt->data,evt->arg);break;
    case PB_EVT_TICK:
    {
        static uint32_t s_pt_sync_div = 0;
        pb_chat_on_event(evt);
        s_pt_sync_div++;
        if (pb_chat_state() <= PB_CHAT_IDLE) {
            if (!pb_net_is_up()) {
                /* 断网/冷启动未连上 BT PAN 时，每 5 秒自动尝试重拉 PAN */
                if ((s_pt_sync_div % 5U) == 0U) {
                    pb_net_request_pan();
                }
            } else if (!pb_paitune_is_ready()) {
                /* 已联网但伴侣 App 未就绪(OFFLINE/ERROR)时，每 5 秒快速重试同步 */
                if ((s_pt_sync_div % 5U) == 0U) {
                    pb_paitune_sync();
                }
            } else if ((s_pt_sync_div % 30U) == 0U) {
                pb_paitune_sync();
            }
        }
        if (s_wait_hello && (rt_tick_get()-s_hello_tick)>rt_tick_from_millisecond(HELLO_TIMEOUT_MS))
        {
            PB_LOGW("server hello timeout");s_wait_hello=false;pb_ws_close();
        }
        break;
    }
    case PB_EVT_IDLE_TIMEOUT:
        pb_power_on_idle_timeout(evt->arg,
                                 pb_chat_state() <= PB_CHAT_IDLE && !pb_voice_is_capturing(),
                                 pb_kws_running());
        break;
    case PB_EVT_BATTERY:
        pb_ui_set_battery(evt->arg & 0xFFU, (evt->arg & 0x100U) != 0);
        break;
    case PB_EVT_KEY_CLICK:
        if (evt->arg == PB_KEY1)
        {
            if (pb_power_screen_on())
                pb_power_sleep_now();
            else
                pb_power_kick();
            break;
        }
        if (pb_power_kick())
            break; /* First key press while screen off only wakes screen. */
        pb_chat_on_event(evt);
        break;
    case PB_EVT_KEY_LONG:
    case PB_EVT_KEY_LONG_UP:
        if (pb_power_kick())
            break; /* First key press while screen off only wakes screen. */
        pb_chat_on_event(evt);
        break;
    case PB_EVT_WAKE_WORD:
        /* 不在此处提前亮屏，等 pb_chat 校验 STT 包含“小音小音”后再亮屏 */
        pb_chat_on_event(evt);
        break;
    default:
        if (!pb_chat_on_event(evt))
            PB_LOGD("ignored event %d",(int)evt->type);
        break;
    }
    if (evt->data) rt_free(evt->data);
}
static void app_thread_entry(void *param)
{
    (void)param;pb_event_t evt;
    PB_LOGI("pb_app thread running");
    pb_chat_init();
    while (1) if (pb_event_wait(&evt,RT_WAITING_FOREVER)==RT_EOK) handle_event(&evt);
}
rt_err_t pb_app_start(void)
{
    (void)pb_paitune_init();
    s_app_thread=rt_thread_create("pb_app",app_thread_entry,RT_NULL,APP_STACK_SIZE,
        PAIBOT_APP_THREAD_PRIORITY,10);
    if (!s_app_thread) return -RT_ENOMEM;
    rt_thread_startup(s_app_thread);
    s_tick_timer=rt_timer_create("pb_tick",on_tick_timer,RT_NULL,
        rt_tick_from_millisecond(APP_TICK_MS),RT_TIMER_FLAG_PERIODIC|RT_TIMER_FLAG_SOFT_TIMER);
    if (!s_tick_timer) { PB_LOGE("create pb_tick timer failed");return -RT_ENOMEM; }
    rt_timer_start(s_tick_timer);return RT_EOK;
}
static int pb_info(int argc,char **argv)
{
    (void)argc;(void)argv;
    rt_kprintf("stage       : %s\n",PAIBOT_STAGE);
    rt_kprintf("uptime      : %u ms\n",(unsigned)rt_tick_get_millisecond());
    rt_kprintf("events done : %u\n",(unsigned)pb_app_event_count());
    rt_kprintf("events drop : %u\n",(unsigned)pb_event_dropped());
    pb_ws_info();
    rt_kprintf("session     : %s\n",s_session_id[0] ? s_session_id:"none");
    rt_kprintf("voice       : play %u Hz, loopback %s\n",
        (unsigned)pb_voice_play_rate(),pb_voice_is_loopback() ? "on":"off");
    rt_kprintf("chat        : %s\n",pb_chat_state_name(pb_chat_state()));
    {
        uint32_t h=0,s=0,d=0;
        pb_mcp_bridge_stats(&h,&s,&d);
        rt_kprintf("mcp         : requests=%u responses=%u drop=%u\n",(unsigned)h,(unsigned)s,(unsigned)d);
    }
    return 0;
}
MSH_CMD_EXPORT(pb_info,show PaiBot runtime info);
static int command_pb_ws_test(int argc,char **argv)
{
    if (argc==2 && !strcmp(argv[1],"close"))
    {
        pb_ws_stop_reconnect();pb_ui_set_status("云端已断开");return 0;
    }
    if (argc!=1 || !pb_net_is_up())
    {
        rt_kprintf("usage: pb_ws_test [close] (network must be UP)\n");return -RT_EINVAL;
    }
    s_wait_hello=false;s_ws_retry=0;pb_ws_restart();
    if (pb_ws_is_connected()) pb_ws_close();
    return pb_cloud_start(100);
}
MSH_CMD_EXPORT_ALIAS(command_pb_ws_test,pb_ws_test,reconnect WebSocket and send tutorial hello);
