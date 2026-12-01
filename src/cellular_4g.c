#include "cellular_4g.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "esp_log.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "esp_netif_ppp.h"
#include "esp_modem_api.h"
#include "esp_modem_config.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "sdkconfig.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"

#include "parson.h"
#include "net_route_mgr.h"
#include "wifi_ap.h"

static const char *TAG = "cell4g";

#define CELL_GOT_IP_BIT     BIT0
#define CELL_LOST_IP_BIT    BIT1
#define CELL_STOP_BIT       BIT2
#define CELL_TASK_EXITED    BIT3

/* 模组上电 / autobaud 默认。运行波特率是 CONFIG_CELLULAR_UART_BAUDRATE。 */
#define CELL_UART_PORT              UART_NUM_1
#define CELL_UART_BOOT_BAUDRATE     115200
#define CELL_IFC_HW                 2  /* AT+IFC：2 = RTS/CTS 硬件流控 */

/* A7670G 在 UART 上搜网常要几十秒；USB RNDIS 会等附着，本路径以前立刻 ATD*99#
 * 并在失败后 RESET，把搜网打断。等 EPS 附着后再拨号，超时则不复位、不拨号。 */
#define CELL_EPS_WAIT_MS    90000
#define CELL_EPS_POLL_MS    2000

static struct {
    cell_config_t       config;
    cell_status_t       status;
    SemaphoreHandle_t   status_mtx;
    EventGroupHandle_t  events;
    esp_netif_t        *ppp_netif;
    esp_modem_dce_t    *dce;
    TaskHandle_t        sup_task;
    bool                running;
    bool                stop_in_progress;
    esp_event_handler_instance_t got_ip_handler;
    esp_event_handler_instance_t lost_ip_handler;
    bool                cmux_active;   /* true if modem entered CMUX so AT is reachable while PPP runs */
    bool                hw_reset_pending; /* 下次 bringup 是否打硬件 RESET；搜网超时则为 false */
    int                 uart_baud;     /* 已向模组命令过的波特率；0 = 仍是上电默认 115200 */
} s = {0};

static StaticSemaphore_t s_lifecycle_mutex_storage;
static SemaphoreHandle_t s_lifecycle_mutex;
static StaticSemaphore_t s_netif_mutex_storage;
static SemaphoreHandle_t s_netif_mutex;
static portMUX_TYPE s_lifecycle_mutex_init_lock = portMUX_INITIALIZER_UNLOCKED;

static void ensure_lifecycle_mutex(void)
{
    portENTER_CRITICAL(&s_lifecycle_mutex_init_lock);
    if (s_lifecycle_mutex == NULL) {
        s_lifecycle_mutex =
            xSemaphoreCreateMutexStatic(&s_lifecycle_mutex_storage);
    }
    if (s_netif_mutex == NULL) {
        s_netif_mutex =
            xSemaphoreCreateMutexStatic(&s_netif_mutex_storage);
    }
    SemaphoreHandle_t lifecycle_mutex = s_lifecycle_mutex;
    SemaphoreHandle_t netif_mutex = s_netif_mutex;
    portEXIT_CRITICAL(&s_lifecycle_mutex_init_lock);
    configASSERT(lifecycle_mutex != NULL);
    configASSERT(netif_mutex != NULL);
}

static void lifecycle_lock(void)
{
    ensure_lifecycle_mutex();
    BaseType_t taken = xSemaphoreTake(s_lifecycle_mutex, portMAX_DELAY);
    configASSERT(taken == pdTRUE);
    (void)taken;
}

static void lifecycle_unlock(void)
{
    BaseType_t given = xSemaphoreGive(s_lifecycle_mutex);
    configASSERT(given == pdTRUE);
    (void)given;
}

/* 调用者必须持有 lifecycle mutex。supervisor 在完成全部资源清理后会
 * 自挂起；只有确认任务已经稳定挂起，才能删除句柄并放行下一生命周期。 */
static bool reap_exited_supervisor_locked(void)
{
    if (s.sup_task == NULL)
        return true;
    if (s.events == NULL ||
        !(xEventGroupGetBits(s.events) & CELL_TASK_EXITED) ||
        eTaskGetState(s.sup_task) != eSuspended)
        return false;

    TaskHandle_t exited_task = s.sup_task;
    vTaskDelete(exited_task);
    s.sup_task = NULL;
    return true;
}

static void netif_lock(void)
{
    ensure_lifecycle_mutex();
    BaseType_t taken = xSemaphoreTake(s_netif_mutex, portMAX_DELAY);
    configASSERT(taken == pdTRUE);
    (void)taken;
}

static void netif_unlock(void)
{
    BaseType_t given = xSemaphoreGive(s_netif_mutex);
    configASSERT(given == pdTRUE);
    (void)given;
}

/* --------------------------------------------------------------------------
 * Config load / save
 * -------------------------------------------------------------------------- */

static void config_defaults(cell_config_t *c)
{
    memset(c, 0, sizeof(*c));
    c->enabled  = false;
    strncpy(c->apn, CELL_APN_DEFAULT, sizeof(c->apn) - 1);
    c->priority = CELL_PRIORITY_BACKUP;
}

static void copy_str(char *dst, size_t dst_sz, const char *src)
{
    if (!src) { dst[0] = '\0'; return; }
    strncpy(dst, src, dst_sz - 1);
    dst[dst_sz - 1] = '\0';
}

