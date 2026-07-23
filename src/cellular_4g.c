#include "cellular_4g.h"

#include <string.h>
#include <stdlib.h>

#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_ppp.h"
#include "esp_modem_api.h"
#include "esp_modem_config.h"
#include "driver/gpio.h"
#include "sdkconfig.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"

#include "parson.h"
#include "net_route_mgr.h"

static const char *TAG = "cell4g";

#define CELL_GOT_IP_BIT     BIT0
#define CELL_LOST_IP_BIT    BIT1
#define CELL_STOP_BIT       BIT2
#define CELL_TASK_EXITED    BIT3

static struct {
    cell_config_t       config;
    cell_status_t       status;
    SemaphoreHandle_t   status_mtx;
    EventGroupHandle_t  events;
    esp_netif_t        *ppp_netif;
    esp_modem_dce_t    *dce;
    TaskHandle_t        sup_task;
    bool                running;
    bool                cmux_active;   /* true if modem entered CMUX so AT is reachable while PPP runs */
} s = {0};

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

esp_netif_t *cellular_4g_get_netif(void) { return s.ppp_netif; }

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
    if (base != IP_EVENT) return;

    if (id == IP_EVENT_PPP_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        status_lock();
        s.status.ppp_connected = true;
        memcpy(&s.status.ip_info, &ev->ip_info, sizeof(s.status.ip_info));
        status_unlock();
        ESP_LOGI(TAG, "PPP got IP: " IPSTR, IP2STR(&ev->ip_info.ip));
        xEventGroupSetBits(s.events, CELL_GOT_IP_BIT);
        /* Register our ppp_netif with the route mgr; main.c could not do this
         * earlier because the netif is created inside the supervisor task. */
        net_route_mgr_set_ppp_netif(s.ppp_netif);
    } else if (id == IP_EVENT_PPP_LOST_IP) {
        status_lock();
        s.status.ppp_connected = false;
        memset(&s.status.ip_info, 0, sizeof(s.status.ip_info));
        status_unlock();
        ESP_LOGW(TAG, "PPP lost IP");
        xEventGroupSetBits(s.events, CELL_LOST_IP_BIT);
        net_route_mgr_reevaluate();
    }
}

/* --------------------------------------------------------------------------
 * Collect modem identity / signal in command mode
 * -------------------------------------------------------------------------- */

