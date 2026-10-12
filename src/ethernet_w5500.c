#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_mac.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_sntp.h"
#include "esp_eth.h"
#include "esp_eth_mac.h"
#include "esp_eth_mac_spi.h"
#include "esp_eth_phy.h"
#include "esp_eth_driver.h"
#include "esp_http_client.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "soc/soc_caps.h"

#include "lwip/ip_addr.h"

#include "parson.h"

#include "ethernet_w5500.h"
#include "net_route_mgr.h"
#include "wifi_ap.h"

static const char *TAG = "w5500";

#define BIT_LINK_UP   BIT0
#define BIT_GOT_IP    BIT1

static esp_eth_handle_t             s_eth_handle         = NULL;
static esp_eth_mac_t               *s_mac                = NULL;
static esp_eth_phy_t               *s_phy                = NULL;
static esp_eth_netif_glue_handle_t  s_glue               = NULL;
static esp_netif_t                 *s_eth_netif          = NULL;
static EventGroupHandle_t           s_eth_event_grp      = NULL;
static bool                         s_spi_bus_installed  = false;
static bool                         s_handlers_registered = false;
static bool                         s_driver_started     = false;
static bool                         s_use_dhcp           = true;
static int                          s_link_speed_mbps    = 0;     /* 0 = not yet negotiated */
static bool                         s_link_full_duplex   = false;
static bool                         s_power_on           = false;
static SemaphoreHandle_t            s_operation_mutex    = NULL;
static SemaphoreHandle_t            s_power_mutex        = NULL;

#define W5500_SPI_LOCK_TIMEOUT_MS 50

typedef struct {
    spi_host_device_t host;
    const spi_device_interface_config_t *device_config;
} w5500_spi_driver_config_t;

typedef struct {
    spi_device_handle_t device;
    SemaphoreHandle_t mutex;
} w5500_spi_context_t;

/* ---------- event handlers (forward) ---------- */
static void eth_event_cb(void *arg, esp_event_base_t base, int32_t id, void *data);
static void got_ip_cb(void *arg, esp_event_base_t base, int32_t id, void *data);
static void lost_ip_cb(void *arg, esp_event_base_t base, int32_t id, void *data);

/* ---------- helpers ---------- */

static void *w5500_spi_custom_init(const void *config)
{
    const w5500_spi_driver_config_t *driver_config =
        (const w5500_spi_driver_config_t *)config;
    if (driver_config == NULL || driver_config->device_config == NULL) {
        return NULL;
    }

    w5500_spi_context_t *context = calloc(1, sizeof(*context));
    if (context == NULL) {
        ESP_LOGE(TAG, "W5500 SPI 上下文分配失败");
        return NULL;
    }

    esp_err_t ret = spi_bus_add_device(
        driver_config->host, driver_config->device_config, &context->device);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_add_device: %s", esp_err_to_name(ret));
        free(context);
        return NULL;
    }

    context->mutex = xSemaphoreCreateMutex();
    if (context->mutex == NULL) {
        ESP_LOGE(TAG, "W5500 SPI 互斥锁分配失败");
        spi_bus_remove_device(context->device);
        free(context);
        return NULL;
    }
    return context;
}

static esp_err_t w5500_spi_custom_deinit(void *spi_context)
{
    w5500_spi_context_t *context = (w5500_spi_context_t *)spi_context;
    if (context == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t ret = ESP_OK;
    if (context->device != NULL) {
        ret = spi_bus_remove_device(context->device);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "spi_bus_remove_device: %s", esp_err_to_name(ret));
        }
    }
    if (context->mutex != NULL) {
        vSemaphoreDelete(context->mutex);
    }
    free(context);
    return ret;
}

