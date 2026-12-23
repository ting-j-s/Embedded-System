#define LOG_TAG "mcp"
#include <string.h>
#include "pb_mcp.h"
#include "pb_audio.h"
#include "pb_ui.h"
#include "pb_board.h"
#ifndef HOST_TEST
#include "pb_power.h"
#include "pb_paitune.h"
#endif
#include "pb_log.h"

#define SCHEMA_EMPTY "{\"type\":\"object\",\"properties\":{}}"
#define SCHEMA_INT(key, mn, mx) \
    "{\"type\":\"object\",\"properties\":{\"" key "\":{\"type\":\"integer\",\"minimum\":" #mn ",\"maximum\":" #mx "}},\"required\":[\"" key "\"]}"
#define SCHEMA_RGB \
    "{\"type\":\"object\",\"properties\":{" \
    "\"r\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":255}," \
    "\"g\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":255}," \
    "\"b\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":255}}," \
    "\"required\":[\"r\",\"g\",\"b\"]}"
#define SCHEMA_EMOTION \
    "{\"type\":\"object\",\"properties\":{\"emotion\":{\"type\":\"string\"," \
    "\"enum\":[\"neutral\",\"happy\",\"laughing\",\"sad\",\"angry\",\"thinking\",\"surprised\",\"sleepy\",\"confused\"]}}," \
    "\"required\":[\"emotion\"]}"

static int arg_int(const cJSON *args, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(args, key);
    return cJSON_IsNumber(v) ? v->valueint : 0;
}

static const char *arg_str(const cJSON *args, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(args, key);
    return (cJSON_IsString(v) && v->valuestring) ? v->valuestring : "";
}

static char *tool_get_device_status(const cJSON *args)
{
    (void)args;
    unsigned int vol = pb_audio_get_volume();
    unsigned int bright = pb_ui_get_brightness();
    uint8_t r = 0, g = 0, b = 0;
    bool has_led = pb_led_get_user_color(&r, &g, &b);
    int bat_pct = -1;
    bool bat_chg = false;
#ifndef HOST_TEST
    pb_power_battery(&bat_pct, &bat_chg, RT_NULL);
#endif
    if (has_led)
        return pb_mcp_text("{\"audio_speaker\":{\"volume\":%u},\"screen\":{\"brightness\":%u},"
                           "\"battery\":{\"level\":%d,\"charging\":%s},"
                           "\"led\":{\"user_color\":{\"r\":%u,\"g\":%u,\"b\":%u}}}",
                           vol, bright, bat_pct, bat_chg ? "true" : "false",
                           (unsigned)r, (unsigned)g, (unsigned)b);
    return pb_mcp_text("{\"audio_speaker\":{\"volume\":%u},\"screen\":{\"brightness\":%u},"
                       "\"battery\":{\"level\":%d,\"charging\":%s},"
                       "\"led\":{\"user_color\":null}}",
                       vol, bright, bat_pct, bat_chg ? "true" : "false");
}

static char *tool_set_volume(const cJSON *args)
{
    unsigned int vol = (unsigned int)arg_int(args, "volume");
    pb_audio_set_volume(vol);
    return pb_mcp_text("{\"success\":true,\"volume\":%u}", vol);
}

static char *tool_set_brightness(const cJSON *args)
{
    unsigned int b = (unsigned int)arg_int(args, "brightness");
    pb_ui_set_brightness(b);
    return pb_mcp_text("{\"success\":true,\"brightness\":%u}", b);
}

static char *tool_set_emotion(const cJSON *args)
{
    const char *e = arg_str(args, "emotion");
    pb_ui_set_emotion(e);
    return pb_mcp_text("{\"success\":true,\"emotion\":\"%s\"}", e);
}

static char *tool_led_set_color(const cJSON *args)
{
    uint8_t r = (uint8_t)arg_int(args, "r");
    uint8_t g = (uint8_t)arg_int(args, "g");
    uint8_t b = (uint8_t)arg_int(args, "b");
    pb_led_set_user_color(r, g, b);
    return pb_mcp_text("{\"success\":true,\"r\":%u,\"g\":%u,\"b\":%u}",
                       (unsigned)r, (unsigned)g, (unsigned)b);
}