esp_err_t cellular_config_load(cell_config_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    config_defaults(out);

    JSON_Value *root = json_parse_file(CELL_CONFIG_PATH);
    if (!root) {
        ESP_LOGW(TAG, "no %s; using defaults", CELL_CONFIG_PATH);
        return ESP_OK;
    }
    JSON_Object *o = json_value_get_object(root);
    JSON_Object *c = o ? json_object_get_object(o, "cellular") : NULL;
    if (!c) { json_value_free(root); return ESP_OK; }

    JSON_Value *v_enabled = json_object_get_value(c, "enabled");
    if (v_enabled && json_value_get_type(v_enabled) == JSONBoolean)
        out->enabled = json_object_get_boolean(c, "enabled");

    const char *s_;
    if ((s_ = json_object_get_string(c, "apn")))      copy_str(out->apn,      sizeof(out->apn),      s_);
    if ((s_ = json_object_get_string(c, "username"))) copy_str(out->username, sizeof(out->username), s_);
    if ((s_ = json_object_get_string(c, "password"))) copy_str(out->password, sizeof(out->password), s_);
    if ((s_ = json_object_get_string(c, "pin")))      copy_str(out->pin,      sizeof(out->pin),      s_);

    const char *prio = json_object_get_string(c, "priority");
    if (prio && (strcmp(prio, "primary") == 0 || strcmp(prio, "4g") == 0))
        out->priority = CELL_PRIORITY_PRIMARY;

    json_value_free(root);
    return ESP_OK;
}

esp_err_t cellular_config_save(const cell_config_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;

    JSON_Value  *root = json_value_init_object();
    JSON_Object *o    = json_value_get_object(root);
    json_object_set_value(o, "cellular", json_value_init_object());
    JSON_Object *c    = json_object_get_object(o, "cellular");

    json_object_set_boolean(c, "enabled",  cfg->enabled);
    json_object_set_string (c, "apn",      cfg->apn);
    json_object_set_string (c, "username", cfg->username);
    json_object_set_string (c, "password", cfg->password);
    json_object_set_string (c, "pin",      cfg->pin);
    json_object_set_string (c, "priority", cfg->priority == CELL_PRIORITY_PRIMARY ? "primary" : "backup");

    JSON_Status st = json_serialize_to_file(root, CELL_CONFIG_PATH);
    json_value_free(root);
    return (st == JSONSuccess) ? ESP_OK : ESP_FAIL;
}

/* --------------------------------------------------------------------------
 * Status helpers
 * -------------------------------------------------------------------------- */

int cellular_csq_to_bars(int csq)
{
    if (csq < 0 || csq == 99) return 0;
    if (csq < 10) return 1;
    if (csq < 15) return 2;
    if (csq < 20) return 3;
    return 4;
}

static int csq_to_dbm(int csq)
{
    if (csq < 0 || csq == 99) return 0;
    return -113 + 2 * csq;
}

static void status_lock(void)   { if (s.status_mtx) xSemaphoreTake(s.status_mtx, portMAX_DELAY); }
static void status_unlock(void) { if (s.status_mtx) xSemaphoreGive(s.status_mtx); }

esp_err_t cellular_4g_get_status(cell_status_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    if (!s.status_mtx) { memset(out, 0, sizeof(*out)); return ESP_OK; }
    status_lock();
    memcpy(out, &s.status, sizeof(*out));
    status_unlock();
    return ESP_OK;
}

bool cellular_4g_is_connected(void)
{
    bool v = false;
    if (s.status_mtx) { status_lock(); v = s.status.ppp_connected; status_unlock(); }
    return v;
}

esp_netif_t *cellular_4g_get_netif(void)
{
    netif_lock();
    esp_netif_t *ppp_netif = s.ppp_netif;
    netif_unlock();
    return ppp_netif;
}

/* --------------------------------------------------------------------------
 * Reset sequence (RESET pulse only; PWRKEY is wired for auto power-on)
 * -------------------------------------------------------------------------- */

static void reset_modem(void)
{
    /* Configure RESET as push-pull output, idle HIGH (released). */
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << CONFIG_CELLULAR_RESET_GPIO),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    gpio_set_level(CONFIG_CELLULAR_RESET_GPIO, 1);
    vTaskDelay(pdMS_TO_TICKS(100));

    /* A7670/A76xx RESET: hold low ~2.5 s then release; boot completes in ~10 s. */
    ESP_LOGI(TAG, "RESET pulse on GPIO %d (hold 2.5s)", CONFIG_CELLULAR_RESET_GPIO);
    gpio_set_level(CONFIG_CELLULAR_RESET_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(2500));
    gpio_set_level(CONFIG_CELLULAR_RESET_GPIO, 1);

    /* Give the modem time to boot AT interface before any sync(). */
    vTaskDelay(pdMS_TO_TICKS(10000));
}

/* --------------------------------------------------------------------------
 * PPP event handler -> status update + route reevaluation
 * -------------------------------------------------------------------------- */

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base != IP_EVENT || data == NULL) return;

    ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
    netif_lock();
    if (ev->esp_netif == NULL || ev->esp_netif != s.ppp_netif) {
        ESP_LOGW(TAG, "忽略非当前 PPP 实例的 IP 事件：%ld", (long)id);
        netif_unlock();
        return;
    }

    if (id == IP_EVENT_PPP_GOT_IP) {
        status_lock();
        s.status.ppp_connected = true;
        memcpy(&s.status.ip_info, &ev->ip_info, sizeof(s.status.ip_info));
        status_unlock();
        ESP_LOGI(TAG, "PPP got IP: " IPSTR, IP2STR(&ev->ip_info.ip));
        xEventGroupSetBits(s.events, CELL_GOT_IP_BIT);
        /* Register our ppp_netif with the route mgr; main.c could not do this
         * earlier because the netif is created inside the supervisor task. */
        net_route_mgr_set_ppp_netif(ev->esp_netif);
    } else if (id == IP_EVENT_PPP_LOST_IP) {
        status_lock();
        s.status.ppp_connected = false;
        memset(&s.status.ip_info, 0, sizeof(s.status.ip_info));
        status_unlock();
        ESP_LOGW(TAG, "PPP lost IP");
        xEventGroupSetBits(s.events, CELL_LOST_IP_BIT);
        net_route_mgr_reevaluate();
    }
    netif_unlock();
}