static esp_err_t w5500_spi_custom_transfer(
    void *spi_context,
    uint32_t cmd,
    uint32_t addr,
    const void *tx_data,
    void *rx_data,
    uint32_t len)
{
    w5500_spi_context_t *context = (w5500_spi_context_t *)spi_context;
    if (context == NULL || context->device == NULL || context->mutex == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (len == 0) {
        return ESP_OK;
    }
    if ((tx_data == NULL) == (rx_data == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }

    const char *direction = tx_data != NULL ? "TX" : "RX";
    if (xSemaphoreTake(
            context->mutex,
            pdMS_TO_TICKS(W5500_SPI_LOCK_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "W5500 SPI %s 加锁超时", direction);
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = spi_device_acquire_bus(context->device, portMAX_DELAY);
    bool bus_acquired = (ret == ESP_OK);
    if (!bus_acquired) {
        ESP_LOGE(TAG, "W5500 SPI %s 获取总线失败: %s",
                 direction, esp_err_to_name(ret));
        goto out;
    }

    const uint8_t *tx_bytes = (const uint8_t *)tx_data;
    uint8_t *rx_bytes = (uint8_t *)rx_data;
    uint32_t offset = 0;
    uint16_t command = (uint16_t)cmd;

    while (offset < len) {
        uint32_t remaining = len - offset;
        uint32_t chunk = remaining > SOC_SPI_MAXIMUM_BUFFER_SIZE
            ? SOC_SPI_MAXIMUM_BUFFER_SIZE
            : remaining;
        spi_transaction_t transaction = {
            .cmd = command,
            .addr = addr,
            .length = chunk * 8,
            .tx_buffer = tx_bytes ? tx_bytes + offset : NULL,
            .rx_buffer = rx_bytes ? rx_bytes + offset : NULL,
        };

        ret = spi_device_polling_transmit(context->device, &transaction);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG,
                     "W5500 SPI %s 在 offset=%lu len=%lu 处失败: %s",
                     direction,
                     (unsigned long)offset,
                     (unsigned long)chunk,
                     esp_err_to_name(ret));
            break;
        }
        offset += chunk;
        command = (uint16_t)(command + chunk);
    }

out:
    if (bus_acquired) {
        spi_device_release_bus(context->device);
    }
    xSemaphoreGive(context->mutex);
    return ret;
}

static esp_err_t w5500_spi_custom_read(
    void *spi_context,
    uint32_t cmd,
    uint32_t addr,
    void *data,
    uint32_t data_len)
{
    return w5500_spi_custom_transfer(
        spi_context, cmd, addr, NULL, data, data_len);
}

static esp_err_t w5500_spi_custom_write(
    void *spi_context,
    uint32_t cmd,
    uint32_t addr,
    const void *data,
    uint32_t data_len)
{
    return w5500_spi_custom_transfer(
        spi_context, cmd, addr, data, NULL, data_len);
}

static esp_err_t ensure_power_mutex(void)
{
    if (s_power_mutex == NULL) {
        s_power_mutex = xSemaphoreCreateMutex();
        if (s_power_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

static esp_err_t ensure_operation_mutex(void)
{
    if (s_operation_mutex == NULL) {
        s_operation_mutex = xSemaphoreCreateMutex();
        if (s_operation_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

static JSON_Value *parse_eth_config_with_backup(void)
{
    JSON_Value *root = json_parse_file("/spiffs/eth_config.json");
    if (!root) {
        root = json_parse_file("/spiffs/eth_config.json.bak");
    }
    return root;
}

/* Drive the power-control GPIO to on/off (active level per W5500_PWR_ACTIVE_HIGH).
 * No-op when W5500_PIN_PWR < 0. */
static void eth_power_drive(bool on)
{
    if (W5500_PIN_PWR < 0) {
        return;
    }
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << W5500_PIN_PWR,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    int level = on ? (W5500_PWR_ACTIVE_HIGH ? 1 : 0)
                   : (W5500_PWR_ACTIVE_HIGH ? 0 : 1);
    gpio_set_level(W5500_PIN_PWR, level);
}

static void w5500_hw_reset(void)
{
    if (W5500_PIN_RST < 0) {
        return;
    }
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << W5500_PIN_RST,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    gpio_set_level(W5500_PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(W5500_PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(50));   /* W5500 PLL lock ~1ms; be generous */
}

/* ---------- public API ---------- */
esp_err_t ethernet_w5500_operation_begin(void)
{
    esp_err_t ensure_err = ensure_operation_mutex();
    if (ensure_err != ESP_OK) return ensure_err;

    SemaphoreHandle_t lock = s_operation_mutex;
    if (xSemaphoreTake(lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

void ethernet_w5500_operation_end(void)
{
    if (s_operation_mutex != NULL && xSemaphoreGive(s_operation_mutex) != pdTRUE) {
        ESP_LOGE(TAG, "release ethernet operation lock failed");
    }
}

esp_err_t ethernet_w5500_start_from_config(void)
{
    esp_err_t lock_err = ethernet_w5500_operation_begin();
    if (lock_err != ESP_OK) return lock_err;

    bool configured_on = true;
    JSON_Value *root = parse_eth_config_with_backup();
    if (root) {
        JSON_Object *o = json_value_get_object(root);
        JSON_Object *eth = o ? json_object_get_object(o, "ethernet") : NULL;
        JSON_Value *v = eth ? json_object_get_value(eth, "power_on") : NULL;
        if (v && json_value_get_type(v) == JSONBoolean) {
            configured_on = json_object_get_boolean(eth, "power_on") != 0;
        }
        json_value_free(root);
    }

    esp_err_t err = ethernet_w5500_power_set(configured_on);
    ethernet_w5500_operation_end();
    return err;
}

esp_err_t ethernet_w5500_init(void)
{
    esp_err_t err = ESP_OK;

    esp_err_t mutex_err = ensure_power_mutex();
    if (mutex_err != ESP_OK) return mutex_err;

    if (s_eth_handle != NULL) {
        ESP_LOGW(TAG, "already initialized");
        return ESP_ERR_INVALID_STATE;
    }

    s_eth_event_grp = xEventGroupCreate();
    if (s_eth_event_grp == NULL) {
        return ESP_ERR_NO_MEM;
    }

    /* 0. Power on the Ethernet hardware and wait for rails to settle. */
    eth_power_drive(true);
    if (W5500_PIN_PWR >= 0) {
        vTaskDelay(pdMS_TO_TICKS(W5500_PWR_STABILIZE_MS));
    }
    s_power_on = true;

    /* 1. Hardware reset pulse */
    w5500_hw_reset();

    /* 2. GPIO ISR service (for W5500 INT). Tolerate already-installed. */
    err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "gpio_install_isr_service: %s", esp_err_to_name(err));
        goto fail;
    }
    err = ESP_OK;

    /* 3. Init SPI bus */
    spi_bus_config_t buscfg = {
        .miso_io_num = W5500_PIN_MISO,
        .mosi_io_num = W5500_PIN_MOSI,
        .sclk_io_num = W5500_PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
    };
    err = spi_bus_initialize(W5500_SPI_HOST, &buscfg, SPI_DMA_DISABLED);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_initialize: %s", esp_err_to_name(err));
        goto fail;
    }
    s_spi_bus_installed = true;

    /* 4. SPI device config for W5500 (command/address widths are mandatory) */
    spi_device_interface_config_t devcfg = {
        .command_bits = 16,
        .address_bits = 8,
        .mode = 0,
        .clock_speed_hz = W5500_SPI_CLOCK_MHZ * 1000 * 1000,
        .spics_io_num = W5500_PIN_CS,
        .queue_size = 1,
    };
    w5500_spi_driver_config_t custom_spi_cfg = {
        .host = W5500_SPI_HOST,
        .device_config = &devcfg,
    };

    /* 5. W5500 MAC/PHY configs */
    eth_w5500_config_t w5500_cfg = ETH_W5500_DEFAULT_CONFIG(W5500_SPI_HOST, &devcfg);
    w5500_cfg.int_gpio_num = W5500_PIN_INT;
    w5500_cfg.custom_spi_driver.config = &custom_spi_cfg;
    w5500_cfg.custom_spi_driver.init = w5500_spi_custom_init;
    w5500_cfg.custom_spi_driver.deinit = w5500_spi_custom_deinit;
    w5500_cfg.custom_spi_driver.read = w5500_spi_custom_read;
    w5500_cfg.custom_spi_driver.write = w5500_spi_custom_write;

    eth_mac_config_t mac_cfg = ETH_MAC_DEFAULT_CONFIG();
    mac_cfg.rx_task_stack_size = 4096;

    eth_phy_config_t phy_cfg = ETH_PHY_DEFAULT_CONFIG();
    phy_cfg.phy_addr = 1;
    phy_cfg.reset_gpio_num = -1;  /* we already did HW reset */

    s_mac = esp_eth_mac_new_w5500(&w5500_cfg, &mac_cfg);
    s_phy = esp_eth_phy_new_w5500(&phy_cfg);
    if (s_mac == NULL || s_phy == NULL) {
        ESP_LOGE(TAG, "W5500 not responding on SPI. Check wiring (MISO=%d MOSI=%d SCLK=%d CS=%d RST=%d), power, and that W5500 has completed reset.",
                 W5500_PIN_MISO, W5500_PIN_MOSI, W5500_PIN_SCLK, W5500_PIN_CS, W5500_PIN_RST);
        err = ESP_FAIL;
        goto fail;
    }

    /* 6. Install eth driver */
    esp_eth_config_t eth_cfg = ETH_DEFAULT_CONFIG(s_mac, s_phy);
    err = esp_eth_driver_install(&eth_cfg, &s_eth_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_eth_driver_install: %s", esp_err_to_name(err));
        goto fail;
    }

    /* 7. MAC from efuse */
    uint8_t mac[6];
    err = esp_read_mac(mac, ESP_MAC_ETH);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_read_mac: %s", esp_err_to_name(err));
        goto fail;
    }
    err = esp_eth_ioctl(s_eth_handle, ETH_CMD_S_MAC_ADDR, mac);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ETH_CMD_S_MAC_ADDR: %s", esp_err_to_name(err));
        goto fail;
    }
    ESP_LOGI(TAG, "MAC: %02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    /* 8. Create netif + attach glue */
    esp_netif_config_t ncfg = ESP_NETIF_DEFAULT_ETH();
    s_eth_netif = esp_netif_new(&ncfg);
    if (s_eth_netif == NULL) {
        ESP_LOGE(TAG, "esp_netif_new returned NULL");
        err = ESP_FAIL;
        goto fail;
    }
    wifi_ap_apply_hostname(s_eth_netif);
    s_glue = esp_eth_new_netif_glue(s_eth_handle);
    if (s_glue == NULL) {
        ESP_LOGE(TAG, "esp_eth_new_netif_glue returned NULL");
        err = ESP_FAIL;
        goto fail;
    }
    err = esp_netif_attach(s_eth_netif, s_glue);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_netif_attach: %s", esp_err_to_name(err));
        goto fail;
    }

    /* 9. Event handlers */
    err = esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, &eth_event_cb, NULL);
    if (err != ESP_OK) goto fail;
    err = esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, &got_ip_cb, NULL);
    if (err != ESP_OK) goto fail;
    err = esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_LOST_IP, &lost_ip_cb, NULL);
    if (err != ESP_OK) goto fail;
    s_handlers_registered = true;

    /* 10. IP mode: try SPIFFS config first, fall back to compile-time */
    s_use_dhcp = true;  /* default */
#if W5500_USE_STATIC_IP
    s_use_dhcp = false;
#endif
    {
        JSON_Value *ec = json_parse_file("/spiffs/eth_config.json");
        if (ec) {
            JSON_Object *eo = json_value_get_object(ec);
            JSON_Object *eth = eo ? json_object_get_object(eo, "ethernet") : NULL;
            if (eth) {
                JSON_Value *v = json_object_get_value(eth, "use_dhcp");
                if (v) s_use_dhcp = json_object_get_boolean(eth, "use_dhcp") != 0;
            }
            json_value_free(ec);
        }
    }

    if (!s_use_dhcp) {
        /* Read static config from SPIFFS or compile-time defaults */
#if W5500_USE_STATIC_IP
        const char *sip   = W5500_STATIC_IP;
        const char *sn    = W5500_STATIC_NETMASK;
        const char *sgw   = W5500_STATIC_GATEWAY;
        const char *sdns1 = W5500_STATIC_DNS_MAIN;
        const char *sdns2 = W5500_STATIC_DNS_BACKUP;
#else
        const char *sip   = "192.168.1.50";
        const char *sn    = "255.255.255.0";
        const char *sgw   = "192.168.1.1";
        const char *sdns1 = "223.5.5.5";
        const char *sdns2 = "114.114.114.114";
#endif
        esp_netif_ip_info_t ipinfo = {0};
        uint32_t dns_main_addr;
        uint32_t dns_backup_addr;

        JSON_Value *ec = json_parse_file("/spiffs/eth_config.json");
        if (ec) {
            JSON_Object *eo = json_value_get_object(ec);
            JSON_Object *eth = eo ? json_object_get_object(eo, "ethernet") : NULL;
            if (eth) {
                const char *s = json_object_get_string(eth, "static_ip");       if (s) sip = s;
                s = json_object_get_string(eth, "static_netmask");             if (s) sn = s;
                s = json_object_get_string(eth, "static_gateway");             if (s) sgw = s;
                s = json_object_get_string(eth, "static_dns_main");            if (s) sdns1 = s;
                s = json_object_get_string(eth, "static_dns_backup");          if (s) sdns2 = s;
            }
        }

        ipinfo.ip.addr      = ipaddr_addr(sip);
        ipinfo.netmask.addr = ipaddr_addr(sn);
        ipinfo.gw.addr      = ipaddr_addr(sgw);
        dns_main_addr       = ipaddr_addr(sdns1);
        dns_backup_addr     = ipaddr_addr(sdns2);
        if (ec) {
            json_value_free(ec);
        }

        err = esp_netif_dhcpc_stop(s_eth_netif);
        if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
            ESP_LOGE(TAG, "dhcpc_stop: %s", esp_err_to_name(err));
            goto fail;
        }
        err = esp_netif_set_ip_info(s_eth_netif, &ipinfo);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "set_ip_info: %s", esp_err_to_name(err));
            goto fail;
        }
        esp_netif_dns_info_t d = {0};
        d.ip.type = ESP_IPADDR_TYPE_V4;
        d.ip.u_addr.ip4.addr = dns_main_addr;
        esp_netif_set_dns_info(s_eth_netif, ESP_NETIF_DNS_MAIN, &d);
        d.ip.u_addr.ip4.addr = dns_backup_addr;
        esp_netif_set_dns_info(s_eth_netif, ESP_NETIF_DNS_BACKUP, &d);
        ESP_LOGI(TAG, "Static IP configured: " IPSTR " / " IPSTR " / " IPSTR,
                 IP2STR(&ipinfo.ip), IP2STR(&ipinfo.netmask), IP2STR(&ipinfo.gw));
    } else {
        ESP_LOGI(TAG, "Using DHCP");
    }

    /* 11. Start */
    err = esp_eth_start(s_eth_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_eth_start: %s", esp_err_to_name(err));
        goto fail;
    }
    s_driver_started = true;
    return ESP_OK;

fail:
    ethernet_w5500_deinit();
    eth_power_drive(false);
    s_power_on = false;
    return err == ESP_OK ? ESP_FAIL : err;
}

esp_err_t ethernet_w5500_wait_for_ip(uint32_t timeout_ms)
{
    if (s_eth_event_grp == NULL) return ESP_ERR_INVALID_STATE;
    EventBits_t b = xEventGroupWaitBits(s_eth_event_grp, BIT_GOT_IP,
                                        pdFALSE, pdTRUE,
                                        pdMS_TO_TICKS(timeout_ms));
    return (b & BIT_GOT_IP) ? ESP_OK : ESP_ERR_TIMEOUT;
}

bool ethernet_w5500_is_connected(void)
{
    if (s_eth_event_grp == NULL) return false;
    EventBits_t b = xEventGroupGetBits(s_eth_event_grp);
    return (b & (BIT_LINK_UP | BIT_GOT_IP)) == (BIT_LINK_UP | BIT_GOT_IP);
}

esp_err_t ethernet_w5500_sntp_sync(uint32_t timeout_ms)
{
    setenv("TZ", W5500_TIMEZONE, 1);
    tzset();

    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
        3, ESP_SNTP_SERVER_LIST(W5500_SNTP_SERVER, W5500_SNTP_BACKUP, "pool.ntp.org"));
    cfg.start = true;
    cfg.sync_cb = NULL;

    esp_err_t err = esp_netif_sntp_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sntp init: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(timeout_ms));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SNTP sync timeout (%lu ms)", (unsigned long)timeout_ms);
        /* Release the SNTP client + lwIP pcb so a retry from main.c's backoff
         * task doesn't accumulate one leaked context per attempt. */
        esp_netif_sntp_deinit();
        return ESP_ERR_TIMEOUT;
    }

    time_t now; struct tm ti;
    time(&now);
    localtime_r(&now, &ti);
    char buf[64];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S %Z", &ti);
    ESP_LOGI(TAG, "SNTP synced. Local time: %s", buf);
    /* SNTP is a one-shot here (no continuous resync), so release the client. */
    esp_netif_sntp_deinit();
    return ESP_OK;
}

