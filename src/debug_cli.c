#include "debug_cli.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "parson.h"
#include "auth.h"

#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"

static const char *TAG = "debug_cli";

#define GW_ID_HEX_LEN   16
#define CLI_LINE_MAX    192
#define CONF_PATH       "/spiffs/global_conf.json"
/* SPIFFS + parson + mbedtls 同栈；行缓冲在静态区 */
#define TASK_STACK      12288
#define TASK_PRIO       3

#define CONSOLE_UART    CONFIG_ESP_CONSOLE_UART_NUM

static bool s_authed;
static bool s_usj_ok;
static bool s_uart_ok;

/* 单实例任务：行缓冲放静态，把栈留给 SPIFFS/JSON */
static char s_line[CLI_LINE_MAX];

/*
 * 根因（用户反馈：系统不复位，仅串口挂掉，任意命令触发）：
 * CLI 任务对共享 stdin/stdout 做 fgetc/fputs/setvbuf，与 ESP_LOG/sys_log 的
 * vprintf 并发争用 newlib/VFS；在 USB-Serial-JTAG 上常表现为宿主 COM 断开或
 * TX 卡死，而 MCU 仍在跑。
 *
 * 对策：不碰 stdin/stdout；经 USB-Serial-JTAG / UART 驱动 ringbuffer 读写，
 * 并让对应 VFS 切到 driver 模式，与日志输出共用同一条安全路径。
 */

static void console_io_init(void)
{
    /* --- USB Serial JTAG（ESP32-S3 DevKit 原生 USB 监视器常见路径）--- */
    if (!usb_serial_jtag_is_driver_installed()) {
        usb_serial_jtag_driver_config_t cfg = {
            .tx_buffer_size = 1024,
            .rx_buffer_size = 1024,
        };
        esp_err_t e = usb_serial_jtag_driver_install(&cfg);
        if (e == ESP_OK) {
            /* 次控制台 /dev/secondary 默认 nonblocking 直操 FIFO；必须切到 driver，
             * 否则驱动 ISR 与 VFS 同时摸硬件 → 宿主侧串口异常断开。 */
            usb_serial_jtag_vfs_use_driver();
            s_usj_ok = true;
            ESP_LOGI(TAG, "USJ driver installed for CLI");
        } else {
            ESP_LOGW(TAG, "USJ driver install failed: %s", esp_err_to_name(e));
            s_usj_ok = false;
        }
    } else {
        usb_serial_jtag_vfs_use_driver();
        s_usj_ok = true;
    }

    /* --- 主控制台 UART（JLink/外置 USB-UART 等）--- */
    if (!uart_is_driver_installed(CONSOLE_UART)) {
        /* RX only ring；TX 交给 VFS/日志。缓冲不宜过大。 */
        esp_err_t e = uart_driver_install(CONSOLE_UART, 1024, 0, 0, NULL, 0);
        if (e == ESP_OK) {
            uart_vfs_dev_use_driver(CONSOLE_UART);
            s_uart_ok = true;
            ESP_LOGI(TAG, "UART%d driver installed for CLI", CONSOLE_UART);
        } else {
            /* 控制台可能已占用；尝试仅 use_driver 若已安装 */
            ESP_LOGW(TAG, "UART%d driver install: %s", CONSOLE_UART, esp_err_to_name(e));
            s_uart_ok = false;
        }
    } else {
        uart_vfs_dev_use_driver(CONSOLE_UART);
        s_uart_ok = true;
    }
}

/* 从 USJ 与/或 UART 各读最多 1 字节；超时由 ticks 控制 */
static int console_read_byte(uint8_t *out, TickType_t ticks)
{
    if (s_usj_ok) {
        int n = usb_serial_jtag_read_bytes(out, 1, 0);
        if (n > 0) return 1;
    }
    if (s_uart_ok) {
        int n = uart_read_bytes(CONSOLE_UART, out, 1, 0);
        if (n > 0) return 1;
    }
    /* 两边都空：阻塞等一会，避免空转 */
    if (ticks > 0) {
        if (s_usj_ok) {
            int n = usb_serial_jtag_read_bytes(out, 1, ticks);
            if (n > 0) return 1;
        } else if (s_uart_ok) {
            int n = uart_read_bytes(CONSOLE_UART, out, 1, ticks);
            if (n > 0) return 1;
        } else {
            vTaskDelay(ticks);
        }
    }
    return 0;
}

