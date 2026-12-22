#define LOG_TAG "kws"
#include <string.h>
#include <finsh.h>
#include "pb_kws.h"
#include "pb_kws_detector.h"
#include "pb_voice.h"
#include "pb_power.h"
#include "pb_event.h"
#include "pb_log.h"

/* 默认开机开启语音唤醒监听（喊“singer”触发；-35 dBFS 过滤手机音乐外放误触发） */
#define KWS_DEFAULT_ENABLED 1
#define KWS_ENERGY_DBFS     (-35)
#define KWS_MIN_SPEECH_MS   350U

static pb_kws_detector_t s_det;
static volatile bool s_enabled = (KWS_DEFAULT_ENABLED != 0);
static volatile bool s_running = false;

rt_err_t pb_kws_init(void)
{
    pb_kws_detector_init(&s_det, 16000U,
                         KWS_ENERGY_DBFS,
                         KWS_MIN_SPEECH_MS,
                         PAIBOT_KWS_MAX_GAP_MS,
                         PAIBOT_KWS_COOLDOWN_MS);
    PB_LOGI("kws ready: %s (thr=%d dBFS, min=%u ms, gap=%u ms)",
            s_enabled ? "enabled" : "disabled",
            (int)KWS_ENERGY_DBFS,
            (unsigned)KWS_MIN_SPEECH_MS,
            (unsigned)PAIBOT_KWS_MAX_GAP_MS);
    return RT_EOK;
}

void pb_kws_set_enabled(bool enable)
{
    s_enabled = enable;
    if (!enable)
        pb_kws_stop();
}

bool pb_kws_enabled(void) { return s_enabled; }
bool pb_kws_running(void) { return s_running; }

void pb_kws_start(void)
{
    if (!s_enabled || s_running)
        return;
    pb_kws_detector_reset(&s_det);
    if (pb_voice_monitor_start() == RT_EOK)
    {
        s_running = true;
        pb_power_set_mic(true);
        PB_LOGI("wake monitor on");
    }
}

void pb_kws_stop(void)
{
    if (!s_running)
        return;
    s_running = false;
    pb_voice_monitor_stop();
    pb_power_set_mic(false);
    PB_LOGI("wake monitor off");
}

void pb_kws_feed(const int16_t *pcm, uint32_t samples, bool vad_speech)
{
    if (!s_running)
        return;
    if (pb_kws_detector_feed(&s_det, pcm, samples, vad_speech))
    {
        PB_LOGI("wake! (dBFS=%d, triggers=%u)", (int)s_det.last_dbfs, (unsigned)s_det.triggers);
        pb_event_post(PB_EVT_WAKE_WORD, 1, RT_NULL);
    }
}

static int cmd_pb_kws(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "on"))
    {
        pb_kws_set_enabled(true);
        pb_kws_start();
    }
    else if (argc == 2 && !strcmp(argv[1], "off"))
    {
        pb_kws_set_enabled(false);
    }
    else if (argc != 1)
    {
        rt_kprintf("usage: pb_kws [on|off]\n");
        return -RT_EINVAL;
    }
    rt_kprintf("kws         : %s (running=%u, last=%d dBFS, triggers=%u)\n",
               s_enabled ? "on" : "off", (unsigned)s_running,
               (int)s_det.last_dbfs, (unsigned)s_det.triggers);
    return 0;
}
MSH_CMD_EXPORT_ALIAS(cmd_pb_kws, pb_kws, toggle demo wake-word monitor);
