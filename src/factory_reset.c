#include "factory_reset.h"

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdbool.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_spiffs.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "parson.h"

#include "status_led.h"
#include "wifi_desired.h"

static const char *TAG = "factory_reset";

#define FACTORY_BTN_GPIO           48
#define FACTORY_BTN_ACTIVE_LEVEL    0      /* 低电平有效 */
#define BTN_AP_MS                2000      /* >=2s 松手 -> 打开 Wi-Fi 射频 */
#define BTN_FACTORY_MS           5000      /* >=5s     -> 恢复出厂 */
#define FACTORY_DEBOUNCE_MS        30
#define FACTORY_TASK_STACK       8192   /* 恢复路径含 SPIFFS fwrite + NVS + 日志，较吃栈，留足余量 */

/* ---- 嵌入的出厂默认配置（board_build.embed_files，符号基于文件名）---- */
extern const uint8_t global_conf_start[]     asm("_binary_global_conf_json_start");
extern const uint8_t global_conf_end[]       asm("_binary_global_conf_json_end");
extern const uint8_t wifi_ap_start[]         asm("_binary_wifi_ap_json_start");
extern const uint8_t wifi_ap_end[]           asm("_binary_wifi_ap_json_end");
extern const uint8_t eth_config_start[]      asm("_binary_eth_config_json_start");
extern const uint8_t eth_config_end[]        asm("_binary_eth_config_json_end");
extern const uint8_t cellular_config_start[] asm("_binary_cellular_config_json_start");
extern const uint8_t cellular_config_end[]   asm("_binary_cellular_config_json_end");
extern const uint8_t mqtt_bridge_start[]     asm("_binary_mqtt_bridge_config_json_start");
extern const uint8_t mqtt_bridge_end[]       asm("_binary_mqtt_bridge_config_json_end");
extern const uint8_t remote_cfg_def_start[]  asm("_binary_remote_config_json_start");
extern const uint8_t remote_cfg_def_end[]    asm("_binary_remote_config_json_end");
extern const uint8_t ntp_config_start[]      asm("_binary_ntp_config_json_start");
extern const uint8_t ntp_config_end[]        asm("_binary_ntp_config_json_end");
extern const uint8_t wireguard_cfg_start[]   asm("_binary_wireguard_config_json_start");
extern const uint8_t wireguard_cfg_end[]     asm("_binary_wireguard_config_json_end");

typedef struct {
    const char    *path;
    const uint8_t *start;
    const uint8_t *end;
} embedded_cfg_t;

/* 新增配置文件时同步改这张表、platformio.ini embed_files、
 * src/CMakeLists.txt EMBED_FILES、scripts/embed_defaults_copy.py。 */
static const embedded_cfg_t k_cfgs[] = {
    { "/spiffs/global_conf.json",        global_conf_start,     global_conf_end     },
    { "/spiffs/wifi_ap.json",            wifi_ap_start,         wifi_ap_end         },
    { "/spiffs/eth_config.json",         eth_config_start,      eth_config_end      },
    { "/spiffs/cellular_config.json",    cellular_config_start, cellular_config_end },
    { "/spiffs/mqtt_bridge_config.json", mqtt_bridge_start,     mqtt_bridge_end     },
    { "/spiffs/remote_config.json",      remote_cfg_def_start,  remote_cfg_def_end  },
    { "/spiffs/ntp_config.json",         ntp_config_start,      ntp_config_end      },
    { "/spiffs/wireguard_config.json",   wireguard_cfg_start,   wireguard_cfg_end   },
};

static TaskHandle_t s_worker;

/* ---- 恢复动作 ---- */

#define GLOBAL_CONF_PATH   "/spiffs/global_conf.json"
#define GW_ID_BUF_LEN      24   /* 16 hex + NUL，留余量 */

/* 从当前 SPIFFS 的 global_conf 读取 gateway_ID；成功返回 true 并写入 out（小写不强制）。 */
static bool load_current_gateway_id(char *out, size_t out_sz)
{
    if (!out || out_sz < 2) return false;
    out[0] = '\0';

    JSON_Value *root = json_parse_file_with_comments(GLOBAL_CONF_PATH);
    if (!root) return false;

    JSON_Object *o  = json_value_get_object(root);
    JSON_Object *gw = o ? json_object_get_object(o, "gateway_conf") : NULL;
    const char *gid = gw ? json_object_get_string(gw, "gateway_ID") : NULL;
    bool ok = false;
    if (gid && gid[0] != '\0') {
        strncpy(out, gid, out_sz - 1);
        out[out_sz - 1] = '\0';
        ok = true;
    }
    json_value_free(root);
    return ok;
}