static esp_err_t http_event_cb(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_DATA && !esp_http_client_is_chunked_response(evt->client)) {
        int n = evt->data_len > 256 ? 256 : evt->data_len;
        ESP_LOGI(TAG, "HTTP body: %.*s", n, (char *)evt->data);
    }
    return ESP_OK;
}

esp_err_t ethernet_w5500_http_selftest(void)
{
    esp_http_client_config_t cfg = {
        .url = W5500_HTTP_TEST_URL,
        .timeout_ms = W5500_HTTP_TIMEOUT_MS,
        .event_handler = http_event_cb,
        .disable_auto_redirect = false,
    };
    esp_http_client_handle_t cli = esp_http_client_init(&cfg);
    if (cli == NULL) {
        ESP_LOGE(TAG, "http_client_init failed");
        return ESP_FAIL;
    }
    esp_err_t err = esp_http_client_perform(cli);
    int status = esp_http_client_get_status_code(cli);
    int clen   = esp_http_client_get_content_length(cli);
    ESP_LOGI(TAG, "HTTP GET %s -> err=%s status=%d len=%d",
             W5500_HTTP_TEST_URL, esp_err_to_name(err), status, clen);
    esp_http_client_cleanup(cli);
    return (err == ESP_OK && status == 200) ? ESP_OK : ESP_FAIL;
}