static void console_write(const char *s, size_t len)
{
    if (!s || len == 0) return;
    /* UART 必须先写，且不能在 USJ 上 wait_tx_done：USB 未连接时 wait 会空等最多 200ms，
     * 期间其它任务的 ESP_LOG 插进同一条 UART，宿主看到 "OK authI (xxxx) phy_init"。 */
    if (s_uart_ok) {
        uart_write_bytes(CONSOLE_UART, s, len);
    }
    if (s_usj_ok) {
        usb_serial_jtag_write_bytes(s, len, pdMS_TO_TICKS(200));
    }
}

static void reply(const char *msg)
{
    if (!msg) return;
    size_t n = strlen(msg);
    char line[96];
    if (n > sizeof(line) - 3) {
        console_write(msg, n);
        console_write("\r\n", 2);
        return;
    }
    memcpy(line, msg, n);
    line[n] = '\r';
    line[n + 1] = '\n';
    console_write(line, n + 2);
}

/* 去掉首尾空白（含 \r\n）。原地修改。 */
static void trim_inplace(char *s)
{
    if (!s) return;
    char *start = s;
    while (*start && isspace((unsigned char)*start)) start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) {
        s[n - 1] = '\0';
        n--;
    }
}

/* 校验恰好 16 位 hex，写入 out 为小写。非法返回 false。 */
static bool gw_id_normalize(const char *in, char out[GW_ID_HEX_LEN + 1])
{
    if (!in || !out) return false;
    size_t n = 0;
    for (const char *p = in; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (isspace(c) || !isxdigit(c)) return false;
        if (n >= GW_ID_HEX_LEN) return false;
        out[n++] = (char)tolower(c);
    }
    if (n != GW_ID_HEX_LEN) return false;
    out[n] = '\0';
    return true;
}

static void cmd_help(void)
{
    console_write("commands:\r\n", 11);
    console_write("  help\r\n", 8);
    console_write("  get gw\r\n", 10);
    console_write("  auth <password>\r\n", 19);
    console_write("  set gw <16-hex>\r\n", 19);
    console_write("  reboot\r\n", 10);
}

static void cmd_get_gw(void)
{
    JSON_Value *root = json_parse_file_with_comments(CONF_PATH);
    if (!root) {
        reply("ERR not found");
        return;
    }
    JSON_Object *o  = json_value_get_object(root);
    JSON_Object *gw = o ? json_object_get_object(o, "gateway_conf") : NULL;
    const char *gid = gw ? json_object_get_string(gw, "gateway_ID") : NULL;
    if (!gid || gid[0] == '\0') {
        json_value_free(root);
        reply("ERR not found");
        return;
    }
    char buf[48];
    snprintf(buf, sizeof(buf), "OK gw=%s", gid);
    json_value_free(root);
    reply(buf);
}

static void cmd_auth(const char *password)
{
    if (!password || password[0] == '\0') {
        reply("ERR usage");
        return;
    }
    if (auth_verify_password(password)) {
        s_authed = true;
        ESP_LOGI(TAG, "auth ok");
        reply("OK auth");
    } else {
        ESP_LOGW(TAG, "auth fail");
        reply("ERR bad password");
    }
}

