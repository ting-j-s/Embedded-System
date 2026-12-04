/**
 * @file battery.c
 * @brief 锂电池电压分段线性插值换算实现（训练任务 T4）
 */
#include "battery.h"

static const battery_point_t s_default_curve[] = {
    {3300U, 0U},
    {3500U, 10U},
    {3700U, 40U},
    {3900U, 70U},
    {4200U, 100U},
};

int battery_curve_validate(const battery_point_t *pts, size_t n)
{
    if (pts == NULL || n < 2U) {
        return -1;
    }
    if (pts[0].pct > 100U) {
        return -1;
    }
    for (size_t i = 1U; i < n; i++) {
        if (pts[i].mv <= pts[i - 1U].mv) {
            return -1;
        }
        if (pts[i].pct < pts[i - 1U].pct || pts[i].pct > 100U) {
            return -1;
        }
    }
    return 0;
}

int battery_percent_from_curve(uint32_t mv, const battery_point_t *pts, size_t n, uint8_t *out_pct)
{
    if (out_pct == NULL || battery_curve_validate(pts, n) != 0) {
        return -1;
    }

    if (mv <= pts[0].mv) {
        *out_pct = pts[0].pct;
        return 0;
    }
    if (mv >= pts[n - 1U].mv) {
        *out_pct = pts[n - 1U].pct;
        return 0;
    }

    for (size_t i = 1U; i < n; i++) {
        if (mv <= pts[i].mv) {
            uint64_t delta_mv = (uint64_t)(mv - pts[i - 1U].mv);
            uint64_t span_mv = (uint64_t)(pts[i].mv - pts[i - 1U].mv);
            uint64_t delta_pct = (uint64_t)(pts[i].pct - pts[i - 1U].pct);
            uint64_t interp = (delta_mv * delta_pct + (span_mv / 2U)) / span_mv;
            *out_pct = (uint8_t)((uint64_t)pts[i - 1U].pct + interp);
            return 0;
        }
    }

    *out_pct = pts[n - 1U].pct;
    return 0;
}

uint8_t battery_percent(uint32_t mv)
{
    uint8_t pct = 0U;
    (void)battery_percent_from_curve(mv, s_default_curve, sizeof(s_default_curve) / sizeof(s_default_curve[0]), &pct);
    return pct;
}