esp_err_t ethernet_w5500_power_set(bool on)
{
    esp_err_t ensure_err = ensure_power_mutex();
    if (ensure_err != ESP_OK) return ensure_err;

    SemaphoreHandle_t lock = s_power_mutex;
    xSemaphoreTake(lock, portMAX_DELAY);

    esp_err_t err = ESP_OK;
    if (on) {
        if (s_power_on && s_eth_handle != NULL) {
            /* already up */
        } else {
            /* ethernet_w5500_init() drives power + stabilize delay itself */
            err = ethernet_w5500_init();
        }
    } else {
        if (s_power_on || s_eth_handle != NULL) {
            ethernet_w5500_deinit();
        }
        eth_power_drive(false);
        s_power_on = false;
    }

    xSemaphoreGive(lock);
    return err;
}

esp_err_t ethernet_w5500_power_cycle(void)
{
    esp_err_t err = ethernet_w5500_power_set(false);
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(W5500_PWR_OFF_HOLD_MS));
    return ethernet_w5500_power_set(true);
}

bool ethernet_w5500_power_is_on(void)
{
    /* Atomic bool read; intentionally not mutex-guarded. */
    return s_power_on;
}

esp_netif_t *ethernet_w5500_get_netif(void)
{
    return s_eth_netif;
}

