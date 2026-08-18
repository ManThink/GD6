#include <stdbool.h>

#include "esp_log.h"
#include "esp_err.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_spiffs.h"
#include "nvs_flash.h"
#include "esp_system.h"
#include "esp_app_desc.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ethernet_w5500.h"
#include "sx1302_selftest.h"
#include "pkt_fwd.h"
#include "basicstation.h"
#include "wifi_ap.h"
#include "wifi_desired.h"
#include "web_server.h"
#include "cellular_4g.h"
#include "net_route_mgr.h"
#include "mqtt_bridge.h"
#include "remote_config.h"
#include "auth.h"
#include "sys_log.h"
#include "status_led.h"
#include "factory_reset.h"
#include "fault_alarm.h"
#include "periph_power.h"
#include "uplink_driver.h"
#include "debug_cli.h"
#include "json_memory.h"
#include "memory_diag.h"

static const char *TAG = "main";

/* 启动等待网络的超时；同时作为运行期断网容忍阈值。单位：秒。 */
#define NET_WAIT_TIMEOUT_S 300

static esp_err_t mount_spiffs(void) {
    esp_vfs_spiffs_conf_t cfg = {
        .base_path       = "/spiffs",
        .partition_label = "storage",
        .max_files       = 10,
        .format_if_mount_failed = false,
    };
    esp_err_t err = esp_vfs_spiffs_register(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPIFFS mount failed: %s", esp_err_to_name(err));
        return err;
    }
    size_t total = 0, used = 0;
    if (esp_spiffs_info("storage", &total, &used) == ESP_OK) {
        ESP_LOGI(TAG, "SPIFFS mounted: %u / %u bytes used", (unsigned)used, (unsigned)total);
    }
    return ESP_OK;
}

/* SNTP retry: kicked off by the first uplink that gets an IP. The kick spawns
 * a one-shot task that keeps trying until the time is synced — earlier this
 * was fire-and-forget and a single transient DNS / NTP failure left the clock
 * stuck at the 1970 epoch, which corrupts every LoRa packet timestamp. */
static volatile bool s_sntp_synced  = false;
static volatile bool s_sntp_pending = false;

static void sntp_retry_task(void *arg)
{
    (void)arg;
    int backoff_s = 5;
    while (!s_sntp_synced) {
        if (ethernet_w5500_sntp_sync(15000) == ESP_OK) {
            s_sntp_synced = true;
            break;
        }
        ESP_LOGW(TAG, "SNTP sync failed; retrying in %d s", backoff_s);
        vTaskDelay(pdMS_TO_TICKS(backoff_s * 1000));
        if (backoff_s < 300) backoff_s *= 2;
    }
    s_sntp_pending = false;
    vTaskDelete(NULL);
}

