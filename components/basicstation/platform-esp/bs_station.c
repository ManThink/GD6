#include "station_status.h"
#include <setjmp.h>
#include <string.h>
#include "basicstation.h"
#include "selftests.h"
#include "rt.h"        /* tmr_t / rt_yieldTo / rt_setTimerCb / rt_millis_ahead / aio_loop */
#include "sys.h"       /* sys_ini / sys_iniTC / sys_startTC */
#include "ral.h"
#include "s2conf.h"
#include "radio_conf_default.h"
#include "esp_log.h"

/* sx1302_selftest() 定义在主应用 component（src/sx1302_selftest.c）；basicstation
 * 组件不能 REQUIRES 主应用（循环依赖），故其头不可见，用 extern 声明（与 sys_esp.c 同）。 */
extern esp_err_t sx1302_selftest(void);

static const char* TAG = "basicstation";
static jmp_buf s_onfail;

/* 替代上游 selftests.c 的 selftest_fail（经 longjmp 回 runner，不 exit） */
void selftest_fail (const char* expr, const char* file, int line) {
    ESP_LOGE(TAG, "SELFTEST FAILED: %s at %s:%d", expr, file, line);
    longjmp(s_onfail, 1);
}

static void (*const s_tests[])(void) = {
    selftest_txq, selftest_rxq, selftest_lora, selftest_rt,
    selftest_ujdec, selftest_ujenc, selftest_xprintf, NULL
};
static const char* const s_names[] = {
    "txq","rxq","lora","rt","ujdec","ujenc","xprintf"
};

static int bs_run_selftests(void) {
    /* fails/i 在 setjmp 与 longjmp 之间被修改，须 volatile，否则 longjmp 返回后
     * 值不确定（C 标准 + -Wclobbered）。selftest_fail 经 longjmp 回到此处。 */
    volatile int fails = 0;
    volatile int i = -1;
    while (s_tests[++i]) {
        if (setjmp(s_onfail)) {
            fails++;
            ESP_LOGE(TAG, "selftest[%s] FAIL", s_names[i]);
        } else {
            s_tests[i]();
            ESP_LOGI(TAG, "selftest[%s] PASS", s_names[i]);
        }
    }
    ESP_LOGI(TAG, "selftests: %d/%d passed", i - fails, i);
    return fails;
}

esp_err_t basicstation_selftest(void) {
    /* M1: 初始化 rt（UTC 基准、随机种子），修正日志时间戳 */
    sys_ini();

    int fails = bs_run_selftests();

    /* ral_lgw bring-up：ral_ini + ral_config + ral_stop（P1 里程碑 B） */
    ESP_LOGI(TAG, "ral_lgw bring-up: ral_ini + ral_config (%s)", BS_HWSPEC);
    ral_ini();
    chdefl_t upchs;                      /* ral_config 填充上行信道分配 */
    memset(&upchs, 0, sizeof(upchs));
    /* uj 解析器原地改写缓冲（parseString 给字符串补 NUL / 反转义），故不能直接
     * 传 rodata 里的 const JSON（会触发 Dbus write to cache rejected）。拷到可写
     * static BSS 缓冲再传。生产里 JSON 来自 LNS 网络的可写 RX 缓冲，无此问题。 */
    static char s_radio_json[sizeof(BS_RADIO_CONF_JSON)];
    memcpy(s_radio_json, BS_RADIO_CONF_JSON, sizeof(BS_RADIO_CONF_JSON));
    int ok = ral_config(BS_HWSPEC, /*cca_region=*/0,
                        s_radio_json, (int)sizeof(BS_RADIO_CONF_JSON) - 1,
                        &upchs);
    if (ok) {
        ESP_LOGI(TAG, "ral_config OK -- SX1302 started via ral_lgw");
    } else {
        ESP_LOGE(TAG, "ral_config FAIL");
        fails++;
    }
    ral_stop();                          /* 释放 SX1302（lgw_stop） */
    ESP_LOGI(TAG, "ral_stop done");

    ESP_LOGI(TAG, "basicstation_selftest: %s", fails == 0 ? "ALL PASS" : "SOME FAIL");
    return fails == 0 ? ESP_OK : ESP_FAIL;
}