static esp_err_t register_ip_handlers(void)
{
    /* 两个 handler 与模块同生命周期，永久保留且各自最多注册一次。
     * 停机安全由活动 ppp_netif 过滤保证，避免触发 ESP-IDF deferred
     * unregister 在低内存失败后无法恢复的节点状态。 */
    esp_err_t err;
    if (s.got_ip_handler == NULL) {
        err = esp_event_handler_instance_register(
            IP_EVENT, IP_EVENT_PPP_GOT_IP, on_ip_event, NULL,
            &s.got_ip_handler);
        if (err != ESP_OK)
            return err;
    }

    if (s.lost_ip_handler == NULL) {
        err = esp_event_handler_instance_register(
            IP_EVENT, IP_EVENT_PPP_LOST_IP, on_ip_event, NULL,
            &s.lost_ip_handler);
        if (err != ESP_OK)
            return err;
    }

    return ESP_OK;
}

/* --------------------------------------------------------------------------
 * Collect modem identity / signal in command mode
 * -------------------------------------------------------------------------- */

static cell_reg_state_t parse_3gpp_reg(const char *line, const char *tag)
{
    /* "+CREG: <n>,<stat>[,...]" / "+CEREG: <n>,<stat>[,...]"
     * stat: 0=not, 1=home, 2=searching, 3=denied, 5=roaming */
    const char *p = strstr(line, tag);
    if (!p) return CELL_REG_UNKNOWN;
    p = strchr(p, ':');
    if (!p) return CELL_REG_UNKNOWN;
    p++;
    while (*p == ' ') p++;
    const char *comma = strchr(p, ',');
    int stat = atoi(comma ? comma + 1 : p);
    switch (stat) {
        case 0: return CELL_REG_NOT_REGISTERED;
        case 1: return CELL_REG_HOME;
        case 2: return CELL_REG_SEARCHING;
        case 3: return CELL_REG_DENIED;
        case 5: return CELL_REG_ROAMING;
        default: return CELL_REG_UNKNOWN;
    }
}

static bool reg_is_attached(cell_reg_state_t reg)
{
    return reg == CELL_REG_HOME || reg == CELL_REG_ROAMING;
}

static const char *reg_state_log(cell_reg_state_t reg)
{
    switch (reg) {
        case CELL_REG_NOT_REGISTERED: return "not_registered";
        case CELL_REG_SEARCHING:      return "searching";
        case CELL_REG_DENIED:         return "denied";
        case CELL_REG_HOME:           return "home";
        case CELL_REG_ROAMING:        return "roaming";
        default:                      return "unknown";
    }
}

static bool stop_requested(void)
{
    if (!s.running) return true;
    if (!s.events) return false;
    return (xEventGroupGetBits(s.events) & CELL_STOP_BIT) != 0;
}

static void parse_ccid(const char *raw, char *out, size_t out_sz)
{
    /* Response can be "+CCID: 8986..." or "+ICCID: 8986..." or just digits. */
    const char *p = strchr(raw, ':');
    p = p ? p + 1 : raw;
    while (*p == ' ' || *p == '"') p++;
    size_t n = 0;
    while (*p && (*p >= '0' && *p <= '9') && n < out_sz - 1) {
        out[n++] = *p++;
    }
    out[n] = '\0';
}

/* AT command wrapper for all raw AT calls. The command/reply trace is logged at
 * DEBUG level (silent at the default INFO level); raise the "cell4g" log level to
 * see the full UART exchange. Failures still surface at WARN. */
static esp_err_t cell_at_log(const char *cmd, char *out, int timeout_ms)
{
    ESP_LOGD(TAG, "AT >> %s", cmd);
    if (out) out[0] = '\0';
    esp_err_t err = esp_modem_at(s.dce, cmd, out, timeout_ms);
    if (err == ESP_OK) {
        ESP_LOGD(TAG, "AT << %s", (out && out[0]) ? out : "OK");
    } else {
        ESP_LOGW(TAG, "AT << error: %s", esp_err_to_name(err));
    }
    return err;
}

/* LTE 看 CEREG；CREG 是电路域，A7670G 上常会一直停在 searching。 */
static cell_reg_state_t query_eps_reg(void)
{
    char buf[128];

    buf[0] = '\0';
    if (cell_at_log("AT+CEREG?", buf, 3000) == ESP_OK && buf[0]) {
        cell_reg_state_t reg = parse_3gpp_reg(buf, "+CEREG:");
        if (reg != CELL_REG_UNKNOWN) return reg;
    }
    buf[0] = '\0';
    if (cell_at_log("AT+CREG?", buf, 3000) == ESP_OK && buf[0])
        return parse_3gpp_reg(buf, "+CREG:");
    return CELL_REG_UNKNOWN;
}

static void poll_network_status(void)
{
    int rssi = 99, ber = 0;

    if (esp_modem_get_signal_quality(s.dce, &rssi, &ber) == ESP_OK) {
        status_lock();
        s.status.csq_raw  = rssi;
        s.status.rssi_dbm = csq_to_dbm(rssi);
        s.status.ber      = ber;
        status_unlock();
    }

    cell_reg_state_t reg = query_eps_reg();
    if (reg != CELL_REG_UNKNOWN) {
        status_lock();
        s.status.reg_state = reg;
        status_unlock();
    }
}

static esp_err_t wait_for_eps_registration(void)
{
    int64_t deadline = esp_timer_get_time() + (int64_t)CELL_EPS_WAIT_MS * 1000;
    ESP_LOGI(TAG, "waiting for EPS registration (CEREG), timeout %d ms",
             CELL_EPS_WAIT_MS);

    while (!stop_requested()) {
        poll_network_status();

        cell_reg_state_t reg;
        int csq;
        status_lock();
        reg = s.status.reg_state;
        csq = s.status.csq_raw;
        status_unlock();

        ESP_LOGI(TAG, "EPS wait: %s csq=%d", reg_state_log(reg), csq);

        if (reg_is_attached(reg)) {
            ESP_LOGI(TAG, "EPS registered (%s, csq=%d)", reg_state_log(reg), csq);
            return ESP_OK;
        }
        if (reg == CELL_REG_DENIED) {
            ESP_LOGE(TAG, "EPS registration denied");
            s.hw_reset_pending = true;
            return ESP_FAIL;
        }
        if (esp_timer_get_time() >= deadline) {
            ESP_LOGW(TAG, "EPS not registered after %d ms (%s, csq=%d); "
                     "retry without RESET",
                     CELL_EPS_WAIT_MS, reg_state_log(reg), csq);
            s.hw_reset_pending = false;
            return ESP_ERR_TIMEOUT;
        }

        EventBits_t bits = xEventGroupWaitBits(
            s.events, CELL_STOP_BIT, pdFALSE, pdFALSE,
            pdMS_TO_TICKS(CELL_EPS_POLL_MS));
        if (bits & CELL_STOP_BIT) return ESP_ERR_INVALID_STATE;
    }
    return ESP_ERR_INVALID_STATE;
}

