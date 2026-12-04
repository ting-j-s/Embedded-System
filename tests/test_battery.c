#include "battery.h"
#include "minunit.h"
#include <stdint.h>

static void test_exact_sample_points(void)
{
    MU_EQ_INT(0, battery_percent(3300));
    MU_EQ_INT(10, battery_percent(3500));
    MU_EQ_INT(40, battery_percent(3700));
    MU_EQ_INT(70, battery_percent(3900));
    MU_EQ_INT(100, battery_percent(4200));
}

static void test_piecewise_linear_interpolation_hand_calculated(void)
{
    /* [3300,3500] 0->10: 3400 => 0 + (100*10 + 100)/200 = 5 */
    MU_EQ_INT(5, battery_percent(3400));
    /* [3500,3700] 10->40: 3600 => 10 + (100*30 + 100)/200 = 25 */
    MU_EQ_INT(25, battery_percent(3600));
    /* [3700,3900] 40->70: 3800 => 40 + (100*30 + 100)/200 = 55 */
    MU_EQ_INT(55, battery_percent(3800));
    /* [3900,4200] 70->100: 4000 => 70 + (100*30 + 150)/300 = 80 */
    MU_EQ_INT(80, battery_percent(4000));
    /* [3900,4200] 70->100: 4050 => 70 + (150*30 + 150)/300 = 85 */
    MU_EQ_INT(85, battery_percent(4050));
}

static void test_out_of_range_clamping(void)
{
    MU_EQ_INT(0, battery_percent(0));
    MU_EQ_INT(0, battery_percent(3299));
    MU_EQ_INT(100, battery_percent(4201));
    MU_EQ_INT(100, battery_percent(5000));
    MU_EQ_INT(100, battery_percent(UINT32_MAX));
}

static void test_invalid_curve_rejected_defensively(void)
{
    const battery_point_t single_pt[] = {{3300, 0}};
    const battery_point_t dup_mv[] = {{3300, 0}, {3500, 10}, {3500, 40}, {4200, 100}};
    const battery_point_t non_inc_mv[] = {{3300, 0}, {3700, 40}, {3500, 50}, {4200, 100}};
    const battery_point_t dec_pct[] = {{3300, 0}, {3600, 50}, {3900, 40}, {4200, 100}};
    const battery_point_t over_pct[] = {{3300, 0}, {4200, 101}};
    uint8_t out = 99;

    MU_EQ_INT(-1, battery_curve_validate(NULL, 2));
    MU_EQ_INT(-1, battery_curve_validate(single_pt, 1));
    MU_EQ_INT(-1, battery_curve_validate(dup_mv, 4));
    MU_EQ_INT(-1, battery_curve_validate(non_inc_mv, 4));
    MU_EQ_INT(-1, battery_curve_validate(dec_pct, 4));
    MU_EQ_INT(-1, battery_curve_validate(over_pct, 2));

    MU_EQ_INT(-1, battery_percent_from_curve(3600, dup_mv, 4, &out));
    MU_EQ_INT(-1, battery_percent_from_curve(3600, non_inc_mv, 4, NULL));
}

static void test_valid_custom_curve(void)
{
    const battery_point_t custom[] = {{3000, 0}, {3600, 50}, {4200, 100}};
    uint8_t out = 0;

    MU_EQ_INT(0, battery_curve_validate(custom, 3));
    MU_EQ_INT(0, battery_percent_from_curve(3300, custom, 3, &out));
    MU_EQ_INT(25, out);
    MU_EQ_INT(0, battery_percent_from_curve(2500, custom, 3, &out));
    MU_EQ_INT(0, out);
    MU_EQ_INT(0, battery_percent_from_curve(4500, custom, 3, &out));
    MU_EQ_INT(100, out);
}

int main(void)
{
    MU_RUN(test_exact_sample_points);
    MU_RUN(test_piecewise_linear_interpolation_hand_calculated);
    MU_RUN(test_out_of_range_clamping);
    MU_RUN(test_invalid_curve_rejected_defensively);
    MU_RUN(test_valid_custom_curve);
    return MU_SUMMARY();
}