esp_err_t ethernet_w5500_get_link_info(int *speed_mbps, bool *full_duplex)
{
    if (s_link_speed_mbps == 0) return ESP_ERR_INVALID_STATE;
    if (speed_mbps)  *speed_mbps  = s_link_speed_mbps;
    if (full_duplex) *full_duplex = s_link_full_duplex;
    return ESP_OK;
}

esp_err_t ethernet_w5500_get_ip_config(esp_netif_ip_info_t *ip_info,
                                        esp_netif_dns_info_t *dns_main,
                                        esp_netif_dns_info_t *dns_backup,
                                        bool *is_dhcp)
{
    if (!s_eth_netif) return ESP_ERR_INVALID_STATE;
    esp_netif_get_ip_info(s_eth_netif, ip_info);
    esp_netif_get_dns_info(s_eth_netif, ESP_NETIF_DNS_MAIN, dns_main);
    esp_netif_get_dns_info(s_eth_netif, ESP_NETIF_DNS_BACKUP, dns_backup);
    *is_dhcp = s_use_dhcp;
    return ESP_OK;
}

esp_err_t ethernet_w5500_deinit(void)
{
    net_route_mgr_set_eth_link_up(false);
    if (s_handlers_registered) {
        esp_event_handler_unregister(ETH_EVENT, ESP_EVENT_ANY_ID, &eth_event_cb);
        esp_event_handler_unregister(IP_EVENT,  IP_EVENT_ETH_GOT_IP,  &got_ip_cb);
        esp_event_handler_unregister(IP_EVENT,  IP_EVENT_ETH_LOST_IP, &lost_ip_cb);
        s_handlers_registered = false;
    }
    if (s_eth_handle && s_driver_started) {
        esp_eth_stop(s_eth_handle);
        s_driver_started = false;
    }
    if (s_glue) {
        esp_eth_del_netif_glue(s_glue);
        s_glue = NULL;
    }
    if (s_eth_netif) {
        esp_netif_destroy(s_eth_netif);
        s_eth_netif = NULL;
    }
    if (s_eth_handle) {
        esp_eth_driver_uninstall(s_eth_handle);
        s_eth_handle = NULL;
    }
    if (s_mac) {
        s_mac->del(s_mac);
        s_mac = NULL;
    }
    if (s_phy) {
        s_phy->del(s_phy);
        s_phy = NULL;
    }
    if (s_spi_bus_installed) {
        spi_bus_free(W5500_SPI_HOST);
        s_spi_bus_installed = false;
    }
    if (s_eth_event_grp) {
        vEventGroupDelete(s_eth_event_grp);
        s_eth_event_grp = NULL;
    }
    return ESP_OK;
}

