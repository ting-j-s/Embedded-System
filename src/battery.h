/**
 * @file battery.h
 * @brief 锂电池电压到电量百分比的分段线性换算模块（训练任务 T4）
 *
 * 行为约定（对应 REQ-002, REQ-102, ADR-0001）：
 *  - 输入电压 mv 单位 mV（uint32_t），输出电量百分比 0..100（uint8_t）。
 *  - 高于曲线最高电压钳位为末点电量（默认 100），低于最低电压钳位为首点电量（默认 0）。
 *  - 全程采用纯整型运算，不使用浮点类型，防溢出、防除零。
 *  - 采样表必须至少含 2 个点、电压严格递增、电量单调不减且 <= 100。
 */
#ifndef BATTERY_H
#define BATTERY_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t mv;
    uint8_t pct;
} battery_point_t;

/** 校验采样曲线表是否合法；合法返回 0，非法返回 -1。 */
int battery_curve_validate(const battery_point_t *pts, size_t n);

/** 按自定义采样曲线换算电量（纯整型四舍五入）；成功返回 0，非法参数返回 -1。 */
int battery_percent_from_curve(uint32_t mv, const battery_point_t *pts, size_t n, uint8_t *out_pct);

/** 按默认训练放电曲线换算电池电压（mV）为电量百分比（0..100）。 */
uint8_t battery_percent(uint32_t mv);

#endif /* BATTERY_H */
