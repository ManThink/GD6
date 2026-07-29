#pragma once

/*
 * 在任何 Parson JSON 分配前安装 PSRAM 优先分配器。
 * 目标为 PSRAM 不可用或耗尽时，单次分配自动回退默认堆。
 */
void json_memory_init(void);
