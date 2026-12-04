#include "debounce.h"
#include "minunit.h"

/* 依次喂入采样序列，返回最后一个节拍的事件 */
static debounce_event_t feed(debounce_t *d, const uint8_t *seq, int n, debounce_event_t *first_non_none, int *first_idx)
{
    debounce_event_t last = DEBOUNCE_NONE;
    *first_non_none = DEBOUNCE_NONE;
    *first_idx = -1;
    for (int i = 0; i < n; i++) {
        last = debounce_update(d, seq[i]);
        if (last != DEBOUNCE_NONE && *first_idx < 0) {
            *first_non_none = last;
            *first_idx = i;
        }
    }
    return last;
}

static void test_press_confirmed_after_threshold(void)
{
    debounce_t d;
    debounce_init(&d, 3, 0);
    MU_EQ_INT(DEBOUNCE_NONE, debounce_update(&d, 1));
    MU_EQ_INT(DEBOUNCE_NONE, debounce_update(&d, 1));
    MU_EQ_INT(DEBOUNCE_PRESSED, debounce_update(&d, 1)); /* 第3个连续节拍 */
    MU_EQ_INT(1, debounce_level(&d));
    MU_EQ_INT(DEBOUNCE_NONE, debounce_update(&d, 1)); /* 之后不重复上报 */
}

static void test_short_glitch_is_ignored(void)
{
    debounce_t d;
    debounce_init(&d, 3, 0);
    MU_EQ_INT(DEBOUNCE_NONE, debounce_update(&d, 1));
    MU_EQ_INT(DEBOUNCE_NONE, debounce_update(&d, 1));
    MU_EQ_INT(DEBOUNCE_NONE, debounce_update(&d, 0)); /* 回到稳定电平，计数清零 */
    MU_EQ_INT(0, debounce_level(&d));
    MU_EQ_INT(DEBOUNCE_NONE, debounce_update(&d, 1));
    MU_EQ_INT(DEBOUNCE_NONE, debounce_update(&d, 1));
    MU_EQ_INT(DEBOUNCE_PRESSED, debounce_update(&d, 1)); /* 重新计满3次 */
}

static void test_bounce_then_stable_press(void)
{
    debounce_t d;
    const uint8_t seq[] = {1, 0, 1, 1, 1};
    debounce_event_t ev;
    int idx;
    debounce_init(&d, 3, 0);
    feed(&d, seq, 5, &ev, &idx);
    MU_EQ_INT(DEBOUNCE_PRESSED, ev);
    MU_EQ_INT(4, idx); /* 抖动清零后，第5个节拍才确认 */
}

static void test_release_confirmed_after_threshold(void)
{
    debounce_t d;
    debounce_init(&d, 2, 1); /* 上电时即为按下状态 */
    MU_EQ_INT(1, debounce_level(&d));
    MU_EQ_INT(DEBOUNCE_NONE, debounce_update(&d, 0));
    MU_EQ_INT(DEBOUNCE_RELEASED, debounce_update(&d, 0));
    MU_EQ_INT(0, debounce_level(&d));
}

static void test_threshold_zero_acts_as_one(void)
{
    debounce_t d;
    debounce_init(&d, 0, 0);
    MU_EQ_INT(DEBOUNCE_PRESSED, debounce_update(&d, 1));
    MU_EQ_INT(DEBOUNCE_RELEASED, debounce_update(&d, 0));
}

static void test_full_press_release_cycle(void)
{
    debounce_t d;
    const uint8_t seq[] = {0, 1, 1, 1, 1, 0, 0, 0};
    int pressed = 0, released = 0;
    debounce_init(&d, 3, 0);
    for (int i = 0; i < 8; i++) {
        debounce_event_t e = debounce_update(&d, seq[i]);
        if (e == DEBOUNCE_PRESSED) pressed++;
        if (e == DEBOUNCE_RELEASED) released++;
    }
    MU_EQ_INT(1, pressed);
    MU_EQ_INT(1, released);
}

int main(void)
{
    MU_RUN(test_press_confirmed_after_threshold);
    MU_RUN(test_short_glitch_is_ignored);
    MU_RUN(test_bounce_then_stable_press);
    MU_RUN(test_release_confirmed_after_threshold);
    MU_RUN(test_threshold_zero_acts_as_one);
    MU_RUN(test_full_press_release_cycle);
    return MU_SUMMARY();
}
