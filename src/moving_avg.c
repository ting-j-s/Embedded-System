/**
 * @file moving_avg.c
 * @brief 滑动平均滤波器 —— 【桩代码】等待实现（训练任务 T2）
 *
 * 当前所有函数都是占位实现，`python scripts/run_tests.py moving_avg` 会失败。
 * 请带着 agent 按 moving_avg.h 的行为约定与 tests/test_moving_avg.c 完成实现，
 * 并在开发日志中记录你与 agent 的协作过程。
 */
#include "moving_avg.h"

int mavg_init(mavg_t *f, uint8_t window)
{
    (void)f;
    (void)window;
    return -1; /* TODO: 实现 */
}

int32_t mavg_update(mavg_t *f, int32_t sample)
{
    (void)f;
    (void)sample;
    return 0; /* TODO: 实现 */
}

void mavg_reset(mavg_t *f)
{
    (void)f; /* TODO: 实现 */
}
