#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * wrapper 由 xTaskCreate 创建，不在 ESP-IDF pthread 登记表里。
 * 对它调用 pthread_exit() 会 assert：Failed to find pthread for current task。
 */
static inline bool pkt_fwd_task_is_wrapper(const void *current, const void *wrapper)
{
    return wrapper != NULL && current == wrapper;
}

#ifdef __cplusplus
}
#endif
