#pragma once
/* BasicStation 编译期配置（P1）。经 CMake target_compile_options -include 注入，
 * 等价于上游 setup.gmk 的 -DCFG_* 。 */
#define CFG_sx1302       1
#define CFG_ral_lgw      1
#define CFG_lgw1         1
#define CFG_selftests    1
/* mbedTLS 4.0 将 mbedtls_ecp_keypair 的 grp/Q/d 成员隐藏为 MBEDTLS_PRIVATE(x)
 * （即 private_grp/private_Q），cups.c 直接访问这些成员。
 * MBEDTLS_ALLOW_PRIVATE_ACCESS 必须在任何 mbedtls 头被 include 之前定义，
 * 才能让 MBEDTLS_PRIVATE() 展开为裸成员名（等价于 mbedTLS 2.x/3.x 的行为）。
 * 此宏经 -include bs_cfgdefs.h 注入，早于 cups.c 的 #include "mbedtls/ecdsa.h"。
 * ESP-IDF 自身的 mbedtls/esp_config.h 也定义此宏，但 include 顺序不保证早于上游。 */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS

/* ESP-IDF mbedTLS 移植（P2，当前 framework-espidf 5.5.3 携 mbedTLS 4.0.0）：
 * 启用上游 CFG_sysrandom 分支——tls.c 直接经 sys_random()（ESP-IDF 硬件随机源）
 * 喂 mbedTLS f_rng，绕开 mbedtls entropy/ctr_drbg 那套自管熵池，简化移植。
 * 同时 sys.h 据此把声明从 sys_seed 切换为 sys_random。 */
#define CFG_sysrandom    1

/* 远程 shell（rmtsh）：上游完整实现在 src-linux/rmtsh.c，依赖 fork/exec/pty，
 * ESP32 嵌入式无法移植。定义 CFG_no_rmtsh 启用 s2e.c 内置的简化 stub
 * （s2e_handleRmtsh 报 "not implemented"、s2e_onBinary 忽略 rmtsh 二进制帧），
 * 不影响正常 LoRa 上下行。s2e_handleCommands（平台命令钩子，上游 src-linux/
 * commands.c）则在 platform-esp/sys_esp.c 提供等价空壳（返回 0=未知命令）。 */
#define CFG_no_rmtsh     1

/* 上游 setup.gmk 用 -DCFG_* 注入的版本/平台标识串（tc.c/cups.c 的 station/model 字段、
 * sys_version 等引用）。本工程无 make 时戳，给固定占位串即可（仅作 LNS 上报的元数据）。 */
#ifndef CFG_version
#define CFG_version   "2.0.6-esp-p2"
#endif
#ifndef CFG_bdate
#define CFG_bdate     "esp-idf"
#endif
#ifndef CFG_commit
#define CFG_commit    "-"
#endif
#ifndef CFG_platform
#define CFG_platform  "esp32s3"
#endif
#ifndef CFG_variant
#define CFG_variant   "std"
#endif
#ifndef CFG_logini_lvl
#define CFG_logini_lvl   DEBUG   /* 上游 enum: XDEBUG=0,DEBUG=1,...（log.c 初始化 logLevels[] 用） */
#endif
/* 64-bit 平台无需 surrogate snprintf；ESP newlib 支持 %lld。若链接报缺再开。 */

/* 补充标准头：ral.c/timesync.c 引用 INT_MAX 但未显式 include limits.h */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* BasicStation lgw1302 patch 中追加的宏，上游 ral_lgw.c 引用但本工程 sx1302_hal 未含。
 * 值来自 .upstream/basicstation/deps/lgw1302/V2.1.0-corecell.patch */
#ifndef LGW_LBT_ISSUE
#define LGW_LBT_ISSUE  1
#endif