static void sntp_kick_once(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id; (void)data;
    if (s_sntp_synced || s_sntp_pending) return;
    s_sntp_pending = true;
    if (xTaskCreatePinnedToCore(sntp_retry_task, "sntp_retry", 4096, NULL, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        ESP_LOGE(TAG, "failed to spawn SNTP retry task");
        s_sntp_pending = false;
    }
}

/* 网络看门狗：pkt_fwd 启动后常驻。连续断网累计 NET_WAIT_TIMEOUT_S 秒则重启。
 * 有网即清零计数；net_route_mgr 的主备切换会让任一链路恢复时立即反映为 has_uplink。 */
static void net_watchdog_task(void *arg)
{
    (void)arg;
    int down_s = 0;
    while (1) {
        if (net_route_mgr_has_uplink()) {
            down_s = 0;
        } else {
            down_s++;
            if (down_s >= NET_WAIT_TIMEOUT_S) {
                ESP_LOGE(TAG, "uplink down for %d s; restarting", down_s);
                esp_restart();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* BasicStation station 跑在专用大栈任务上：aio_loop 单任务承载 TLS+WS+JSON+ral。
 * 栈 ≥16KB（同 selftest，ral_config 在栈上解析 JSON）。本任务不返回。 */
static void basicstation_run_task(void *arg)
{
    (void)arg;
    /* 等上行链路拿到 IP 才连 TTN（复用 pkt_fwd 同款 uplink 门）。 */
    while (!net_route_mgr_has_uplink()) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGI(TAG, "uplink ready -- starting BasicStation station");
    basicstation_run();                 /* 正常不返回（aio_loop） */
    ESP_LOGE(TAG, "basicstation_run returned -- station stopped");
    vTaskDelete(NULL);
}

void app_main(void)
{
    /* 所有 Parson 对象优先进入 PSRAM，避免控制台 JSON 碎片化内部 DMA 堆。*/
    json_memory_init();

    ESP_LOGI(TAG, "Starting ESP32-S3 LoRa Gateway");

    /* 启动即打印固件版本（来自 version.txt → app_desc）+ 构建时间，便于串口确认固件。 */
    const esp_app_desc_t *app_desc = esp_app_get_description();
    if (app_desc) {
        ESP_LOGI(TAG, "固件版本 %s（构建于 %s %s）",
                 app_desc->version, app_desc->date, app_desc->time);
    }

    /* ---- Phase 0: NVS + netif + event loop ---- */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    /* 鉴权与日志捕获尽早就绪：均非致命，失败仅告警不阻断启动。 */
    if (auth_init() != ESP_OK) {
        ESP_LOGW(TAG, "auth_init failed; auth may not work");
    }
    if (sys_log_init() != ESP_OK) {
        ESP_LOGW(TAG, "sys_log_init failed; /api/logs will be empty");
    } else {
        /* 让 packet forwarder 的 printf/MSG 也镜像进系统日志，供 web 控制台查看。 */
        pkt_fwd_set_log_sink(sys_log_push);
    }

    /* 状态灯 + 按键恢复出厂：尽早就绪，需独立于后续阶段；均非致命。
     * 注意：故障报警灯 fault_alarm_init() 不在此处——它的轮询任务启动即读
     * /spiffs/global_conf.json 决定 station/pktfwd 分支，必须等 phase 1 挂好
     * SPIFFS 后再启，否则读不到配置会把 is_station 永久缓存成 pktfwd → station
     * 模式下恒判 pkt_fwd 未运行 → 连接正常也常亮误报。详见 phase 1 末。 */
    if (status_led_init() != ESP_OK) {
        ESP_LOGW(TAG, "status_led_init failed; no heartbeat LED");
    }
    if (factory_reset_init() != ESP_OK) {
        ESP_LOGW(TAG, "factory_reset_init failed; button recovery unavailable");
    }
    periph_power_reset();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    memory_diag_log("phase0_core_ready");

    /* ---- Phase 1: SPIFFS (mount early so config is available) ---- */
    bool spiffs_ok = (mount_spiffs() == ESP_OK);

    /* 故障报警灯：必须在 SPIFFS 挂载后才启动。其轮询任务（优先级 4，高于本主任务）
     * 一启动就读 /spiffs/global_conf.json 选 station/pktfwd 分支并**永久缓存**结果；
     * 若在 phase 0 就启，SPIFFS 未挂、配置读不到 → 回退缓存成 pktfwd → station 模式
     * 恒走 pkt_fwd 分支判「未运行」→ 连接正常仍常亮误报。仍远早于 phase 5，
     * 不影响「独立于 pkt_fwd 启动、覆盖 SX1302 自检失败」的初衷。非致命。 */
    if (fault_alarm_init() != ESP_OK) {
        ESP_LOGW(TAG, "fault_alarm_init failed; no fault alarm LED");
    }

    /* Debug 串口 CLI：SPIFFS 就绪后尽早可写 GatewayID；失败非致命。 */
    if (spiffs_ok) {
        if (debug_cli_start() != ESP_OK) {
            ESP_LOGW(TAG, "debug_cli_start failed; serial config unavailable");
        }
    } else {
        ESP_LOGW(TAG, "SPIFFS unavailable; debug CLI not started");
    }

    /* ---- Phase 2: WiFi AP (non-blocking, async) ---- */
    if (wifi_desired_boot() != ESP_OK) {
        ESP_LOGW(TAG, "WiFi AP init failed; web config unavailable over WiFi");
    }
    
    /* ---- Phase 3: Uplink networks (Ethernet + optional 4G) ---- */
    /* 先冷上电（power-cycle）LoRa+4G 共用电源轨（GPIO16，低电平有效），再让各模块
     * 初始化。必须早于 cellular_4g_init() 与 phase 5 的 sx1302_selftest()——二者的
     * 复位/AT 交互都假设芯片已上电（W5500 在独立电源轨，不受此影响）。
     * 同步阻塞 ~700ms，安全（紧随其后本就会阻塞最多 10s 等以太网）。 */
    
    net_route_mgr_init();
    /* One-shot SNTP: fire on the first uplink IP (eth or ppp). */
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, sntp_kick_once, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_PPP_GOT_IP, sntp_kick_once, NULL);

    esp_err_t eth_start = ethernet_w5500_start_from_config();
    if (eth_start != ESP_OK) {
        ESP_LOGE(TAG, "ethernet_w5500_start_from_config failed: %s", esp_err_to_name(eth_start));
        /* Continue — WiFi AP / 4G may still allow recovery */
    } else if (ethernet_w5500_power_is_on()) {
        /* Don't block 30s on ethernet; route_mgr will pick whichever link comes up. */
        ethernet_w5500_wait_for_ip(10000);
    } else {
        ESP_LOGI(TAG, "Ethernet remains powered off by configuration");
    }

    if (cellular_4g_init() != ESP_OK) {
        ESP_LOGW(TAG, "cellular_4g_init failed; continuing without 4G");
    }
    /* Hand the netif pointers to the route manager (either may be NULL). */
    net_route_mgr_set_netifs(ethernet_w5500_get_netif(), cellular_4g_get_netif());
    /* WiFi STA netif was created in phase 2 (wifi_desired_boot); register it so the
     * route manager can route over it (priority ETH > WiFi STA > 4G). */
    net_route_mgr_set_sta_netif(wifi_sta_get_netif());
    ESP_LOGI(TAG, "WiFi STA netif registered with route manager");
    net_route_mgr_reevaluate();
    memory_diag_log("phase3_network_ready");

    /* ---- Phase 4: Web server ---- */
    if (spiffs_ok) {
        if (web_server_start() != ESP_OK) {
            ESP_LOGW(TAG, "Web server failed to start");
        }
        /* 远程 MQTT 配置通道：放在 phase 4 而非 phase 5（与 pkt_fwd 并列）的原因
         * —— 它是远程"管理/恢复"通道，应独立于 pkt_fwd 的 uplink 门，哪怕 LoRa
         * 因无 uplink 被跳过也要能远程改配置。esp-mqtt 自带永久重连，网络未就绪
         * 也无妨；config.enabled=false 时为廉价空操作。 */
        if (remote_config_start() != ESP_OK) {
            ESP_LOGW(TAG, "remote_config_start failed");
        }
        memory_diag_log("remote_config_after_start");
    } else {
        ESP_LOGE(TAG, "SPIFFS not mounted -- web config and packet forwarder unavailable");
    }

    /* ---- Phase 5: LoRa ---- */
    if (!spiffs_ok) {
        ESP_LOGW(TAG, "Skipping packet forwarder: no config filesystem");
    } else {
        if (sx1302_selftest() != ESP_OK) {
            ESP_LOGW(TAG, "SX1302 self-test failed; skipping LoRa uplink");
        } else {
            uplink_driver_t drv = uplink_driver_get();
            ESP_LOGI(TAG, "phase5: uplink driver = %s", uplink_driver_str(drv));
            if (drv == UPLINK_STATION) {
                /* BasicStation station：跑在 16KB 独立栈任务上（内部等 uplink → aio_loop）。 */
                if (xTaskCreatePinnedToCore(basicstation_run_task, "bs_station", 16384,
                                            NULL, 5, NULL, tskNO_AFFINITY) != pdPASS) {
                    ESP_LOGE(TAG, "failed to spawn BasicStation station task");
                }
            } else {
                /* UDP packet forwarder（默认/生产）：等 uplink 再起。 */
                ESP_LOGI(TAG, "SX1302 self-test OK -- waiting for uplink before packet forwarder");
                int waited = 0;
                while (!net_route_mgr_has_uplink()) {
                    if (waited >= NET_WAIT_TIMEOUT_S) {
                        ESP_LOGE(TAG, "no uplink within %d s; restarting", NET_WAIT_TIMEOUT_S);
                        esp_restart();
                    }
                    vTaskDelay(pdMS_TO_TICKS(1000));
                    waited++;
                }
                ESP_LOGI(TAG, "uplink ready after %d s -- starting packet forwarder", waited);
                /* Start the MQTT bridge before pkt_fwd. The bridge installs the
                 * weak hook that overrides pkt_fwd's UDP target when enabled; it
                 * MUST be live before lora_pkt_fwd_main() runs
                 * parse_gateway_configuration(). When config.enabled is false the
                 * start call is cheap and the hook is a no-op. */
                if (mqtt_bridge_start() != ESP_OK) {
                    ESP_LOGW(TAG, "mqtt_bridge_start failed; pkt_fwd will talk to configured LNS directly");
                }
                memory_diag_log("mqtt_bridge_after_start");
                memory_diag_log("pkt_fwd_before_start");
                if (pkt_fwd_start() != ESP_OK) {
                    ESP_LOGE(TAG, "pkt_fwd_start failed");
                    memory_diag_log("pkt_fwd_start_failed");
                } else {
                    memory_diag_log("pkt_fwd_start_ok");
                    if (xTaskCreatePinnedToCore(net_watchdog_task, "net_wdt", 4096, NULL, 4, NULL, tskNO_AFFINITY) != pdPASS) {
                        ESP_LOGE(TAG, "failed to spawn net watchdog task");
                    }
                }
            }
        }
    }

    ESP_LOGI(TAG, "Bring-up complete. Web config: http://192.168.4.1");
}
