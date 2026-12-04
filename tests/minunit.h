/* 极简单元测试框架：无依赖，便于在 PC 上先验证算法，再移植到板子。 */
#ifndef MINUNIT_H
#define MINUNIT_H

#include <stdio.h>

static int mu_checks = 0;
static int mu_failed = 0;

#define MU_CHECK(cond)                                                     \
    do {                                                                   \
        mu_checks++;                                                       \
        if (!(cond)) {                                                     \
            mu_failed++;                                                   \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
        }                                                                  \
    } while (0)

#define MU_EQ_INT(expected, actual)                                        \
    do {                                                                   \
        long long mu_e = (long long)(expected);                            \
        long long mu_a = (long long)(actual);                              \
        mu_checks++;                                                       \
        if (mu_e != mu_a) {                                                \
            mu_failed++;                                                   \
            printf("  FAIL %s:%d: %s 期望 %lld，实际 %lld\n", __FILE__,    \
                   __LINE__, #actual, mu_e, mu_a);                         \
        }                                                                  \
    } while (0)

#define MU_RUN(fn)                                                         \
    do {                                                                   \
        printf("[RUN ] %s\n", #fn);                                        \
        fn();                                                              \
    } while (0)

#define MU_SUMMARY()                                                       \
    (printf("%d 项检查，%d 项失败\n", mu_checks, mu_failed),               \
     mu_failed ? 1 : 0)

#endif /* MINUNIT_H */
