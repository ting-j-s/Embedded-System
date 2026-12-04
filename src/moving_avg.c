/**
 * @file moving_avg.c
 * @brief 滑动平均滤波器实现（训练任务 T2）
 */
#include "moving_avg.h"
#include <stddef.h>
#include <string.h>

int mavg_init(mavg_t *f, uint8_t window)
{
    if (f == NULL || window == 0 || window > MAVG_MAX_WINDOW) {
        return -1;
    }
    memset(f->buf, 0, sizeof(f->buf));
    f->window = window;
    f->count = 0;
    f->idx = 0;
    f->sum = 0;
    return 0;
}

int32_t mavg_update(mavg_t *f, int32_t sample)
{
    if (f == NULL || f->window == 0) {
        return 0;
    }
    if (f->count < f->window) {
        f->buf[f->idx] = sample;
        f->sum += (int64_t)sample;
        f->count++;
    } else {
        f->sum -= (int64_t)f->buf[f->idx];
        f->buf[f->idx] = sample;
        f->sum += (int64_t)sample;
    }
    f->idx = (uint8_t)((f->idx + 1U) % f->window);
    return (int32_t)(f->sum / (int64_t)f->count);
}

void mavg_reset(mavg_t *f)
{
    if (f == NULL) {
        return;
    }
    memset(f->buf, 0, sizeof(f->buf));
    f->count = 0;
    f->idx = 0;
    f->sum = 0;
}