/* 将 gateway_ID 写回已落盘的 global_conf.json（其它字段保持不动）。 */
static bool patch_gateway_id(const char *gid)
{
    if (!gid || gid[0] == '\0') return false;

    JSON_Value *root = json_parse_file_with_comments(GLOBAL_CONF_PATH);
    if (!root) {
        ESP_LOGE(TAG, "patch gw: parse %s failed", GLOBAL_CONF_PATH);
        return false;
    }
    JSON_Object *o  = json_value_get_object(root);
    JSON_Object *gw = o ? json_object_get_object(o, "gateway_conf") : NULL;
    if (!gw) {
        json_value_free(root);
        ESP_LOGE(TAG, "patch gw: missing gateway_conf");
        return false;
    }
    if (json_object_set_string(gw, "gateway_ID", gid) != JSONSuccess) {
        json_value_free(root);
        ESP_LOGE(TAG, "patch gw: set_string failed");
        return false;
    }
    JSON_Status st = json_serialize_to_file(root, GLOBAL_CONF_PATH);
    json_value_free(root);
    if (st != JSONSuccess) {
        ESP_LOGE(TAG, "patch gw: write %s failed", GLOBAL_CONF_PATH);
        return false;
    }
    return true;
}

static void write_embedded_file(const embedded_cfg_t *c)
{
    size_t len = (size_t)(c->end - c->start);
    FILE *f = fopen(c->path, "wb");
    if (!f) {
        ESP_LOGE(TAG, "open %s failed", c->path);
        return;
    }
    size_t wr = fwrite(c->start, 1, len, f);
    fclose(f);
    if (wr != len) {
        ESP_LOGE(TAG, "write %s: %u/%u", c->path, (unsigned)wr, (unsigned)len);
    } else {
        ESP_LOGI(TAG, "restored %s (%u bytes)", c->path, (unsigned)len);
    }
}

static void restore_config_files(void)
{
    if (!esp_spiffs_mounted("storage")) {
        ESP_LOGW(TAG, "SPIFFS not mounted; skip config file restore");
        return;
    }

    /* 恢复 global_conf 前先记下当前 GatewayID，避免产线烧号被出厂默认覆盖。 */
    char saved_gw[GW_ID_BUF_LEN];
    bool have_gw = load_current_gateway_id(saved_gw, sizeof(saved_gw));
    if (have_gw) {
        ESP_LOGI(TAG, "preserving gateway_ID across factory reset");
    } else {
        ESP_LOGW(TAG, "no current gateway_ID; embed default will apply");
    }

    for (size_t i = 0; i < sizeof(k_cfgs) / sizeof(k_cfgs[0]); i++) {
        if (strcmp(k_cfgs[i].path, "/spiffs/wifi_ap.json") == 0) {
            size_t n = (size_t)(k_cfgs[i].end - k_cfgs[i].start);
            if (wifi_desired_replace_store(k_cfgs[i].start, n) != ESP_OK) {
                ESP_LOGE(TAG, "replace Wi-Fi 期望态 failed");
            }
            continue;
        }
        write_embedded_file(&k_cfgs[i]);
    }

    if (have_gw) {
        if (patch_gateway_id(saved_gw)) {
            ESP_LOGI(TAG, "gateway_ID restored after factory reset");
        } else {
            ESP_LOGE(TAG, "failed to re-apply gateway_ID after restore");
        }
    }
}

static void erase_auth_nvs(void)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open("auth", NVS_READWRITE, &h);
    if (e == ESP_ERR_NVS_NOT_FOUND) { ESP_LOGI(TAG, "auth ns absent; already default"); return; }
    if (e != ESP_OK) { ESP_LOGE(TAG, "nvs_open auth: %s", esp_err_to_name(e)); return; }
    e = nvs_erase_all(h);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    if (e != ESP_OK) ESP_LOGE(TAG, "erase auth: %s", esp_err_to_name(e));
    else             ESP_LOGI(TAG, "auth NVS erased; password -> default");
}

static void factory_reset_perform(void)
{
    ESP_LOGW(TAG, "FACTORY RESET triggered (held >= %d ms)", BTN_FACTORY_MS);
    status_led_solid(true);            /* 常亮确认 */
    restore_config_files();
    erase_auth_nvs();
    ESP_LOGW(TAG, "factory reset done; rebooting");
    status_led_blink(3, 100, 100);     /* 快闪 3 次 */
    esp_restart();                     /* 不返回 */
}

