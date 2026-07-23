#include "fault_alarm.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "net_route_mgr.h"
#include "pkt_fwd.h"
#include "mqtt_bridge.h"
#include "uplink_driver.h"
#include "basicstation.h"

static const char *TAG = "fault_alarm";

#define FAULT_ALARM_GPIO         38      /* 报警灯引脚，高电平点亮 */
#define FAULT_ALARM_ACTIVE_HIGH   1
#define STARTUP_GRACE_S          60      /* 开机宽限：期内一律不报警 */
#define NET_FAULT_CONFIRM_S      60      /* 连续无 uplink 多久算网络异常 */
#define LORA_ACK_TIMEOUT_MS   30000      /* 直连模式多久没 ACK 算 LoRa 异常 */
#define STATION_TC_TIMEOUT_MS 30000      /* station 断 LNS 多久算 LoRa 异常；不区分 CUPS 引导/TC 重连，
                                            均算 LNS 未连。CUPS 慢引导(>开机宽限)会误报，可接受，连上自愈。 */
#define FAULT_ALARM_POLL_MS    1000      /* 轮询周期 */

bool fault_alarm_eval(const fault_inputs_t *in)
{
    /* 开机宽限：期内一律不报警，给系统就绪时间。注意 STARTUP_GRACE_S 与
     * NET_FAULT_CONFIRM_S 都=60 只是数值巧合——前者是开机起算的全局静默闸门，
     * 后者是运行期网络故障的持续去抖，二者正交。开机若持续无网，约 60s 后点灯
     * 属预期（宽限期满即按真实故障判定），非"宽限未生效"。
     * station 分支同理：STATION_TC_TIMEOUT_MS(30s) 完全被 STARTUP_GRACE_S(60s) 覆盖，
     * 宽限期内 station 分支不参与判定，实际判定时刻为宽限期满；若后人调小
     * STARTUP_GRACE_S 至 <30s，则 30s 超时语义会前移，需一并复核。 */
    if (in->uptime_s < STARTUP_GRACE_S) {
        return false;                                    /* 开机宽限期内不报警 */
    }

    bool net_fault = (in->no_uplink_streak_s >= NET_FAULT_CONFIRM_S);

    bool lora_fault;
    if (in->is_station) {
        /* BasicStation 分支：未启动 → 故障；已连 LNS → 健康；断开超时 → 故障。 */
        if (!in->station_running) {
            lora_fault = true;
        } else if (in->station_tc_connected) {
            lora_fault = false;
        } else {
            lora_fault = (in->station_tc_disc_ms > STATION_TC_TIMEOUT_MS);
        }
    } else {
        /* packet forwarder 分支（原逻辑不变）。 */
        if (!in->pkt_fwd_running) {
            lora_fault = true;                           /* ① 未运行（含自检失败）*/
        } else if (in->mqtt_active) {
            lora_fault = !in->mqtt_broker_connected;     /* ② MQTT 模式：看 broker */
        } else {
            lora_fault = (in->lora_ack_age_ms > LORA_ACK_TIMEOUT_MS); /* ③ 直连：看 ACK 新鲜度 */
        }
    }

    return net_fault || lora_fault;
}

static inline void alarm_drive(bool on)
{
    int level = FAULT_ALARM_ACTIVE_HIGH ? (on ? 1 : 0) : (on ? 0 : 1);
    gpio_set_level(FAULT_ALARM_GPIO, level);
}

static void fault_alarm_task(void *arg)
{
    (void)arg;
    uint32_t uptime_s = 0;
    uint32_t no_uplink_streak_s = 0;
    const bool is_station = (uplink_driver_get() == UPLINK_STATION);

    for (;;) {
        if (net_route_mgr_has_uplink()) {
            no_uplink_streak_s = 0;
        } else if (no_uplink_streak_s < UINT32_MAX) {
            no_uplink_streak_s++;
        }

        fault_inputs_t in = {
            .uptime_s           = uptime_s,
            .no_uplink_streak_s = no_uplink_streak_s,
            .is_station         = is_station,
        };
        if (is_station) {
            in.station_running      = basicstation_is_running();
            in.station_tc_connected = basicstation_tc_connected();
            in.station_tc_disc_ms   = basicstation_tc_disconnected_ms();
        } else {
            in.pkt_fwd_running = pkt_fwd_is_running();
            in.mqtt_active     = mqtt_bridge_is_active();
            if (in.pkt_fwd_running) {
                if (in.mqtt_active) {
                    mqtt_bridge_status_t st;
                    in.mqtt_broker_connected =
                        (mqtt_bridge_get_status(&st) == ESP_OK) && st.broker_connected;
                } else {
                    in.lora_ack_age_ms = pkt_fwd_last_ack_age_ms();
                }
            }
        }

        alarm_drive(fault_alarm_eval(&in));

        vTaskDelay(pdMS_TO_TICKS(FAULT_ALARM_POLL_MS));
        if (uptime_s < UINT32_MAX) uptime_s++;
    }
}

esp_err_t fault_alarm_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << FAULT_ALARM_GPIO,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) { ESP_LOGE(TAG, "gpio_config: %s", esp_err_to_name(err)); return err; }
    alarm_drive(false);                                  /* 初始熄灭 */

    if (xTaskCreate(fault_alarm_task, "fault_alarm", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "create fault_alarm task failed");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "fault alarm LED on GPIO%d (active high)", FAULT_ALARM_GPIO);
    return ESP_OK;
}
