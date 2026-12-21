#define LOG_TAG "power"
#include <string.h>
#include <finsh.h>
#include <rtdevice.h>
#include "bf0_hal.h"
#ifdef RT_USING_PM
#include <drivers/pm.h>
#endif
#if defined(CHARGE_USING_AW32001) && defined(USING_BATTERY_CALCULATOR)
#include <battery_calculator.h>
#include <charge.h>
extern const battery_lookup_point_t discharge_curve_table[];
extern const uint32_t discharge_curve_table_size;
extern const battery_lookup_point_t charging_curve_table[];
extern const uint32_t charging_curve_table_size;
extern uint32_t aw32001_get_battery_voltage(void);
#endif
#include "pb_power.h"
#include "pb_event.h"
#include "pb_ui.h"
#include "pb_log.h"

#ifdef PAIBOT_POWER_HIBERNATE
#define HIBERNATE_ENABLED 1
#else
#define HIBERNATE_ENABLED 0
#endif

static rt_mutex_t s_lock;
static rt_timer_t s_idle_timer;
static uint32_t s_pending_stage;
static volatile bool s_screen_on = true;
static volatile bool s_pm_held = false;
static volatile bool s_mic_on = false;
static volatile uint32_t s_screen_offs;
static volatile uint32_t s_wakeups;

static volatile int s_percent = -1;
static volatile bool s_charging = false;
static volatile uint32_t s_mv = 0;
static volatile uint32_t s_charger_reads;
static volatile uint32_t s_charger_skips;

#if defined(CHARGE_USING_AW32001) && defined(USING_BATTERY_CALCULATOR)
static battery_calculator_t s_calc;
static battery_calculator_config_t s_calc_cfg;
#endif

static void hold_awake(bool hold)
{
    if (hold == s_pm_held)
        return;
    s_pm_held = hold;
#ifdef RT_USING_PM
    if (hold)
        rt_pm_request(PM_SLEEP_MODE_IDLE);
    else
        rt_pm_release(PM_SLEEP_MODE_IDLE);
#endif
}

static void on_idle_timer(void *param)
{
    (void)param;
    pb_event_post(PB_EVT_IDLE_TIMEOUT, s_pending_stage, RT_NULL);
}

static void arm_timer(uint32_t stage, uint32_t seconds)
{
    if (!s_idle_timer)
        return;
    rt_timer_stop(s_idle_timer);
    if (seconds == 0)
        return;
    s_pending_stage = stage;
    rt_tick_t ticks = rt_tick_from_millisecond(seconds * 1000U);
    rt_timer_control(s_idle_timer, RT_TIMER_CTRL_SET_TIME, &ticks);
    rt_timer_start(s_idle_timer);
}

static void read_battery(void)
{
#if defined(CHARGE_USING_AW32001) && defined(USING_BATTERY_CALCULATOR)
    if (rt_device_find(BSP_BATTERY_DETECT_ADC) == RT_NULL)
    {
        static bool warned = false;
        if (!warned)
        {
            PB_LOGW("battery adc '%s' not found, battery unknown", BSP_BATTERY_DETECT_ADC);
            warned = true;
        }
        s_percent = -1;
        return;
    }
    uint32_t mv = aw32001_get_battery_voltage();
    s_mv = mv;
    /* Skip I2C2 AW32001 query while screen is off (PA10/PA11 muxed to GPIO on LCD powerdown). */
    if (!s_screen_on)
    {
        s_charger_skips++;
        return;
    }
    s_charger_reads++;
    uint8_t st = 0;
    rt_charge_get_status(&st);
    bool chg = (st != 0);
    int pct = mv ? (int)battery_calculator_get_percent(&s_calc, mv * PAIBOT_BATTERY_VOLT_SCALE) : -1;
    if (pct != s_percent || chg != s_charging)
    {
        s_percent = pct;
        s_charging = chg;
        if (pct >= 0)
        {
            uint32_t arg = ((uint32_t)pct & 0xFFU) | (chg ? 0x100U : 0U);
            pb_event_post(PB_EVT_BATTERY, arg, RT_NULL);
        }
    }
#else
    s_percent = -1;
#endif
}

static void battery_thread_entry(void *param)
{
    (void)param;
    rt_thread_mdelay(2000);
    while (1)
    {
        read_battery();
        rt_thread_mdelay(30000);
    }
}

