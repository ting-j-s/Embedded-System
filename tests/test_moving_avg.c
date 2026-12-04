#include "minunit.h"
#include "moving_avg.h"

static void test_init_validation(void)
{
    mavg_t f;
    MU_EQ_INT(-1, mavg_init(&f, 0));
    MU_EQ_INT(-1, mavg_init(&f, MAVG_MAX_WINDOW + 1));
    MU_EQ_INT(0, mavg_init(&f, 1));
    MU_EQ_INT(0, mavg_init(&f, MAVG_MAX_WINDOW));
}

static void test_window_not_full_averages_received_samples(void)
{
    mavg_t f;
    mavg_init(&f, 4);
    MU_EQ_INT(10, mavg_update(&f, 10)); /* 10/1 */
    MU_EQ_INT(15, mavg_update(&f, 20)); /* 30/2 */
    MU_EQ_INT(20, mavg_update(&f, 30)); /* 60/3 */
    MU_EQ_INT(25, mavg_update(&f, 40)); /* 100/4 */
}

static void test_window_slides_after_full(void)
{
    mavg_t f;
    mavg_init(&f, 4);
    mavg_update(&f, 10);
    mavg_update(&f, 20);
    mavg_update(&f, 30);
    mavg_update(&f, 40);
    MU_EQ_INT(35, mavg_update(&f, 50)); /* (20+30+40+50)/4 */
    MU_EQ_INT(45, mavg_update(&f, 60)); /* (30+40+50+60)/4 */
}

static void test_window_one_is_passthrough(void)
{
    mavg_t f;
    mavg_init(&f, 1);
    MU_EQ_INT(7, mavg_update(&f, 7));
    MU_EQ_INT(-3, mavg_update(&f, -3));
}

static void test_negative_values_truncate_toward_zero(void)
{
    mavg_t f;
    mavg_init(&f, 2);
    MU_EQ_INT(-10, mavg_update(&f, -10));
    MU_EQ_INT(-15, mavg_update(&f, -20)); /* -30/2 */
    mavg_reset(&f);
    mavg_init(&f, 2);
    MU_EQ_INT(-1, mavg_update(&f, -1));
    MU_EQ_INT(-1, mavg_update(&f, -2)); /* -3/2 向0截断 = -1 */
}

static void test_large_values_do_not_overflow(void)
{
    mavg_t f;
    mavg_init(&f, 4);
    for (int i = 0; i < 4; i++) {
        mavg_update(&f, 2000000000);
    }
    MU_EQ_INT(2000000000, mavg_update(&f, 2000000000));
}

static void test_reset_clears_history(void)
{
    mavg_t f;
    mavg_init(&f, 3);
    mavg_update(&f, 100);
    mavg_update(&f, 200);
    mavg_reset(&f);
    MU_EQ_INT(6, mavg_update(&f, 6)); /* 复位后只含新样本 */
}

static void test_max_window_16_boundary(void)
{
    mavg_t f;
    MU_EQ_INT(0, mavg_init(&f, MAVG_MAX_WINDOW));
    /* 连续写入 1..16，和为 136，136 / 16 = 8 */
    for (int i = 1; i <= MAVG_MAX_WINDOW; i++) {
        int32_t avg = mavg_update(&f, i);
        if (i == MAVG_MAX_WINDOW) {
            MU_EQ_INT(8, avg);
        }
    }
    /* 再写入 17，替换最旧样本 1，和为 152，152 / 16 = 9 */
    MU_EQ_INT(9, mavg_update(&f, 17));
}

int main(void)
{
    MU_RUN(test_init_validation);
    MU_RUN(test_window_not_full_averages_received_samples);
    MU_RUN(test_window_slides_after_full);
    MU_RUN(test_window_one_is_passthrough);
    MU_RUN(test_negative_values_truncate_toward_zero);
    MU_RUN(test_large_values_do_not_overflow);
    MU_RUN(test_reset_clears_history);
    MU_RUN(test_max_window_16_boundary);
    return MU_SUMMARY();
}