/* ---------- station 常驻编排（镜像上游 sys_main→startupMaster→startupMaster2） ----------
 * 上游 sys_main() 先 sys_ini()，再排两阶段启动定时器，最后进 aio_loop 常驻。
 * 我们复刻同样时序：ral_ini（射频层）→ 200ms → sys_iniTC/sys_startTC（连 LNS）。 */

static tmr_t s_startupTmr;

/* 第二阶段：CUPS-first 分叉。
 * 配了 /spiffs/cups.uri（sys_uri 返回非 NULL）→ 先连 CUPS，
 * cups_ondone() 交互成功后自动 sys_startTC()；
 * 否则退回 P2 直连 LNS 行为（零回归）。 */
static void bs_startup2 (tmr_t* tmr) {
    (void)tmr;
    /* CUPS-first：配了 cups.uri 就先连 CUPS（由 cups_ondone 成功后自动 sys_startTC）；
     * 否则退回 P2 直连 LNS 行为（零回归）。 */
    if (sys_uri(SYS_CRED_CUPS, SYS_CRED_REG) != NULL) {
        ESP_LOGI(TAG, "station startup2: CUPS configured -> sys_iniCUPS + sys_triggerCUPS(0)");
        sys_iniCUPS();
        sys_triggerCUPS(0);
    } else {
        ESP_LOGI(TAG, "station startup2: no CUPS -> sys_iniTC + sys_startTC (direct LNS)");
        sys_iniTC();
        sys_startTC();
    }
}

/* 第一阶段：ral_ini 初始化射频抽象层，延 200ms 再起 TC（同上游 startupMaster 时序）。 */
static void bs_startup1 (tmr_t* tmr) {
    ESP_LOGI(TAG, "station startup1: ral_ini");
    ral_ini();
    rt_setTimerCb(tmr, rt_millis_ahead(200), bs_startup2);
}

esp_err_t basicstation_run(void) {
    /* 解析所有 CONF_PARAM 编译期默认（"60s"→TC_TIMEOUT、缓冲尺寸、各间隔…）。
     * 上游在 sys_main() 早期调 s2conf_ini()（sys_linux.c:1107），我们替换了那一层
     * 必须补上：缺它则所有 s2conf 变量恒为 0，TC_TIMEOUT=0 →
     * rt_seconds_ahead(0)=now → INFOS 连接一上来就 "TC engine timed out"。 */
    s2conf_ini();

    /* ESP32 属慢平台：整个 station 跑在单个 aio_loop 任务上，事件循环 + SX1302 SPI
     * 访问的延迟可达 ~10ms。默认 TX_AIM_GAP=20ms（放下行帧的目标提前量）太紧——
     * 实测放帧偶尔落到 8~9ms < TX_MIN_GAP(10ms) 而 "missed TX time / unable to place
     * frame"（class A 无备用窗口即丢）。上游对 Cisco/RPi64 等慢平台正是把 AIM_GAP
     * 调到 60ms（s2conf.h），我们同理：留足余量，即便放帧迟到 ~10ms 仍 >>10ms min。
     * s2conf_set 接管该堆字符串（src!="builtin"，后续若再 set 会 free）。 */
    s2conf_set("platform", "TX_AIM_GAP", strdup("\"60ms\""));

    /* SX1302 硬件复位（同 P1 selftest：hw reset + 校验 + disconnect），
     * 把芯片带到 ral_ini/ral_config 期望的干净状态。 */
    if (sx1302_selftest() != ESP_OK) {
        ESP_LOGE(TAG, "SX1302 reset failed -- station aborted");
        return ESP_FAIL;
    }
    sys_ini();                                   /* rt/随机种子/时间基准 */
    rt_yieldTo(&s_startupTmr, bs_startup1);      /* 排第一阶段 */
    station_status_set_running(true);            /* 控制台/故障灯：station 已常驻 */
    ESP_LOGI(TAG, "entering aio_loop (station resident)");
    aio_loop();                                  /* 不返回 */
    return ESP_FAIL;                             /* aio_loop 退出视为异常 */
}