static cell_reg_state_t parse_creg(const char *line)
{
    /* "+CREG: <n>,<stat>[,...]" -> stat: 0=not, 1=home, 2=searching, 3=denied, 5=roaming */
    const char *p = strstr(line, "+CREG:");
    if (!p) return CELL_REG_UNKNOWN;
    p = strchr(p, ',');
    if (!p) return CELL_REG_UNKNOWN;
    int stat = atoi(p + 1);
    switch (stat) {
        case 0: return CELL_REG_NOT_REGISTERED;
        case 1: return CELL_REG_HOME;
        case 2: return CELL_REG_SEARCHING;
        case 3: return CELL_REG_DENIED;
        case 5: return CELL_REG_ROAMING;
        default: return CELL_REG_UNKNOWN;
    }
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

static void collect_modem_info(void)
{
    char buf[128];
    int rssi = 99, ber = 0, act = -1;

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

    /* Operator name + access tech */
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
    }

    /* Signal */
    ESP_LOGD(TAG, "AT >> get signal (AT+CSQ)");
    if (esp_modem_get_signal_quality(s.dce, &rssi, &ber) == ESP_OK) {
        ESP_LOGD(TAG, "AT << csq=%d ber=%d", rssi, ber);
        status_lock();
        s.status.csq_raw  = rssi;
        s.status.rssi_dbm = csq_to_dbm(rssi);
        s.status.ber      = ber;
        status_unlock();
    } else {
        ESP_LOGW(TAG, "AT << get signal failed");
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

    /* Registration state */
    buf[0] = '\0';
    if (cell_at_log("AT+CREG?", buf, 3000) == ESP_OK) {
        cell_reg_state_t reg = parse_creg(buf);
        status_lock();
        s.status.reg_state = reg;
        status_unlock();
    }
}

/* --------------------------------------------------------------------------
 * Bring-up sequence: power -> esp_modem create -> SIM check -> data mode
 * -------------------------------------------------------------------------- */

static esp_err_t bringup_modem(void)
{
    reset_modem();

    /* Silence the esp_modem raw UART Tx/Rx dump; the readable AT exchange is
     * already logged explicitly via the "AT >>" / "AT <<" lines below. Keep
     * these tags at WARN so genuine UART warnings/errors still surface. */
    esp_log_level_set("uart-tx", ESP_LOG_WARN);
    esp_log_level_set("uart-rx", ESP_LOG_WARN);

    esp_modem_dte_config_t dte_cfg = ESP_MODEM_DTE_DEFAULT_CONFIG();
    dte_cfg.uart_config.port_num      = UART_NUM_1;
    dte_cfg.uart_config.tx_io_num     = CONFIG_CELLULAR_UART_TX_GPIO;
    dte_cfg.uart_config.rx_io_num     = CONFIG_CELLULAR_UART_RX_GPIO;
    /* TX/RX only -- no hardware flow control. RTS/CTS pins are left unconnected
     * (-1) so the modem runs 2-wire; the 4G board's RTS/CTS are not wired. */
    dte_cfg.uart_config.rts_io_num    = -1;
    dte_cfg.uart_config.cts_io_num    = -1;
    dte_cfg.uart_config.flow_control  = ESP_MODEM_FLOW_CONTROL_NONE;
    dte_cfg.uart_config.baud_rate     = CONFIG_CELLULAR_UART_BAUDRATE;
    dte_cfg.uart_config.rx_buffer_size = 4096;
    dte_cfg.uart_config.tx_buffer_size = 512;
    dte_cfg.uart_config.event_queue_size = 30;
    dte_cfg.dte_buffer_size = 512;
    dte_cfg.task_stack_size = 4096;
    dte_cfg.task_priority   = 5;

    esp_modem_dce_config_t dce_cfg = ESP_MODEM_DCE_DEFAULT_CONFIG(s.config.apn);

    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_PPP();
    s.ppp_netif = esp_netif_new(&netif_cfg);
    if (!s.ppp_netif) { ESP_LOGE(TAG, "esp_netif_new(PPP) failed"); return ESP_FAIL; }

    s.dce = esp_modem_new_dev(ESP_MODEM_DCE_SIM7600, &dte_cfg, &dce_cfg, s.ppp_netif);
    if (!s.dce) {
        ESP_LOGE(TAG, "esp_modem_new_dev failed");
        esp_netif_destroy(s.ppp_netif); s.ppp_netif = NULL;
        return ESP_FAIL;
    }

    /* Sync (AT echo loop). Retry a few times since modem may still be booting. */
    esp_err_t sync_err = ESP_FAIL;
    for (int i = 0; i < 10; i++) {
        ESP_LOGD(TAG, "AT >> AT (sync, try %d)", i + 1);
        sync_err = esp_modem_sync(s.dce);
        if (sync_err == ESP_OK) {
            ESP_LOGD(TAG, "AT << OK (sync)");
            break;
        }
        ESP_LOGW(TAG, "AT << sync failed (try %d)", i + 1);
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
    if (sync_err != ESP_OK) {
        status_lock(); s.status.modem_present = false; status_unlock();
        return ESP_FAIL;
    }
    status_lock(); s.status.modem_present = true; status_unlock();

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

    /* Collect identity + signal before entering data mode (need command mode for AT). */
    collect_modem_info();
    status_lock(); copy_str(s.status.apn_active, sizeof(s.status.apn_active), s.config.apn); status_unlock();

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
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

static void teardown_modem(bool clear_detection_status)
{
    /* Pull our netif out of the route manager first so reevaluate doesn't
     * dereference a destroyed handle. */
    net_route_mgr_set_ppp_netif(NULL);

    if (s.dce) {
        ESP_LOGD(TAG, "AT >> switch to COMMAND mode (teardown)");
        esp_err_t cmd_err = esp_modem_set_mode(s.dce, ESP_MODEM_MODE_COMMAND);
        ESP_LOGD(TAG, "AT << set_mode(COMMAND): %s", esp_err_to_name(cmd_err));
        esp_modem_destroy(s.dce);
        s.dce = NULL;
    }
    if (s.ppp_netif) {
        esp_netif_destroy(s.ppp_netif);
        s.ppp_netif = NULL;
    }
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
                break;
            }
            /* Periodic refresh every 30 s — only safe when CMUX is active. */
            if (s.cmux_active && ++refresh_ticks >= 3) {
                refresh_ticks = 0;
                collect_modem_info();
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
    s.sup_task = NULL;
    if (s.events) xEventGroupSetBits(s.events, CELL_TASK_EXITED);
    vTaskDelete(NULL);
}

/* --------------------------------------------------------------------------
 * Public init / deinit / wait
 * -------------------------------------------------------------------------- */

esp_err_t cellular_4g_init(void)
{
    if (s.running) return ESP_OK;

    if (cellular_config_load(&s.config) != ESP_OK) {
        ESP_LOGE(TAG, "config load failed");
        return ESP_FAIL;
    }
    if (!s.config.enabled) {
        ESP_LOGI(TAG, "4G disabled in config; skipping bring-up");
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
    if (!s.status_mtx || !s.events) return ESP_ERR_NO_MEM;
    /* Clear any stale stop / exit bits from a previous lifecycle */
    xEventGroupClearBits(s.events, CELL_STOP_BIT | CELL_TASK_EXITED | CELL_LOST_IP_BIT | CELL_GOT_IP_BIT);

    esp_event_handler_register(IP_EVENT, IP_EVENT_PPP_GOT_IP,  on_ip_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_PPP_LOST_IP, on_ip_event, NULL);

    /* Push priority to route mgr so reboot honors stored config. */
    net_route_mgr_set_priority(s.config.priority == CELL_PRIORITY_PRIMARY ? NET_LINK_4G : NET_LINK_ETH);

    s.running = true;
    BaseType_t ok = xTaskCreatePinnedToCore(supervisor_task, "cell_sup", 6144, NULL, 5, &s.sup_task, tskNO_AFFINITY);
    if (ok != pdPASS) {
        s.running = false;
        ESP_LOGE(TAG, "failed to start supervisor task");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t cellular_4g_deinit(void)
{
    if (!s.running) return ESP_OK;
    s.running = false;
    if (s.events) xEventGroupSetBits(s.events, CELL_STOP_BIT);

    /* Wait for supervisor to fully exit. Worst case: power-on 8s + AT sync
     * retry loop ~20s + teardown. Cap at 35s. Without this, init() can be
     * called while the old task is still operating the modem hardware. */
    if (s.events) {
        EventBits_t bits = xEventGroupWaitBits(s.events, CELL_TASK_EXITED,
                                               pdFALSE, pdFALSE, pdMS_TO_TICKS(35000));
        if (!(bits & CELL_TASK_EXITED)) {
            ESP_LOGE(TAG, "supervisor did not exit within 35s; forcing handle reset");
            s.sup_task = NULL;
        }
    }

    esp_event_handler_unregister(IP_EVENT, IP_EVENT_PPP_GOT_IP,  on_ip_event);
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_PPP_LOST_IP, on_ip_event);
    return ESP_OK;
}

esp_err_t cellular_4g_wait_for_ip(uint32_t timeout_ms)
{
    if (!s.events) return ESP_ERR_INVALID_STATE;
    EventBits_t bits = xEventGroupWaitBits(s.events, CELL_GOT_IP_BIT, pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms));
    return (bits & CELL_GOT_IP_BIT) ? ESP_OK : ESP_ERR_TIMEOUT;
}