/* ---------- event handlers ---------- */
static void eth_event_cb(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_eth_handle_t h = *(esp_eth_handle_t *)data;
    switch (id) {
    case ETHERNET_EVENT_START:
        ESP_LOGI(TAG, "Driver started");
        break;
    case ETHERNET_EVENT_STOP:
        ESP_LOGI(TAG, "Driver stopped");
        xEventGroupClearBits(s_eth_event_grp, BIT_LINK_UP | BIT_GOT_IP);
        net_route_mgr_set_eth_link_up(false);
        break;
    case ETHERNET_EVENT_CONNECTED: {
        uint8_t mac[6] = {0};
        eth_speed_t  speed  = ETH_SPEED_10M;
        eth_duplex_t duplex = ETH_DUPLEX_HALF;
        esp_eth_ioctl(h, ETH_CMD_G_MAC_ADDR,    mac);
        esp_eth_ioctl(h, ETH_CMD_G_SPEED,       &speed);
        esp_eth_ioctl(h, ETH_CMD_G_DUPLEX_MODE, &duplex);
        s_link_speed_mbps  = (speed == ETH_SPEED_100M) ? 100 : 10;
        s_link_full_duplex = (duplex == ETH_DUPLEX_FULL);
        ESP_LOGI(TAG, "Link UP  MAC=%02x:%02x:%02x:%02x:%02x:%02x  speed=%dM  duplex=%s",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                 s_link_speed_mbps,
                 s_link_full_duplex ? "FULL" : "HALF");
        xEventGroupSetBits(s_eth_event_grp, BIT_LINK_UP);
        net_route_mgr_set_eth_link_up(true);
        break;
    }
    case ETHERNET_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "Link DOWN");
        s_link_speed_mbps = 0;
        xEventGroupClearBits(s_eth_event_grp, BIT_LINK_UP | BIT_GOT_IP);
        net_route_mgr_set_eth_link_up(false);
        break;
    default:
        break;
    }
}

