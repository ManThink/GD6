#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 开机一次性冷上电（power-cycle）LoRa(SX1302/SX1250) + 4G 模组共用电源轨。
 *
 * 引脚由 CONFIG_PERIPH_POWER_EN_GPIO 指定，高电平有效（HIGH=供电，LOW=断电）。
 * 时序：配置为输出 → 拉低断电(PERIPH_POWER_OFF_MS) → 拉高上电(PERIPH_POWER_SETTLE_MS)
 * → 返回并保持 HIGH。同步阻塞约 (OFF + SETTLE) ms。
 *
 * 仅应在启动序列调用一次（main.c phase 0，早于 cellular_4g_init() 与
 * sx1302_selftest()）。运行期不得再调用——那会让 4G 与 LoRa 同时掉电。
 *
 * CONFIG_PERIPH_POWER_EN_GPIO < 0 时为空操作（禁用）。
 */
void periph_power_reset(void);

#ifdef __cplusplus
}
#endif
