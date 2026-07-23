#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/* 组件内部：station 任务进 aio_loop 前调一次，置「已启动」。 */
void station_status_set_running(bool running);

/* 组件内部：sys_inState 转发，传 SYSIS_*（仅关心 TC_CONNECTED/DISCONNECTED）。 */
void station_status_on_instate(int state);

#ifdef __cplusplus
}
#endif