static char *tool_led_reset(const cJSON *args)
{
    (void)args;
    pb_led_reset_user_color();
    return pb_mcp_text("{\"success\":true}");
}

#ifndef HOST_TEST
#define SCHEMA_MUSIC_CTRL \
    "{\"type\":\"object\",\"properties\":{" \
    "\"app\":{\"type\":\"string\",\"description\":\"Target music app name or package, optional\"}," \
    "\"action\":{\"type\":\"string\",\"enum\":[\"select_app\",\"play\",\"pause\",\"play_pause\",\"next\",\"prev\",\"vol_up\",\"vol_down\",\"vol_set\"]}," \
    "\"value\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100}}," \
    "\"required\":[\"action\"]}"

static char *tool_music_control(const cJSON *args)
{
    const char *app = arg_str(args, "app");
    const char *act = arg_str(args, "action");
    int val = arg_int(args, "value");
    pb_paitune_control(act, app, val);
    return pb_mcp_text("{\"success\":true,\"action\":\"%s\",\"app\":\"%s\"}", act, app);
}

static char *tool_music_status(const cJSON *args)
{
    (void)args;
    music_fsm_t snap;
    pb_paitune_get_snapshot(&snap);
    return pb_mcp_text("{\"state\":\"%s\",\"app\":\"%s\",\"title\":\"%s\",\"playing\":%s,\"volume\":%u}",
                       music_state_str(snap.state), snap.status.selected_name,
                       snap.status.title, snap.status.playing ? "true" : "false",
                       (unsigned)snap.status.volume);
}
#endif

rt_err_t pb_mcp_tools_register_builtin(void)
{
    rt_err_t err = RT_EOK;
    err |= pb_mcp_register_tool(
        "self.get_device_status",
        "Read current speaker volume (0-100), screen brightness (10-100), and user LED color. "
        "Call this before making relative adjustments like 'louder' or 'dimmer'.",
        SCHEMA_EMPTY, tool_get_device_status);
    err |= pb_mcp_register_tool(
        "self.audio_speaker.set_volume",
        "Set the speaker volume, 0-100. Takes effect from the next sentence the device speaks. "
        "If the user asks for a relative change, call self.get_device_status first.",
        SCHEMA_INT("volume", 0, 100), tool_set_volume);
    err |= pb_mcp_register_tool(
        "self.screen.set_brightness",
        "Set the screen brightness, 10-100 (percent). Use 10-30 for dark rooms.",
        SCHEMA_INT("brightness", 10, 100), tool_set_brightness);
    err |= pb_mcp_register_tool(
        "self.screen.set_emotion",
        "Change the facial expression shown on the device screen. Use it when the user asks "
        "the device to make a face or show a feeling, e.g. 'look happy' -> happy, 'pretend to sleep' -> sleepy.",
        SCHEMA_EMOTION, tool_set_emotion);
    err |= pb_mcp_register_tool(
        "self.led.set_color",
        "Set the status RGB LED color (r, g, b each 0-255). Displayed while idle after speaking.",
        SCHEMA_RGB, tool_led_set_color);
    err |= pb_mcp_register_tool(
        "self.led.reset",
        "Clear the user RGB LED color and return to default idle LED behavior (off).",
        SCHEMA_EMPTY, tool_led_reset);
#ifndef HOST_TEST
    err |= pb_mcp_register_tool(
        "self.music.control",
        "Control phone music player apps (NetEase Cloud Music, KuGou, QQ Music): select app, play, pause, next, prev, or adjust volume.",
        SCHEMA_MUSIC_CTRL, tool_music_control);
    err |= pb_mcp_register_tool(
        "self.music.get_status",
        "Get currently selected phone music app, song title, playing state, and volume.",
        SCHEMA_EMPTY, tool_music_status);
#endif
    if (err == RT_EOK)
        PB_LOGI("mcp server ready, %u tools", (unsigned)pb_mcp_tool_count());
    return err;
}
