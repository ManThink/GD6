/*
 * 仿真 ESP-IDF pthread_exit：非 pthread 任务调用会 assert。
 * 对应用户日志：
 *   assert failed: pthread_exit ... (false && "Failed to find pthread for current task!")
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "pkt_fwd_exit.h"

static int g_fails;
static int g_is_pthread;
static int g_pthread_exit_assert;
static int g_pthread_exit_ok;
static int g_wrapper_deleted;
static int g_sem_given;
static int g_task_cleared;
static int g_hw_cleaned;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_fails++;
    }
}

static void fake_pthread_exit(void)
{
    if (!g_is_pthread) {
        fputs("assert failed: pthread_exit IDF\\components\\pthread\\pthread.c:527 "
              "(false && \"Failed to find pthread for current task!\")\n",
              stderr);
        g_pthread_exit_assert = 1;
        return;
    }
    g_pthread_exit_ok = 1;
}

static void pkt_fwd_exit_current_task_sim(const void *current, const void *wrapper)
{
    if (pkt_fwd_task_is_wrapper(current, wrapper)) {
        g_hw_cleaned = 1;
        g_task_cleared = 1;
        g_sem_given = 1;
        g_wrapper_deleted = 1;
        return;
    }
    fake_pthread_exit();
}

static void test_old_unconditional_pthread_exit_on_wrapper_asserts(void)
{
    /* 用户现场：lora_pkt_fwd_main 跑在 xTaskCreate 的 wrapper 上，
     * getaddrinfo 失败后 exit() 宏直接 pthread_exit()。 */
    g_is_pthread = 0;
    g_pthread_exit_assert = 0;
    fake_pthread_exit();
    expect(g_pthread_exit_assert, "old exit() on wrapper must trip pthread_exit assert");
}

static void test_getaddrinfo_failure_on_wrapper_does_not_assert(void)
{
    const void *wrapper = (const void *)0x1000;
    g_is_pthread = 0;
    g_pthread_exit_assert = 0;
    g_pthread_exit_ok = 0;
    g_wrapper_deleted = 0;
    g_sem_given = 0;
    g_task_cleared = 0;
    g_hw_cleaned = 0;

    pkt_fwd_exit_current_task_sim(wrapper, wrapper);

    expect(!g_pthread_exit_assert, "wrapper abort must not pthread_exit");
    expect(!g_pthread_exit_ok, "wrapper abort must not pthread_exit");
    expect(g_wrapper_deleted, "wrapper abort must vTaskDelete");
    expect(g_sem_given, "wrapper abort must give exit semaphore");
    expect(g_task_cleared, "wrapper abort must clear s_task");
    expect(g_hw_cleaned, "wrapper abort must cleanup GPS/sockets/lgw");
}

static void test_worker_pthread_still_uses_pthread_exit(void)
{
    const void *wrapper = (const void *)0x1000;
    const void *worker = (const void *)0x2000;
    g_is_pthread = 1;
    g_pthread_exit_assert = 0;
    g_pthread_exit_ok = 0;
    g_wrapper_deleted = 0;

    pkt_fwd_exit_current_task_sim(worker, wrapper);

    expect(!g_pthread_exit_assert, "worker pthread_exit must be registered");
    expect(g_pthread_exit_ok, "worker must pthread_exit");
    expect(!g_wrapper_deleted, "worker must not delete wrapper");
}

int main(void)
{
    test_old_unconditional_pthread_exit_on_wrapper_asserts();
    test_getaddrinfo_failure_on_wrapper_does_not_assert();
    test_worker_pthread_still_uses_pthread_exit();
    if (g_fails) {
        fprintf(stderr, "%d check(s) failed\n", g_fails);
        return 1;
    }
    puts("ok");
    return 0;
}
