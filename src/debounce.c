/**
 * @file debounce.c
 * @brief 按键消抖状态机实现（训练任务 T3）
 */
#include "debounce.h"
#include <stddef.h>

void debounce_init(debounce_t *d, uint16_t threshold_ticks, uint8_t initial_level)
{
    if (d == NULL) {
        return;
    }
    d->stable = initial_level ? 1U : 0U;
    d->cnt = 0U;
    d->threshold = (threshold_ticks == 0U) ? 1U : threshold_ticks;
}

debounce_event_t debounce_update(debounce_t *d, uint8_t raw)
{
    if (d == NULL) {
        return DEBOUNCE_NONE;
    }
    uint8_t cur = raw ? 1U : 0U;
    if (cur == d->stable) {
        d->cnt = 0U;
        return DEBOUNCE_NONE;
    }

    d->cnt++;
    if (d->cnt >= d->threshold) {
        d->stable = cur;
        d->cnt = 0U;
        return cur ? DEBOUNCE_PRESSED : DEBOUNCE_RELEASED;
    }
    return DEBOUNCE_NONE;
}

uint8_t debounce_level(const debounce_t *d)
{
    if (d == NULL) {
        return 0U;
    }
    return d->stable;
}
