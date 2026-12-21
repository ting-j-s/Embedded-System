#ifndef PB_POWER_H
#define PB_POWER_H

#include <rtthread.h>
#include <stdbool.h>
#include <stdint.h>

#define PB_POWER_STAGE_SCREEN_OFF   1U
#define PB_POWER_STAGE_HIBERNATE    2U

rt_err_t pb_power_init(void);
/* Returns true if the screen was off and has just been woken up. */
bool pb_power_kick(void);
void pb_power_sleep_now(void);
void pb_power_on_idle_timeout(uint32_t stage, bool can_sleep, bool mic_on);
void pb_power_set_mic(bool on);
bool pb_power_screen_on(void);
void pb_power_battery(int *percent, bool *charging, uint32_t *mv);

#endif
