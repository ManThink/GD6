#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/spi_master.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Hardware pin map (SPI2_HOST / HSPI) ---- */
#define W5500_SPI_HOST          SPI2_HOST
#define W5500_PIN_MISO          12
#define W5500_PIN_MOSI          11
#define W5500_PIN_SCLK          13
#define W5500_PIN_CS            10
#define W5500_PIN_INT           14
#define W5500_PIN_RST           21   /* non-strapping; set -1 to skip HW reset */
#define W5500_SPI_CLOCK_MHZ     20

/* ---- Ethernet power control ---- */
#define W5500_PIN_PWR           47   /* 以太网供电控制 GPIO；设 -1 跳过 */
#define W5500_PWR_ACTIVE_HIGH   1    /* 1 = 高电平供电，0 = 低电平供电 */
#define W5500_PWR_STABILIZE_MS  100  /* 上电后等电源稳定再复位/SPI */
#define W5500_PWR_OFF_HOLD_MS   200  /* 断电后最短保持时间，等电源轨放电再上电 */

/* ---- IP mode (compile-time switch) ---- */
#define W5500_USE_STATIC_IP     0    /* 0 = DHCP, 1 = static */

#if W5500_USE_STATIC_IP
#define W5500_STATIC_IP         "192.168.1.50"
#define W5500_STATIC_NETMASK    "255.255.255.0"
#define W5500_STATIC_GATEWAY    "192.168.1.1"
#define W5500_STATIC_DNS_MAIN   "223.5.5.5"
#define W5500_STATIC_DNS_BACKUP "114.114.114.114"
#endif

/* ---- SNTP / timezone ---- */
#define W5500_SNTP_SERVER       "ntp.aliyun.com"
#define W5500_SNTP_BACKUP       "cn.pool.ntp.org"
#define W5500_SNTP_POOL         "pool.ntp.org"
#define W5500_TIMEZONE          "CST-8"
/* 主机名含结尾 NUL。与 lwIP CONFIG_LWIP_SNTP_MAX_SERVERS 保持一致。 */
#define NTP_CONFIG_PATH         "/spiffs/ntp_config.json"
#define NTP_SERVER_SLOTS        3
#define NTP_SERVER_LEN          254
#define NTP_TIMEZONE_LEN        16

/* ---- HTTP self-test ---- */
#define W5500_HTTP_TEST_URL     "http://www.baidu.com"
#define W5500_HTTP_TIMEOUT_MS   10000

/**
 * Bring up the W5500 SPI Ethernet driver.
 *
 * Preconditions (app_main responsibility):
 *   - nvs_flash_init()
 *   - esp_netif_init()
 *   - esp_event_loop_create_default()
 *
 * Non-blocking: returns ESP_OK once the driver has been started; does not wait
 * for link up or IP acquisition. On failure, internal state is cleaned up.
 */
esp_err_t ethernet_w5500_init(void);

/** 按 /spiffs/eth_config.json 的 power_on 应用启动状态；缺失或非法值默认上电。 */
esp_err_t ethernet_w5500_start_from_config(void);

/**
 * 获取/释放 Ethernet 高层操作锁。
 * 同时需要两层锁时，固定锁顺序为 operation -> power；禁止反向或递归获取。
 */
esp_err_t ethernet_w5500_operation_begin(void);
void ethernet_w5500_operation_end(void);

/** Block until IP is obtained, or timeout. */
esp_err_t ethernet_w5500_wait_for_ip(uint32_t timeout_ms);

/** True once link is up and IP has been obtained. */
bool ethernet_w5500_is_connected(void);

/** 主机名或 IPv4。拒绝空串、端口、路径和前导零。 */
bool ethernet_w5500_ntp_host_valid(const char *host);

/** 服务器名比较，忽略大小写。 */
bool ethernet_w5500_ntp_same_host(const char *a, const char *b);

/** 固定 UTC 偏移白名单，保留 CST-8 作为出厂默认；不自动切换夏令时。 */
bool ethernet_w5500_ntp_timezone_valid(const char *timezone);

/** 调用方持有配置事务锁时应用时区，不修改系统 UTC 时钟。 */
esp_err_t ethernet_w5500_ntp_apply_timezone(const char *timezone);

/** SPIFFS 挂载后、网络任务启动前恢复时区；缺失或非法配置使用出厂默认。 */
esp_err_t ethernet_w5500_ntp_init_timezone(void);

/**
 * NTP 配置事务锁：写入、文件替换和变更通知必须在同一事务中。
 * 持锁期间不能调用 ntp_load 或 sntp_sync；它们会自行获取此锁。
 */
esp_err_t ethernet_w5500_ntp_config_begin(void);
void ethernet_w5500_ntp_config_end(void);

/**
 * 读取 /spiffs/ntp_config.json（损坏时回退 .bak）。
 * 内部持有配置事务锁。hosts 必须有 NTP_SERVER_SLOTS 行。
 * 成功时 *count 为 1..NTP_SERVER_SLOTS；无有效配置时填入出厂默认。
 */
esp_err_t ethernet_w5500_ntp_load(char hosts[][NTP_SERVER_LEN], size_t *count,
                                 char timezone[NTP_TIMEZONE_LEN]);

/** 调用方已持有配置事务锁时读取；只读时区可将 hosts/count 同时传 NULL。timezone 可为 NULL。 */
void ethernet_w5500_ntp_load_locked(char hosts[][NTP_SERVER_LEN], size_t *count,
                                   char timezone[NTP_TIMEZONE_LEN]);

/** 尚未对时且没有在途任务时，启动重试任务。供网口 / PPP 拿到 IP 时调用。 */
void ethernet_w5500_sntp_kick(void);

/** 配置已写入。清掉“已对时”标记并立刻再对一次。 */
void ethernet_w5500_sntp_config_changed(void);

/** 启动 SNTP 并等待首次对时，最长 timeout_ms；保留当前本地时区。 */
esp_err_t ethernet_w5500_sntp_sync(uint32_t timeout_ms);

/** Single blocking HTTP GET against W5500_HTTP_TEST_URL. */
esp_err_t ethernet_w5500_http_selftest(void);

/** Get current IP configuration snapshot. */
esp_err_t ethernet_w5500_get_ip_config(esp_netif_ip_info_t *ip_info,
                                        esp_netif_dns_info_t *dns_main,
                                        esp_netif_dns_info_t *dns_backup,
                                        bool *is_dhcp);

/** Teardown (reverse of init). NULL-safe. */
esp_err_t ethernet_w5500_deinit(void);

/** Get the underlying esp_netif handle (NULL before init). */
esp_netif_t *ethernet_w5500_get_netif(void);

/** Get the negotiated link parameters. Returns ESP_ERR_INVALID_STATE if the
 *  link has never come up since boot. Pointers may be NULL. */
esp_err_t ethernet_w5500_get_link_info(int *speed_mbps, bool *full_duplex);

/** Set Ethernet power. on=true: drive power pin + init driver stack;
 *  on=false: deinit driver stack + cut power. Serialized internally.
 *  Returns ESP_OK on success (or if already in requested state). */
esp_err_t ethernet_w5500_power_set(bool on);

/** Power-cycle the Ethernet hardware (off then on). */
esp_err_t ethernet_w5500_power_cycle(void);

/** True if Ethernet is currently powered on. */
bool ethernet_w5500_power_is_on(void);

#ifdef __cplusplus
}
#endif
