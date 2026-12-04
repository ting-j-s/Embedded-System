/**
 * @file moving_avg.h
 * @brief 滑动平均滤波器（训练任务 T2）
 *
 * 行为约定（测试以此为准，请先读懂再让 agent 实现）：
 *  - 窗口大小 window 取 1..MAVG_MAX_WINDOW，超出范围 mavg_init 返回 -1。
 *  - 窗口未填满时，对“已收到的全部样本”求平均（不补零）。
 *  - 窗口填满后，新样本替换最旧样本。
 *  - 平均值为整数除法，向 0 截断（C 语言默认行为），例如 (-10 + -20) / 2 = -15，(-1 + -2) / 2 = -1。
 *  - 必须使用 int64_t 累加，避免大样本值溢出。
 */
#ifndef MOVING_AVG_H
#define MOVING_AVG_H

#include <stdint.h>

#define MAVG_MAX_WINDOW 16

typedef struct {
    int32_t buf[MAVG_MAX_WINDOW];
    uint8_t window; /* 窗口大小 */
    uint8_t count;  /* 已收到的样本数（最大为 window） */
    uint8_t idx;    /* 下一个写入位置 */
    int64_t sum;    /* 当前窗口内样本之和 */
} mavg_t;

/** 初始化；成功返回 0，window 非法返回 -1。 */
int mavg_init(mavg_t *f, uint8_t window);

/** 输入一个样本，返回当前平均值。 */
int32_t mavg_update(mavg_t *f, int32_t sample);

/** 清空历史，保留窗口大小。 */
void mavg_reset(mavg_t *f);

#endif /* MOVING_AVG_H */