static void got_ip_cb(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
    const esp_netif_ip_info_t *ip = &ev->ip_info;
    esp_netif_dns_info_t dns_main = {0}, dns_bak = {0};
    esp_netif_get_dns_info(ev->esp_netif, ESP_NETIF_DNS_MAIN,   &dns_main);
    esp_netif_get_dns_info(ev->esp_netif, ESP_NETIF_DNS_BACKUP, &dns_bak);
    ESP_LOGI(TAG, "==== Got IP ====");
    ESP_LOGI(TAG, "IP     : " IPSTR, IP2STR(&ip->ip));
    ESP_LOGI(TAG, "Netmask: " IPSTR, IP2STR(&ip->netmask));
    ESP_LOGI(TAG, "Gateway: " IPSTR, IP2STR(&ip->gw));
    ESP_LOGI(TAG, "DNS1   : " IPSTR, IP2STR(&dns_main.ip.u_addr.ip4));
    ESP_LOGI(TAG, "DNS2   : " IPSTR, IP2STR(&dns_bak.ip.u_addr.ip4));
    ESP_LOGI(TAG, "================");
    xEventGroupSetBits(s_eth_event_grp, BIT_GOT_IP);
}

static void lost_ip_cb(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    ESP_LOGW(TAG, "IP lost");
    xEventGroupClearBits(s_eth_event_grp, BIT_GOT_IP);
}