static void collect_modem_info(bool query_operator)
{
    char buf[128];
    int act = -1;

    /* IMEI */
    char imei[24] = {0};
    ESP_LOGD(TAG, "AT >> get IMEI (AT+CGSN)");
    if (esp_modem_get_imei(s.dce, imei) == ESP_OK) {
        ESP_LOGD(TAG, "AT << IMEI=%s", imei);
        status_lock();
        copy_str(s.status.imei, sizeof(s.status.imei), imei);
        status_unlock();
    } else {
        ESP_LOGW(TAG, "AT << get IMEI failed");
    }

    /* COPS 在未附着时可能堵到 75s，搜网等待期间不要查。 */
    if (query_operator) {
        char opname[40] = {0};
        ESP_LOGD(TAG, "AT >> get operator (AT+COPS?)");
        if (esp_modem_get_operator_name(s.dce, opname, &act) == ESP_OK) {
            ESP_LOGD(TAG, "AT << operator=%s act=%d", opname, act);
            status_lock();
            copy_str(s.status.operator_name, sizeof(s.status.operator_name), opname);
            s.status.access_tech = (cell_access_tech_t)act;
            status_unlock();
        } else {
            ESP_LOGW(TAG, "AT << get operator failed");
            status_lock();
            s.status.access_tech = CELL_ACT_UNKNOWN;
            status_unlock();
        }
    } else if (s.status.operator_name[0] == '\0') {
        status_lock();
        s.status.access_tech = CELL_ACT_UNKNOWN;
        status_unlock();
    }

    /* ICCID via raw AT -- the command name is vendor-specific:
     *   SIMCom A76xx (A7670C/A7600...) : AT+CICCID  -> "+ICCID: 8986..."
     *   SIMCom SIM800 / 3GPP           : AT+CCID    -> bare digits
     *   3GPP standard                  : AT+ICCID
     * Try each in turn until one succeeds; parse_ccid handles all formats. */
    static const char *const ccid_cmds[] = { "AT+CICCID", "AT+CCID", "AT+ICCID" };
    esp_err_t ccid_err = ESP_FAIL;
    for (size_t i = 0; i < sizeof(ccid_cmds) / sizeof(ccid_cmds[0]); i++) {
        buf[0] = '\0';
        ccid_err = cell_at_log(ccid_cmds[i], buf, 3000);
        if (ccid_err == ESP_OK && buf[0]) break;
    }
    if (ccid_err == ESP_OK && buf[0]) {
        char iccid[24] = {0};
        parse_ccid(buf, iccid, sizeof(iccid));
        status_lock();
        copy_str(s.status.iccid, sizeof(s.status.iccid), iccid);
        status_unlock();
    }

    /* 信号 + EPS/CS 注册（优先 CEREG） */
    poll_network_status();
}

/* --------------------------------------------------------------------------
 * UART 硬件流控与运行波特率爬升（ADR-0002）
 * -------------------------------------------------------------------------- */

#ifndef UART_HW_FIFO_LEN
#define UART_HW_FIFO_LEN(uart_nr) UART_FIFO_LEN
#endif

/* 只补挂 MCU RTS/CTS，不开启 CTS 发送门控，避免 AT+IFC=2,2 发出前 TX 被卡住。
 * 挂脚前先通过 uart_set_rts(1) 将 MCU RTS 置为低电平（有效，允许模组发送）：
 * ESP32 在 UART_HW_FLOWCTRL_DISABLE 下默认 sw_rts=0 会输出高电平（禁止发送），
 * A7670C-LNXV 收到 AT+IFC=2,2 后立即按 RTS 门控 TX，若此时 RTS 为高则连 OK 都发不出来。 */
static esp_err_t attach_uart_flow_pins(void)
{
    const int rts = CONFIG_CELLULAR_UART_RTS_GPIO;
    const int cts = CONFIG_CELLULAR_UART_CTS_GPIO;
    if (rts < 0 || cts < 0) {
        ESP_LOGE(TAG, "HW flow control requires MCU RTS/CTS GPIOs (got RTS=%d CTS=%d)",
                 rts, cts);
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = uart_set_rts(CELL_UART_PORT, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "uart_set_rts(1): %s", esp_err_to_name(err));
        return err;
    }

    /* 传 UART_PIN_NO_CHANGE 保持 TX/RX 原样，避免 uart_release_pin 瞬间关断 TX 输出。 */
    err = uart_set_pin(CELL_UART_PORT,
                       UART_PIN_NO_CHANGE,
                       UART_PIN_NO_CHANGE,
                       rts, cts);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "uart_set_pin(MCU RTS=%d, MCU CTS=%d): %s",
                 rts, cts, esp_err_to_name(err));
        return err;
    }
    /* ESP32 CTS 低电平才允许发送。不要上拉：A7670 模组 CTS 为推挽输出，
     * 上拉会在接线错误或模组未驱动时把 TX 门控死。 */
    return ESP_OK;
}

