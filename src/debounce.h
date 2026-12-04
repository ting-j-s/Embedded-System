/**
 * @file debounce.h
 * @brief 按键消抖状态机（训练任务 T3）
 *
 * 行为约定（测试以此为准）：
 *  - 原始电平约定：raw = 1 表示按下，0 表示松开（板上电平极性在驱动层转换）。
 *  - 以“采样节拍”为时间单位：每个节拍调用一次 debounce_update(d, raw)。
 *  - 只有当 raw 与当前稳定电平不同，并且连续保持 threshold 个节拍，才确认状态翻转，
 *    并在“确认的那个节拍”返回事件；中途一旦 raw 回到稳定电平，计数清零。
 *  - threshold 传 0 时按 1 处理（即不消抖，立即确认）。
 */
#ifndef DEBOUNCE_H
#define DEBOUNCE_H

#include <stdint.h>

typedef enum {
    DEBOUNCE_NONE = 0,
    DEBOUNCE_PRESSED = 1,
    DEBOUNCE_RELEASED = 2
} debounce_event_t;

typedef struct {
    uint8_t stable;      /* 当前稳定电平 0/1 */
    uint16_t cnt;        /* 与稳定电平不同的连续节拍数 */
    uint16_t threshold;  /* 确认所需连续节拍数，>= 1 */
} debounce_t;

/** 初始化；initial_level 为上电时的稳定电平（0 松开 / 1 按下）。 */
void debounce_init(debounce_t *d, uint16_t threshold_ticks, uint8_t initial_level);

/** 输入一个原始采样，返回本节拍产生的事件。 */
debounce_event_t debounce_update(debounce_t *d, uint8_t raw);

/** 读取当前稳定电平。 */
uint8_t debounce_level(const debounce_t *d);

#endif /* DEBOUNCE_H */