/* 长按 2~5s 松手：打开 Wi-Fi 射频并拉起 Soft-AP，不重启。 */
static void open_wifi_ap(void)
{
    ESP_LOGW(TAG, "button: enabling Wi-Fi radio (held >= %d ms)", BTN_AP_MS);
    status_led_solid(true);                 /* 短暂常亮确认接管 */
    wifi_desired_patch_t p;
    memset(&p, 0, sizeof(p));
    p.has_rf_enabled = true;
    p.rf_enabled = true;
    esp_err_t err = wifi_desired_set(&p);
    if (err == ESP_OK) {
        status_led_blink(2, 120, 120);      /* 快闪 2 次确认成功 */
    } else {
        ESP_LOGE(TAG, "open_wifi_ap: wifi_desired_set -> %s", esp_err_to_name(err));
        status_led_blink(5, 60, 60);        /* 快闪 5 次表示失败 */
    }
    status_led_heartbeat();                 /* 恢复心跳（不重启） */
}

/* ---- 长按检测：ISR + 阻塞 worker（零轮询）---- */

static inline bool btn_pressed(void)
{
    return gpio_get_level(FACTORY_BTN_GPIO) == FACTORY_BTN_ACTIVE_LEVEL;
}

static void IRAM_ATTR btn_isr(void *arg)
{
    BaseType_t hpw = pdFALSE;
    vTaskNotifyGiveFromISR((TaskHandle_t)arg, &hpw);
    if (hpw) portYIELD_FROM_ISR();
}

static void worker_task(void *arg)
{
    (void)arg;
    for (;;) {
        /* 等一个边沿；开机即按住时下面 btn_pressed() 直接成立，跳过等待。 */
        if (!btn_pressed()) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            vTaskDelay(pdMS_TO_TICKS(FACTORY_DEBOUNCE_MS));
            if (!btn_pressed()) continue;     /* 抖动/已释放 */
        }
        /* 已确认按下：分两档计时。 */
        int64_t t0 = esp_timer_get_time();
        bool ap_armed = false;                /* 是否已跨过 2s 档（灯已常亮） */
        for (;;) {
            int64_t held_ms = (esp_timer_get_time() - t0) / 1000;

            /* 到达恢复出厂档：直接执行（不返回）；灯反馈由 factory_reset_perform 负责。 */
            if (held_ms >= BTN_FACTORY_MS) {
                factory_reset_perform();      /* 不返回（重启） */
            }
            /* 首次跨过开射频档：常亮提示「松手即开 Wi-Fi 射频」。 */
            if (!ap_armed && held_ms >= BTN_AP_MS) {
                ap_armed = true;
                status_led_solid(true);
            }

            /* 计算到下一个档位边界的等待时长（有符号夹紧后再转，避免下溢）。 */
            int64_t target = ap_armed ? BTN_FACTORY_MS : BTN_AP_MS;
            int64_t rem64  = target - held_ms;
            if (rem64 <= 0) rem64 = 1;
            uint32_t remaining = (uint32_t)rem64;

            if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(remaining)) == 0) {
                /* 超时：到点重判，按住则继续推进，松开则结算。 */
                if (btn_pressed()) continue;
                /* 松开（超时窗口内已释放）：按已计时结算。 */
                if (ap_armed) { open_wifi_ap(); }
                break;
            }
            /* 来了边沿：去抖重读；松开则结算，仍按住则继续累计。 */
            vTaskDelay(pdMS_TO_TICKS(FACTORY_DEBOUNCE_MS));
            if (!btn_pressed()) {
                int64_t final_ms = (esp_timer_get_time() - t0) / 1000;
                if (final_ms >= BTN_AP_MS) open_wifi_ap();  /* 2~5s 松手 -> 开射频 */
                break;                                       /* <2s -> 无动作 */
            }
        }
    }
}

esp_err_t factory_reset_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << FACTORY_BTN_GPIO,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_ANYEDGE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) { ESP_LOGE(TAG, "gpio_config: %s", esp_err_to_name(err)); return err; }

    if (xTaskCreate(worker_task, "factory_btn", FACTORY_TASK_STACK, NULL, 5, &s_worker) != pdPASS) {
        ESP_LOGE(TAG, "create worker task failed");
        return ESP_ERR_NO_MEM;
    }

    err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {   /* 已安装则容忍 */
        ESP_LOGE(TAG, "install isr service: %s", esp_err_to_name(err));
        return err;
    }
    err = gpio_isr_handler_add(FACTORY_BTN_GPIO, btn_isr, s_worker);
    if (err != ESP_OK) { ESP_LOGE(TAG, "isr_handler_add: %s", esp_err_to_name(err)); return err; }

    ESP_LOGI(TAG, "button on GPIO%d: hold %d ms -> Wi-Fi radio on, %d ms -> factory reset",
             FACTORY_BTN_GPIO, BTN_AP_MS, BTN_FACTORY_MS);
    return ESP_OK;
}