static esp_err_t enable_uart_hw_flow_control(void)
{
    esp_err_t err = uart_set_hw_flow_ctrl(CELL_UART_PORT, UART_HW_FLOWCTRL_CTS_RTS,
                                          UART_HW_FIFO_LEN(CELL_UART_PORT) - 8);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "uart_set_hw_flow_ctrl: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "HW FC on: MCU RTS GPIO%d=%d MCU CTS GPIO%d=%d (CTS 0=allow TX)",
             CONFIG_CELLULAR_UART_RTS_GPIO,
             gpio_get_level((gpio_num_t)CONFIG_CELLULAR_UART_RTS_GPIO),
             CONFIG_CELLULAR_UART_CTS_GPIO,
             gpio_get_level((gpio_num_t)CONFIG_CELLULAR_UART_CTS_GPIO));
    return ESP_OK;
}

static esp_err_t sync_at_baud(int tries, int delay_ms)
{
    for (int i = 0; i < tries; i++) {
        ESP_LOGD(TAG, "AT >> AT (sync, try %d)", i + 1);
        esp_err_t err = esp_modem_sync(s.dce);
        if (err == ESP_OK) {
            ESP_LOGD(TAG, "AT << OK (sync)");
            return ESP_OK;
        }
        ESP_LOGW(TAG, "AT << sync failed (try %d)", i + 1);
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }
    return ESP_FAIL;
}

static int cell_uart_expected_baud(void)
{
    return s.uart_baud > 0 ? s.uart_baud : CELL_UART_BOOT_BAUDRATE;
}

static esp_err_t sync_at_one_baud(int baud, int *current_baud)
{
    if (uart_set_baudrate(CELL_UART_PORT, baud) != ESP_OK)
        return ESP_FAIL;
    *current_baud = baud;
    ESP_LOGI(TAG, "AT sync at %d", baud);
    if (sync_at_baud(5, 200) != ESP_OK)
        return ESP_FAIL;
    s.uart_baud = baud;
    return ESP_OK;
}

/* 先试上次命令过的波特率；失败再试另一个。每次只短重试，避免 115200 空等 20s。 */
static esp_err_t sync_modem_boot_uart(int *current_baud)
{
    int first = cell_uart_expected_baud();
    int second = (first == CELL_UART_BOOT_BAUDRATE)
                 ? CONFIG_CELLULAR_UART_BAUDRATE
                 : CELL_UART_BOOT_BAUDRATE;

    if (sync_at_one_baud(first, current_baud) == ESP_OK)
        return ESP_OK;
    if (second == first || second <= 0)
        return ESP_FAIL;
    ESP_LOGW(TAG, "AT sync at %d failed; trying %d", first, second);
    return sync_at_one_baud(second, current_baud);
}