rt_err_t pb_power_init(void)
{
    s_lock = rt_mutex_create("pb_pwr", RT_IPC_FLAG_PRIO);
    if (!s_lock)
        return -RT_ENOMEM;

    s_idle_timer = rt_timer_create("pb_idle", on_idle_timer, RT_NULL,
                                   rt_tick_from_millisecond(60000),
                                   RT_TIMER_FLAG_ONE_SHOT | RT_TIMER_FLAG_SOFT_TIMER);
    if (!s_idle_timer)
        return -RT_ENOMEM;

    hold_awake(true);
    s_screen_on = true;

#if defined(CHARGE_USING_AW32001) && defined(USING_BATTERY_CALCULATOR)
    memset(&s_calc_cfg, 0, sizeof(s_calc_cfg));
    s_calc_cfg.charging_table = charging_curve_table;
    s_calc_cfg.charging_table_size = charging_curve_table_size;
    s_calc_cfg.discharging_table = discharge_curve_table;
    s_calc_cfg.discharging_table_size = discharge_curve_table_size;
    s_calc_cfg.charge_filter_threshold = 50;
    s_calc_cfg.discharge_filter_threshold = 30;
    s_calc_cfg.filter_count = 3;
    s_calc_cfg.secondary_filter_enabled = true;
    s_calc_cfg.secondary_filter_weight_pre = 80;
    s_calc_cfg.secondary_filter_weight_cur = 20;
    battery_calculator_init(&s_calc, &s_calc_cfg);
#endif

    rt_thread_t t = rt_thread_create("pb_power", battery_thread_entry, RT_NULL, 2048, 27, 10);
    if (t)
        rt_thread_startup(t);

    if (PAIBOT_POWER_SCREEN_OFF_S > 0)
        arm_timer(PB_POWER_STAGE_SCREEN_OFF, PAIBOT_POWER_SCREEN_OFF_S);

    PB_LOGI("power on: cold boot, wakeup src 0x%x", (unsigned)hwp_pmuc->WSR);
    PB_LOGI("power ready: screen off after %u s idle, hibernate %s",
            (unsigned)PAIBOT_POWER_SCREEN_OFF_S, HIBERNATE_ENABLED ? "on" : "off");
    return RT_EOK;
}

bool pb_power_kick(void)
{
    bool woke = false;
    rt_mutex_take(s_lock, RT_WAITING_FOREVER);
    if (!s_screen_on)
    {
        hold_awake(true);
        pb_ui_screen_on();
        s_screen_on = true;
        s_wakeups++;
        woke = true;
        PB_LOGI("wake up: screen on");
    }
    if (PAIBOT_POWER_SCREEN_OFF_S > 0)
        arm_timer(PB_POWER_STAGE_SCREEN_OFF, PAIBOT_POWER_SCREEN_OFF_S);
    rt_mutex_release(s_lock);
    return woke;
}

void pb_power_sleep_now(void)
{
    rt_mutex_take(s_lock, RT_WAITING_FOREVER);
    if (s_screen_on)
    {
        if (s_idle_timer)
            rt_timer_stop(s_idle_timer);
        pb_ui_screen_off();
        s_screen_on = false;
        s_screen_offs++;
        PB_LOGI("manual swipe down: screen off");
    }
    rt_mutex_release(s_lock);
}

void pb_power_on_idle_timeout(uint32_t stage, bool can_sleep, bool mic_on)
{
    rt_mutex_take(s_lock, RT_WAITING_FOREVER);
    s_mic_on = mic_on;
    if (!can_sleep)
    {
        if (PAIBOT_POWER_SCREEN_OFF_S > 0)
            arm_timer(PB_POWER_STAGE_SCREEN_OFF, PAIBOT_POWER_SCREEN_OFF_S);
    }
    else if (stage == PB_POWER_STAGE_SCREEN_OFF && s_screen_on)
    {
        PB_LOGI("idle %u s: screen off%s", (unsigned)PAIBOT_POWER_SCREEN_OFF_S,
                mic_on ? " (mic on for wake word: stay awake)" : ", allow deep sleep");
        pb_ui_screen_off();
        s_screen_on = false;
        s_screen_offs++;
        if (!mic_on)
        {
            hold_awake(false);
            if (HIBERNATE_ENABLED && PAIBOT_POWER_HIBERNATE_S > 0)
                arm_timer(PB_POWER_STAGE_HIBERNATE, PAIBOT_POWER_HIBERNATE_S);
        }
    }
    else if (stage == PB_POWER_STAGE_HIBERNATE && !s_screen_on && !mic_on)
    {
        if (HIBERNATE_ENABLED)
        {
            PB_LOGW("idle hibernate requested");
#ifdef RT_USING_PM
            rt_pm_request(PM_SLEEP_MODE_SHUTDOWN);
#endif
        }
    }
    rt_mutex_release(s_lock);
}

void pb_power_set_mic(bool on)
{
    rt_mutex_take(s_lock, RT_WAITING_FOREVER);
    s_mic_on = on;
    if (!s_screen_on)
        hold_awake(on);
    rt_mutex_release(s_lock);
}

bool pb_power_screen_on(void) { return s_screen_on; }

void pb_power_battery(int *percent, bool *charging, uint32_t *mv)
{
    if (percent) *percent = s_percent;
    if (charging) *charging = s_charging;
    if (mv) *mv = s_mv;
}

static int cmd_pb_power(int argc, char **argv)
{
    (void)argc; (void)argv;
    rt_kprintf("screen      : %s (offs=%u, wakes=%u)\n",
               s_screen_on ? "on" : "off", (unsigned)s_screen_offs, (unsigned)s_wakeups);
    rt_kprintf("pm idle req : %s (mic=%u, hibernate=%s)\n",
               s_pm_held ? "held" : "released", (unsigned)s_mic_on,
               HIBERNATE_ENABLED ? "on" : "off");
    rt_kprintf("battery     : %d%% (%u mV, %s)\n",
               s_percent, (unsigned)s_mv, s_charging ? "charging" : "discharging");
    rt_kprintf("charger     : reads=%u, screen_off_skips=%u\n",
               (unsigned)s_charger_reads, (unsigned)s_charger_skips);
    return 0;
}
MSH_CMD_EXPORT_ALIAS(cmd_pb_power, pb_power, show power PM request and battery status);