static void cmd_set_gw(const char *id_raw)
{
    if (!s_authed) {
        reply("ERR auth required");
        return;
    }
    char id[GW_ID_HEX_LEN + 1];
    if (!gw_id_normalize(id_raw, id)) {
        reply("ERR bad gateway id");
        return;
    }

    JSON_Value *root = json_parse_file_with_comments(CONF_PATH);
    if (!root) {
        reply("ERR write failed");
        return;
    }
    JSON_Object *o  = json_value_get_object(root);
    JSON_Object *gw = o ? json_object_get_object(o, "gateway_conf") : NULL;
    if (!gw) {
        json_value_free(root);
        reply("ERR write failed");
        return;
    }
    if (json_object_set_string(gw, "gateway_ID", id) != JSONSuccess) {
        json_value_free(root);
        reply("ERR write failed");
        return;
    }
    if (json_serialize_to_file(root, CONF_PATH) != JSONSuccess) {
        json_value_free(root);
        reply("ERR write failed");
        return;
    }
    json_value_free(root);

    ESP_LOGI(TAG, "set gw ok");
    char buf[64];
    snprintf(buf, sizeof(buf), "OK set gw=%s; rebooting", id);
    reply(buf);
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

static void cmd_reboot(void)
{
    reply("OK rebooting");
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

/* 解析一行命令。line 可被原地修改。密码大小写敏感，勿整行 tolower。 */
static void handle_line(char *line)
{
    trim_inplace(line);
    if (line[0] == '\0') return;

    char *p = line;
    char cmd[16];
    size_t i = 0;
    while (*p && !isspace((unsigned char)*p) && i < sizeof(cmd) - 1) {
        cmd[i++] = (char)tolower((unsigned char)*p++);
    }
    cmd[i] = '\0';
    while (*p && isspace((unsigned char)*p)) p++;

    if (strcmp(cmd, "help") == 0) {
        cmd_help();
        return;
    }
    if (strcmp(cmd, "reboot") == 0) {
        cmd_reboot();
        return;
    }
    if (strcmp(cmd, "auth") == 0) {
        if (p[0] == '\0') {
            reply("ERR usage");
            return;
        }
        trim_inplace(p);
        cmd_auth(p);
        return;
    }
    if (strcmp(cmd, "get") == 0) {
        char sub[8];
        i = 0;
        while (*p && !isspace((unsigned char)*p) && i < sizeof(sub) - 1) {
            sub[i++] = (char)tolower((unsigned char)*p++);
        }
        sub[i] = '\0';
        if (strcmp(sub, "gw") == 0) {
            cmd_get_gw();
        } else {
            reply("ERR usage");
        }
        return;
    }
    if (strcmp(cmd, "set") == 0) {
        char sub[8];
        i = 0;
        while (*p && !isspace((unsigned char)*p) && i < sizeof(sub) - 1) {
            sub[i++] = (char)tolower((unsigned char)*p++);
        }
        sub[i] = '\0';
        while (*p && isspace((unsigned char)*p)) p++;
        if (strcmp(sub, "gw") != 0 || p[0] == '\0') {
            reply("ERR usage");
            return;
        }
        trim_inplace(p);
        for (const char *q = p; *q; q++) {
            if (isspace((unsigned char)*q)) {
                reply("ERR bad gateway id");
                return;
            }
        }
        cmd_set_gw(p);
        return;
    }

    reply("ERR unknown command");
}

/*
 * 组一行：\r / \n / \r\n 均结束。
 * 返回：>0 长度；0 本轮无完整行；-1 过长已丢弃。
 */
static int read_line(char *buf, size_t sz)
{
    size_t n = 0;
    for (;;) {
        uint8_t c = 0;
        int got = console_read_byte(&c, n == 0 ? pdMS_TO_TICKS(50) : pdMS_TO_TICKS(200));
        if (got <= 0) {
            if (n == 0) return 0;
            /* 半行超时：继续等，不丢已读 */
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (c == '\r') {
                /* 尽量吞掉 \r\n 的 \n */
                uint8_t c2 = 0;
                if (console_read_byte(&c2, 0) > 0 && c2 != '\n') {
                    /* 非 \n：塞不回去，若缓冲未满则当作下一字节——极罕见，忽略 */
                    (void)c2;
                }
            }
            buf[n] = '\0';
            return (int)n;
        }
        if (n + 1 >= sz) {
            /* 过长：丢到行尾 */
            for (;;) {
                uint8_t d = 0;
                if (console_read_byte(&d, pdMS_TO_TICKS(100)) <= 0) break;
                if (d == '\r' || d == '\n') break;
            }
            buf[0] = '\0';
            return -1;
        }
        buf[n++] = (char)c;
    }
}

static void debug_cli_task(void *arg)
{
    (void)arg;

    console_io_init();

    if (!s_usj_ok && !s_uart_ok) {
        ESP_LOGE(TAG, "no console I/O path; CLI disabled");
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "debug CLI ready (type help) usj=%d uart=%d",
             (int)s_usj_ok, (int)s_uart_ok);

    while (1) {
        int n = read_line(s_line, sizeof(s_line));
        if (n < 0) {
            reply("ERR usage");
            continue;
        }
        if (n == 0) continue;
        handle_line(s_line);
    }
}

esp_err_t debug_cli_start(void)
{
    BaseType_t ok = xTaskCreate(debug_cli_task, "debug_cli", TASK_STACK,
                                NULL, TASK_PRIO, NULL);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "task create failed");
        return ESP_FAIL;
    }
    return ESP_OK;
}
