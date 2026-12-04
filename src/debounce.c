/**
 * @file debounce.c
 * @brief 按键消抖状态机 —— 【桩代码】等待实现（训练任务 T3）
 *
 * 当前为占位实现，`python scripts/run_tests.py debounce` 会失败。
 * 请先在 docs/ 中写下该模块的需求(REQ)与设计，再让 agent 按测试实现。
 */
#include "debounce.h"

void debounce_init(debounce_t *d, uint16_t threshold_ticks, uint8_t initial_level)
{
    (void)d;
    (void)threshold_ticks;
    (void)initial_level; /* TODO: 实现 */
}

debounce_event_t debounce_update(debounce_t *d, uint8_t raw)
{
    (void)d;
    (void)raw;
    return DEBOUNCE_NONE; /* TODO: 实现 */
}

uint8_t debounce_level(const debounce_t *d)
{
    (void)d;
    return 0; /* TODO: 实现 */
}