static esp_err_t climb_uart_hw_flow_and_baud(int current_baud)
{
    esp_err_t err;

    if (current_baud != CONFIG_CELLULAR_UART_BAUDRATE) {
        /* A7670 发完 AT+IPR 立刻切速；在旧波特率上等 OK 会把 921600 的
         * 边沿当成 Rx Break。命令写出后马上改 ESP 波特率。切速期间保持纯二线，
         * 不碰 RTS/CTS。 */
        char ipr_cmd[24];
        int n = snprintf(ipr_cmd, sizeof(ipr_cmd), "AT+IPR=%d\r",
                         CONFIG_CELLULAR_UART_BAUDRATE);
        if (n < 0 || n >= (int)sizeof(ipr_cmd))
            return ESP_FAIL;
        ESP_LOGI(TAG, "AT+IPR=%d (switch ESP baud immediately; do not AT&W)",
                 CONFIG_CELLULAR_UART_BAUDRATE);
        /* 切速瞬间会 Rx Break。只压日志，不停 RX、不在 settle 后再 flush——
         * 否则会把模组在 921600 上返回的 OK 冲掉，同步全部失败。 */
        esp_log_level_set("uart_terminal", ESP_LOG_ERROR);
        if (uart_write_bytes(CELL_UART_PORT, ipr_cmd, (size_t)n) < 0) {
            esp_log_level_set("uart_terminal", ESP_LOG_WARN);
            ESP_LOGE(TAG, "uart_write_bytes(AT+IPR) failed");
            return ESP_FAIL;
        }
        (void)uart_wait_tx_done(CELL_UART_PORT, pdMS_TO_TICKS(50));
        s.uart_baud = CONFIG_CELLULAR_UART_BAUDRATE;
        err = uart_set_baudrate(CELL_UART_PORT, CONFIG_CELLULAR_UART_BAUDRATE);
        if (err != ESP_OK) {
            esp_log_level_set("uart_terminal", ESP_LOG_WARN);
            ESP_LOGE(TAG, "uart_set_baudrate(%d): %s",
                     CONFIG_CELLULAR_UART_BAUDRATE, esp_err_to_name(err));
            return err;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
        esp_log_level_set("uart_terminal", ESP_LOG_WARN);
        if (sync_at_baud(8, 200) != ESP_OK) {
            ESP_LOGE(TAG, "AT sync after %d baud failed", CONFIG_CELLULAR_UART_BAUDRATE);
            return ESP_FAIL;
        }
        ESP_LOGI(TAG, "AT sync OK at %d", CONFIG_CELLULAR_UART_BAUDRATE);
    }

    /* 切速稳定后再挂 RTS/CTS（MCU RTS 已预置 LOW，CTS 门控暂不开）。
     * A7670 同名相连：MCU RTS→模组 RTS（输入），MCU CTS←模组 CTS（输出）。 */
    err = attach_uart_flow_pins();
    if (err != ESP_OK)
        return err;
    vTaskDelay(pdMS_TO_TICKS(10));

    ESP_LOGI(TAG, "AT+IFC=2,2 (HW flow control)");
    err = esp_modem_set_flow_control(s.dce, CELL_IFC_HW, CELL_IFC_HW);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "AT+IFC=2,2 failed: %s", esp_err_to_name(err));
        return err;
    }
    err = enable_uart_hw_flow_control();
    if (err != ESP_OK)
        return err;
    vTaskDelay(pdMS_TO_TICKS(20));
    if (sync_at_baud(5, 200) != ESP_OK) {
        ESP_LOGE(TAG, "AT sync after HW flow control failed");
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* --------------------------------------------------------------------------
 * Bring-up sequence: power -> esp_modem create -> SIM check -> data mode
 * -------------------------------------------------------------------------- */

static esp_err_t bringup_modem(void)
{
    if (s.hw_reset_pending) {
        reset_modem();
        s.hw_reset_pending = false;
        /* RESET 后波特率可能回到 115200，也可能因 IPR 已保存仍是 921600。 */
        s.uart_baud = 0;
    } else {
        ESP_LOGI(TAG, "skip HW RESET so ongoing network search is not aborted");
    }

    /* Silence the esp_modem raw UART Tx/Rx dump; the readable AT exchange is
     * already logged explicitly via the "AT >>" / "AT <<" lines below. Keep
     * these tags at WARN so genuine UART warnings/errors still surface. */
    esp_log_level_set("uart-tx", ESP_LOG_WARN);
    esp_log_level_set("uart-rx", ESP_LOG_WARN);

    esp_modem_dte_config_t dte_cfg = ESP_MODEM_DTE_DEFAULT_CONFIG();
    dte_cfg.uart_config.port_num      = CELL_UART_PORT;
    dte_cfg.uart_config.tx_io_num     = CONFIG_CELLULAR_UART_TX_GPIO;
    dte_cfg.uart_config.rx_io_num     = CONFIG_CELLULAR_UART_RX_GPIO;
    /* 先二线 115200 完成 AT 同步与切速；RTS/CTS 先接线、后开硬件门控。 */
    dte_cfg.uart_config.rts_io_num    = -1;
    dte_cfg.uart_config.cts_io_num    = -1;
    dte_cfg.uart_config.flow_control  = ESP_MODEM_FLOW_CONTROL_NONE;
    dte_cfg.uart_config.baud_rate     = cell_uart_expected_baud();
    dte_cfg.uart_config.rx_buffer_size = 4096;
    dte_cfg.uart_config.tx_buffer_size = 512;
    dte_cfg.uart_config.event_queue_size = 30;
    dte_cfg.dte_buffer_size = 512;
    dte_cfg.task_stack_size = 4096;
    dte_cfg.task_priority   = 5;

    esp_modem_dce_config_t dce_cfg = ESP_MODEM_DCE_DEFAULT_CONFIG(s.config.apn);

    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_PPP();
    esp_netif_t *ppp_netif = esp_netif_new(&netif_cfg);
    if (!ppp_netif) { ESP_LOGE(TAG, "esp_netif_new(PPP) failed"); return ESP_FAIL; }
    wifi_ap_apply_hostname(ppp_netif);

    esp_modem_dce_t *dce =
        esp_modem_new_dev(ESP_MODEM_DCE_SIM7600, &dte_cfg, &dce_cfg, ppp_netif);
    if (!dce) {
        ESP_LOGE(TAG, "esp_modem_new_dev failed");
        esp_netif_destroy(ppp_netif);
        return ESP_FAIL;
    }
    s.dce = dce;
    netif_lock();
    s.ppp_netif = ppp_netif;
    netif_unlock();

    /* 先 115200 二线同步；失败再试运行波特率。 */
    int current_baud = CELL_UART_BOOT_BAUDRATE;
    if (sync_modem_boot_uart(&current_baud) != ESP_OK) {
        status_lock(); s.status.modem_present = false; status_unlock();
        s.hw_reset_pending = true;
        return ESP_FAIL;
    }
    status_lock(); s.status.modem_present = true; status_unlock();

    if (climb_uart_hw_flow_and_baud(current_baud) != ESP_OK) {
        /* IFC/IPR 失败：不开硬件流控、不升波特率，只打 GPIO42 RESET 再试。 */
        s.hw_reset_pending = true;
        return ESP_FAIL;
    }

    /* USB RNDIS 主机通常会发 AT+CFUN=1；本路径以前依赖复位后的默认值。
     * 部分 A7670G 固件在 UART 上不会自动开射频，CSQ 会一直是 99。 */
    ESP_LOGI(TAG, "AT+CFUN=1 (full radio)");
    esp_err_t cfun_err = esp_modem_set_radio_state(s.dce, 1);
    if (cfun_err != ESP_OK) {
        ESP_LOGW(TAG, "AT+CFUN=1 failed: %s", esp_err_to_name(cfun_err));
    } else {
        vTaskDelay(pdMS_TO_TICKS(2000));
    }

    /* SIM check / PIN. The SIM subsystem initialises *after* the AT interface
     * comes up, so a freshly-booted modem answers AT+CPIN? with
     * "+CME ERROR: SIM busy" for the first ~1-2 s (read_pin returns ESP_FAIL).
     * Poll until the modem reports a definite PIN state instead of treating
     * the first transient busy as a missing card. */
    bool pin_ok = false;
    esp_err_t pin_err = ESP_FAIL;
    for (int i = 0; i < 15; i++) {
        ESP_LOGD(TAG, "AT >> read PIN status (AT+CPIN?, try %d)", i + 1);
        pin_err = esp_modem_read_pin(s.dce, &pin_ok);
        ESP_LOGD(TAG, "AT << pin_err=%s pin_ok=%d", esp_err_to_name(pin_err), pin_ok);
        if (pin_err == ESP_OK) {
            break;
        }
        ESP_LOGW(TAG, "AT << SIM not ready yet (try %d) -- retrying", i + 1);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (pin_err != ESP_OK) {
        status_lock(); s.status.sim_state = CELL_SIM_ERROR; status_unlock();
        ESP_LOGE(TAG, "SIM read failed after retries -- card may be absent");
        /* persistent read_pin failure: no card; mark and bail (no point dialing). */
        status_lock(); s.status.sim_state = CELL_SIM_ABSENT; status_unlock();
        return ESP_FAIL;
    }
    if (!pin_ok) {
        if (s.config.pin[0]) {
            ESP_LOGD(TAG, "AT >> set SIM PIN (AT+CPIN=****)");
            esp_err_t set_pin_err = esp_modem_set_pin(s.dce, s.config.pin);
            ESP_LOGD(TAG, "AT << set PIN: %s", esp_err_to_name(set_pin_err));
            if (set_pin_err != ESP_OK) {
                status_lock(); s.status.sim_state = CELL_SIM_PIN_REQUIRED; status_unlock();
                return ESP_FAIL;
            }
            vTaskDelay(pdMS_TO_TICKS(2000));
        } else {
            status_lock(); s.status.sim_state = CELL_SIM_PIN_REQUIRED; status_unlock();
            ESP_LOGE(TAG, "SIM requires PIN but none configured");
            return ESP_FAIL;
        }
    }
    status_lock(); s.status.sim_state = CELL_SIM_READY; status_unlock();

    /* 先采身份和信号，不要在搜网阶段打 COPS（超时可达 75s）。 */
    collect_modem_info(false);
    status_lock(); copy_str(s.status.apn_active, sizeof(s.status.apn_active), s.config.apn); status_unlock();

    esp_err_t wait_err = wait_for_eps_registration();
    if (wait_err != ESP_OK) {
        /* 未附着时进入 CMUX/PPP 会打断搜网（G 上表现为 2 分钟 CSQ 仍为 99）。 */
        return wait_err;
    }
    collect_modem_info(true);

    /* Try CMUX first: lets us keep PPP up while still issuing AT for periodic
     * signal/registration refresh. If the modem rejects CMUX, fall back to
     * plain DATA mode (UI signal bars will then be frozen at this snapshot). */
    s.cmux_active = false;

    /* From here the UART carries binary PPP/CMUX frames, not readable AT text.
     * Drop the Tx/Rx tags to WARN so the ASCII dump stops flooding the console. */
    esp_log_level_set("uart-tx", ESP_LOG_WARN);
    esp_log_level_set("uart-rx", ESP_LOG_WARN);

    ESP_LOGI(TAG, "entering CMUX mode (APN=%s)", s.config.apn);
    esp_err_t mode_err = esp_modem_set_mode(s.dce, ESP_MODEM_MODE_CMUX);
    if (mode_err == ESP_OK) {
        s.cmux_active = true;
    } else {
        ESP_LOGW(TAG, "CMUX not supported (%s); falling back to DATA mode", esp_err_to_name(mode_err));
        if (esp_modem_set_mode(s.dce, ESP_MODEM_MODE_DATA) != ESP_OK) {
            ESP_LOGE(TAG, "set_mode(DATA) failed");
            s.hw_reset_pending = true;
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

static void teardown_modem(bool clear_detection_status)
{
    /* 一进入 teardown 就把活动 netif 转移到局部所有权，并在同一把 mutex
     * 内撤销路由发布；旧事件只能看到 NULL，不能把即将销毁的句柄重新发布。 */
    esp_netif_t *ppp_netif = NULL;
    netif_lock();
    ppp_netif = s.ppp_netif;
    s.ppp_netif = NULL;
    net_route_mgr_set_ppp_netif(NULL);
    netif_unlock();

    if (s.dce) {
        ESP_LOGD(TAG, "AT >> switch to COMMAND mode (teardown)");
        esp_err_t cmd_err = esp_modem_set_mode(s.dce, ESP_MODEM_MODE_COMMAND);
        ESP_LOGD(TAG, "AT << set_mode(COMMAND): %s", esp_err_to_name(cmd_err));
        esp_modem_destroy(s.dce);
        s.dce = NULL;
    }
    if (ppp_netif)
        esp_netif_destroy(ppp_netif);
    status_lock();
    s.status.ppp_connected = false;
    if (clear_detection_status) {
        s.status.modem_present = false;
    }
    memset(&s.status.ip_info, 0, sizeof(s.status.ip_info));
    status_unlock();
}

/* --------------------------------------------------------------------------
 * Supervisor task: bring up, watch for disconnect, reconnect with backoff
 * -------------------------------------------------------------------------- */

static void supervisor_task(void *arg)
{
    int backoff_s = 5;
    while (s.running) {
        ESP_LOGI(TAG, "bringing up 4G link...");
        esp_err_t err = bringup_modem();
        if (err != ESP_OK) {
            /* 仅释放本轮连接资源。保留 AT 探测得到的模块/SIM 状态，
             * 避免未插 SIM 时在重试间隙被误报为未检测到模块。 */
            teardown_modem(false);
            ESP_LOGW(TAG, "bringup failed, retry in %d s", backoff_s);
            EventBits_t bits = xEventGroupWaitBits(s.events, CELL_STOP_BIT,
                                                  pdFALSE, pdFALSE, pdMS_TO_TICKS(backoff_s * 1000));
            if (bits & CELL_STOP_BIT) break;
            backoff_s = backoff_s < 60 ? backoff_s * 2 : 60;
            continue;
        }
        backoff_s = 5;

        /* Wait for either lost-ip or stop signal. In CMUX mode we also use
         * the timer to refresh signal/registration so the UI doesn't show a
         * stale snapshot from before PPP came up. */
        int refresh_ticks = 0;  /* counts 10s intervals */
        while (s.running) {
            EventBits_t bits = xEventGroupWaitBits(s.events,
                                                   CELL_LOST_IP_BIT | CELL_STOP_BIT,
                                                   pdTRUE, pdFALSE,
                                                   pdMS_TO_TICKS(10000));
            if (bits & CELL_STOP_BIT) goto out;
            if (bits & CELL_LOST_IP_BIT) {
                ESP_LOGW(TAG, "link down, will reconnect");
                s.hw_reset_pending = true;
                break;
            }
            /* Periodic refresh every 30 s — only safe when CMUX is active. */
            if (s.cmux_active && ++refresh_ticks >= 3) {
                refresh_ticks = 0;
                collect_modem_info(true);
            }
        }

        teardown_modem(false);
        /* small pause before retrying */
        EventBits_t bits = xEventGroupWaitBits(s.events, CELL_STOP_BIT,
                                               pdFALSE, pdFALSE, pdMS_TO_TICKS(2000));
        if (bits & CELL_STOP_BIT) break;
    }
out:
    teardown_modem(true);
    lifecycle_lock();
    if (s.events) xEventGroupSetBits(s.events, CELL_TASK_EXITED);
    lifecycle_unlock();
    /* 保留任务句柄并停在稳定状态，等待 deinit 或后续 init 在生命周期锁内
     * 回收。这样发布完成状态与放行下一代之间形成真正的 join。 */
    for (;;) {
        vTaskSuspend(NULL);
    }
}

/* --------------------------------------------------------------------------
 * Public init / deinit / wait
 * -------------------------------------------------------------------------- */

esp_err_t cellular_4g_init(void)
{
    lifecycle_lock();
    if (s.stop_in_progress) {
        ESP_LOGW(TAG, "4G supervisor 正在停止");
        lifecycle_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    if (s.running) {
        lifecycle_unlock();
        return ESP_OK;
    }
    (void)reap_exited_supervisor_locked();
    if (s.sup_task != NULL) {
        ESP_LOGW(TAG, "前一个 supervisor 仍在退出");
        lifecycle_unlock();
        return ESP_ERR_INVALID_STATE;
    }

    if (cellular_config_load(&s.config) != ESP_OK) {
        ESP_LOGE(TAG, "加载 4G 配置失败");
        lifecycle_unlock();
        return ESP_FAIL;
    }
    if (!s.config.enabled) {
        ESP_LOGI(TAG, "配置已禁用 4G，跳过启动");
        lifecycle_unlock();
        return ESP_OK;
    }

    /* Silence the esp_modem UART traffic dump (CONFIG_ESP_MODEM_ADD_DEBUG_LOGS).
     * At INFO these tags emit a readable ASCII dump of every AT command/response
     * byte, which duplicates the explicit "AT >>" / "AT <<" lines this module
     * logs itself. Keep them at WARN so the 4G AT exchange stays readable
     * without the raw UART byte stream flooding the console. */
    esp_log_level_set("uart-tx", ESP_LOG_WARN);
    esp_log_level_set("uart-rx", ESP_LOG_WARN);

    if (!s.status_mtx) s.status_mtx = xSemaphoreCreateMutex();
    if (!s.events)     s.events     = xEventGroupCreate();
    if (!s.status_mtx || !s.events) {
        lifecycle_unlock();
        return ESP_ERR_NO_MEM;
    }
    /* Clear any stale stop / exit bits from a previous lifecycle */
    xEventGroupClearBits(s.events, CELL_STOP_BIT | CELL_TASK_EXITED | CELL_LOST_IP_BIT | CELL_GOT_IP_BIT);

    esp_err_t handler_err = register_ip_handlers();
    if (handler_err != ESP_OK) {
        ESP_LOGE(TAG, "IP 事件处理器注册失败：%s",
                 esp_err_to_name(handler_err));
        lifecycle_unlock();
        return handler_err;
    }

    /* Push priority to route mgr so reboot honors stored config. */
    net_route_mgr_set_priority(s.config.priority == CELL_PRIORITY_PRIMARY ? NET_LINK_4G : NET_LINK_ETH);

    s.running = true;
    s.hw_reset_pending = true;
    BaseType_t ok = xTaskCreatePinnedToCore(supervisor_task, "cell_sup", 6144, NULL, 5, &s.sup_task, tskNO_AFFINITY);
    if (ok != pdPASS) {
        s.running = false;
        ESP_LOGE(TAG, "创建 4G supervisor 任务失败");
        lifecycle_unlock();
        return ESP_FAIL;
    }
    lifecycle_unlock();
    return ESP_OK;
}

esp_err_t cellular_4g_deinit(void)
{
    esp_err_t result = ESP_OK;
    lifecycle_lock();
    if (s.stop_in_progress) {
        ESP_LOGW(TAG, "4G supervisor 已在停止");
        lifecycle_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    if (!s.running && s.sup_task == NULL) {
        lifecycle_unlock();
        return ESP_OK;
    }
    s.stop_in_progress = true;
    s.running = false;
    if (s.events) xEventGroupSetBits(s.events, CELL_STOP_BIT);
    TaskHandle_t sup_task = s.sup_task;
    EventGroupHandle_t events = s.events;
    lifecycle_unlock();

    /* 等待 supervisor 完成 teardown 并进入稳定挂起态。stop_in_progress
     * 阻止下一 init 清除复用的完成位，也避免并发 deinit 双重回收句柄。 */
    if (sup_task != NULL && events != NULL) {
        const TickType_t wait_limit = pdMS_TO_TICKS(35000);
        TickType_t wait_started = xTaskGetTickCount();
        EventBits_t bits = xEventGroupWaitBits(events, CELL_TASK_EXITED,
                                               pdFALSE, pdFALSE, wait_limit);
        if (!(bits & CELL_TASK_EXITED)) {
            result = ESP_ERR_TIMEOUT;
        } else {
            while (eTaskGetState(sup_task) != eSuspended) {
                if ((xTaskGetTickCount() - wait_started) >= wait_limit) {
                    result = ESP_ERR_TIMEOUT;
                    break;
                }
                vTaskDelay(1);
            }
        }
    }

    lifecycle_lock();
    if (reap_exited_supervisor_locked()) {
        result = ESP_OK;
    } else {
        result = ESP_ERR_TIMEOUT;
    }
    s.stop_in_progress = false;
    lifecycle_unlock();

    if (result == ESP_ERR_TIMEOUT)
        ESP_LOGE(TAG, "supervisor 未在 35 秒内完成退出");
    return result;
}

esp_err_t cellular_4g_wait_for_ip(uint32_t timeout_ms)
{
    if (!s.events) return ESP_ERR_INVALID_STATE;
    EventBits_t bits = xEventGroupWaitBits(s.events, CELL_GOT_IP_BIT, pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms));
    return (bits & CELL_GOT_IP_BIT) ? ESP_OK : ESP_ERR_TIMEOUT;
}
