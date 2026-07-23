#include "station_status.h"
#include <stdarg.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>          /* sys_cred: stat() 判定凭据文件存在且非空 */
#include "rt.h"
#include "sys.h"
#include "tc.h"
#include "s2e.h"                /* s2e_handleCommands 钩子（平台命令） */
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "parson.h"             /* sys_eui 读 global_conf.json（经 sx1302_hal/pkt_fwd 暴露） */
#include "lwip/sockets.h"       /* sys_keepAlive: setsockopt/SO_KEEPALIVE */
#include "radio_conf_default.h" /* BS_STATION_CONF_JSON */

/* P2 凭据/配置文件根目录（SPIFFS 挂载点） */
#define SPIFFS_BASE "/spiffs/"

/* sx1302_selftest() 定义在 src/sx1302_selftest.c（主应用 component）；
 * basicstation 组件不能 REQUIRES 主应用（循环依赖），用 extern 声明即可。 */
extern esp_err_t sx1302_selftest(void);

static const char* SYSTAG = "bs.sys";

/* 全局：上游若干 .c 引用 */
u1_t sys_deviceMode = 0;
u1_t sys_modePPS    = 0;
u1_t sys_noTC       = 0;
u1_t sys_noCUPS     = 0;
u2_t sys_webPort    = 0;
s1_t sys_slaveIdx   = -1;
uL_t protoEUI       = 0;
uL_t prefixEUI      = 0;

/* P2 起 tc.c 已纳入构建并自带全局 tc_t* TC 定义（tc.c:37），
 * 故此处不再定义 TC（避免重复定义）。 */

/* 时间：BasicStation 内部用 µs 单调时钟 */
sL_t sys_time (void)      { return (sL_t) esp_timer_get_time(); }
sL_t sys_utc  (void)      { return 0; }   /* P1 无 UTC 源；s2e 里仅日志用 */
void sys_usleep (sL_t us) { if (us > 0) esp_rom_delay_us((uint32_t)us); }

/* 随机源（CFG_sysrandom 路径）：tls.c 的 RNG 回调直接调本函数喂 mbedTLS。
 * esp_fill_random 为 ESP-IDF 的硬件/PRNG 随机源（启用 RF 时为 TRNG）。
 * 上游约定返回值：0=成功（mbedtls f_rng 语义）。 */
int sys_random (u1_t* buf, int len) {
    esp_fill_random(buf, (size_t)len);
    return 0;
}

/* gateway EUI：优先读 /spiffs/global_conf.json 的 gateway_conf.gateway_ID（hex→uL_t），
 * 与 pkt_fwd 同源；读不到/解析失败回退 efuse MAC 派生。 */
uL_t sys_eui (void) {
    JSON_Value* root = json_parse_file(SPIFFS_BASE "global_conf.json");
    if (root) {
        JSON_Object* o = json_value_get_object(root);
        const char* gid = json_object_dotget_string(o, "gateway_conf.gateway_ID");
        if (gid && strlen(gid) >= 16) {
            uL_t eui = strtoull(gid, NULL, 16);
            json_value_free(root);
            if (eui) return eui;
        } else {
            json_value_free(root);
        }
    }
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    uL_t eui = 0;
    for (int i = 0; i < 6; i++) eui = (eui << 8) | mac[i];
    return eui;
}

/* 日志：桥到 ESP_LOG（Task 3 可再桥 sys_log_push）。
 * 上游契约：line 总以 \n 结尾（sys.h）。ESP_LOGI 自带换行，故剥掉尾部
 * \r\n 再打印，避免每条 BS 日志多出一空行。 */
void sys_addLog (str_t line, int len) {
    if (line == NULL) return;            /* 防御：上游契约保证非空，但不裸解引用 */
    if (len <= 0) len = (int) strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) len--;
    ESP_LOGI(SYSTAG, "%.*s", len, line);
}

void sys_inState (int state) { station_status_on_instate(state); }

void sys_fatal (int code) {
    ESP_LOGE(SYSTAG, "sys_fatal(%d) -- restarting", code);
    esp_restart();
}

str_t sys_version (void) { return "2.0.6-esp-p1"; }

/* sys_ini：P1 仅初始化 rt（UTC 偏移、随机种子） */
void sys_ini (void) {
    rt_ini();
}

/* ---------- Task 3 radio 钩子 ---------- */

/* 单芯片本地 SPI，device 字符串不被本端口实际使用（HAL 固定 SPI3_HOST）。
 * 返回非空占位即可，comtype 标 SPI。
 * 注意：sx130xconf.c 的 setDevice() 会调 rt_free(dev)——上游约定返回值需可 free 或为 const。
 * 这里返回 rt_strdup 的副本，safe for rt_free。 */
str_t sys_radioDevice (str_t device, u1_t* comtype) {
    if (comtype) *comtype = COMTYPE_SPI;
    const char* src = (device && device[0]) ? device : "builtin-spi";
    return rt_strdup(src);
}

/* radio 初始化 = SX1302 硬件复位。复用现有 sx1302_selftest()
 * （hw reset + 校验 + disconnect），返回 1=成功 0=失败（上游约定）。 */
int sys_runRadioInit (str_t device) {
    (void)device;
    return sx1302_selftest() == ESP_OK ? 1 : 0;
}

/* sys_readFile：读文件全部内容到 malloc 缓冲（dbuf.buf 由调用方 rt_free）。
 *  - station.conf：返回固件内嵌的最小合法 JSON 空对象（让 sx130xconf 的 parser 正常退出）。
 *  - 其它（凭据 tc.trust/tc.crt/tc.key、slave-N.conf 等）：真读 /spiffs 文件。
 * net.c/tls.c 读 CA/cert/key 依赖本函数返回 heap 副本；找不到文件返回空 dbuf
 * （上游按"文件不存在"处理）。 */
dbuf_t sys_readFile (str_t filename) {
    if (filename && strcmp(filename, "station.conf") == 0) {
        /* 返回堆分配的最小合法 JSON 空对象，让 parser 正常退出。
         * rt_free == free，因此用 strdup 分配 heap 副本即可。 */
        char* buf = strdup(BS_STATION_CONF_JSON);
        if (buf) {
            int len = (int)strlen(buf);
            return (dbuf_t){ .buf = buf, .bufsize = len };
        }
        return (dbuf_t){ .buf = NULL, .bufsize = 0 };
    }
    if (!filename) return (dbuf_t){ .buf = NULL, .bufsize = 0 };
    FILE* f = fopen(filename, "rb");
    if (!f) return (dbuf_t){ .buf = NULL, .bufsize = 0 };
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return (dbuf_t){ .buf = NULL, .bufsize = 0 }; }
    char* p = malloc((size_t)sz + 1);
    if (!p) { fclose(f); return (dbuf_t){ .buf = NULL, .bufsize = 0 }; }
    size_t n = fread(p, 1, (size_t)sz, f);
    fclose(f);
    p[n] = 0;  /* PEM 解析依赖结尾 '\0'（tls.c 对 cert 长度 +1 时取此字节） */
    return (dbuf_t){ .buf = p, .bufsize = (doff_t)n };
}

str_t sys_makeFilepath (str_t fn, int complain) {
    (void)complain;
    /* P1 不落文件；返回原名（s2conf 偶用于日志）。P2 接 /spiffs 前缀。 */
    return (str_t)fn;
}

/* ---------- P2 凭据层（TC：TRUST/MYCERT/MYKEY → SPIFFS 文件） ----------
 * net.c 的 conn_setup_tls() 先调 sys_cred() 拿三元素 elems[]/elemslen[]，再喂
 * tls_setTrustedCAs/tls_setMyCert。tls.c 的约定（_readCAs/tls_setMyCert）：
 * 当 elemslen[i] <= 0 时，elems[i] 被当作文件路径，由 sys_readFile() 读取内容；
 * 否则 elems[i] 是长度为 elemslen[i] 的内联 PEM 数据。
 * 本端口走文件路径模式：elems[i] = /spiffs 文件名，elemslen[i] = 0。 */

/* 凭据文件名表：cred_cat=SYS_CRED_TC 时的 TRUST/MYCERT/MYKEY 三元素文件 */
static str_t s_tc_files[SYS_CRED_NELEMS] = {
    SPIFFS_BASE "tc.trust",   /* SYS_CRED_TRUST  */
    SPIFFS_BASE "tc.crt",     /* SYS_CRED_MYCERT */
    SPIFFS_BASE "tc.key",     /* SYS_CRED_MYKEY  */
};

/* 凭据文件名表：cred_cat=SYS_CRED_CUPS 时的 TRUST/MYCERT/MYKEY 三元素文件 */
static str_t s_cups_files[SYS_CRED_NELEMS] = {
    SPIFFS_BASE "cups.trust",   /* SYS_CRED_TRUST  */
    SPIFFS_BASE "cups.crt",     /* SYS_CRED_MYCERT */
    SPIFFS_BASE "cups.key",     /* SYS_CRED_MYKEY  */
};

/* 按 cred_cat 选凭据文件表（CUPS / TC） */
static str_t* cred_files (int cred_cat) {
    return cred_cat == SYS_CRED_CUPS ? s_cups_files : s_tc_files;
}

/* ---------- CUPS 凭据写回辅助 ---------- */

/* 文件级暂存：一次写一类凭据（CUPS 串行交付，无并发/重入） */
static char* s_pendData    = NULL;   /* sys_credStart 分配，credComplete 释放 */
static u4_t  s_updateState = 0;      /* bit<cat> 标记该类有待提交的 .tmp */

/* 把 (cred_cat, ext) 映射到 SPIFFS 路径；is_tmp 非 0 → 追加 .tmp。写入 out。 */
static void cred_path (char* out, size_t outsz, int cred_cat, int ext, int is_tmp) {
    snprintf(out, outsz, "%s%s", cred_files(cred_cat)[ext], is_tmp ? ".tmp" : "");
}

/* 写整块数据到文件（覆盖）；成功 1 失败 0。空段（len==0）也建空文件
 * （与上游一致：未设凭据建空文件，便于统一 rename）。 */
static int cred_writeFile (const char* path, const char* data, int len) {
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    int ok = (len <= 0) ? 1 : ((int)fwrite(data, 1, (size_t)len, f) == len);
    if (fclose(f) != 0) ok = 0;
    return ok;
}

/* ASN.1 DER：判定 SEQUENCE（0x30 开头）+ 取整段长度（含头）。移植上游 sys.c。 */
#define ASN1_ISSEQ(PTR) ( (unsigned char)(PTR)[0] == 0x30 )
static inline int asn1_seqlen (const char* ptr) {
    if (ptr[1] & 0x80) {
        return (( ((u2_t)(unsigned char)ptr[2]) << 8) | ((u2_t)(unsigned char)ptr[3])) + 4;
    } else {
        return (unsigned char)ptr[1] + 2;
    }
}

#define URI_BUF_SZ 256   /* sys_uri 的 tc/cups uri 静态缓冲尺寸 */

/* sys_uri：返回对应 cred_cat 的 uri 文件内容（去尾空白）。
 * cups_update_info 在同一 POST 同时引用 CUPS 与 TC 的 uri 指针，故两者
 * 必须各自独立缓冲，不能共用（否则后一次调用覆盖前一次）。 */
str_t sys_uri (int cred_cat, int cred_set) {
    (void)cred_set;
    static char uri_tc[URI_BUF_SZ];
    static char uri_cups[URI_BUF_SZ];
    char* uri;
    const char* path;
    if (cred_cat == SYS_CRED_TC)        { uri = uri_tc;   path = SPIFFS_BASE "tc.uri";   }
    else if (cred_cat == SYS_CRED_CUPS) { uri = uri_cups; path = SPIFFS_BASE "cups.uri"; }
    else return NULL;
    FILE* f = fopen(path, "r");
    if (!f) return NULL;
    size_t n = fread(uri, 1, URI_BUF_SZ - 1, f);
    fclose(f);
    uri[n] = 0;
    while (n && (uri[n-1] == '\n' || uri[n-1] == '\r' || uri[n-1] == ' ')) uri[--n] = 0;
    return n ? uri : NULL;
}

/* 文件存在且非空 → 返回字节数；不存在 / 空 / 无法 stat → 返回 0（视为缺失）。
 * 对齐上游 sys.c 的 sizeFile()：空文件（sz==0）按缺失处理。 */
static int cred_file_size (str_t fn) {
    struct stat st;
    if (stat(fn, &st) != 0) return 0;
    return (int)st.st_size;
}

/* sys_cred：把 TRUST/MYCERT/MYKEY 的"文件名"交给 net.c；elemslen 置 0 表示 elems[i]
 * 为文件路径（net.c 据此调 sys_readFile 读内容）。返回 SYS_AUTH_* 鉴权等级。
 *
 * Task 3：按文件存在性派生 auth level，移植上游 sys.c:sys_cred() 的判定规则
 * （区别：上游用 configFilename 缓冲，我们用固定 SPIFFS 文件名）：
 *   - tc.trust 缺失/空            → SYS_AUTH_NONE   （无 CA，TLS 无从校验）
 *   - 有 trust、无 cert、有 key   → SYS_AUTH_TOKEN  （tc.key 是 token，非 PEM 私钥）
 *   - 有 trust、cert/key 任一缺失 → SYS_AUTH_SERVER （仅校验服务器证书）
 *   - 有 trust + cert + key       → SYS_AUTH_BOTH   （真 client 证书双向认证）
 * TTN 部署：tc.trust + tc.key 存在、tc.crt 空 → SYS_AUTH_TOKEN，net.c 的
 * conn_setup_tls() 据此 sys_readFile(tc.key) 把内容作 Authorization 头注入。
 *
 * 缺失的元素其 elems[i] 置 NULL（与上游一致：trust 必有、cert/key 可缺），
 * 这样 net.c/tls.c 不会对不存在的文件做 sys_readFile。 */
int sys_cred (int cred_cat, int cred_set, str_t* elems, int* elemslen) {
    (void)cred_set;
    for (int i = 0; i < SYS_CRED_NELEMS; i++) { elems[i] = NULL; elemslen[i] = 0; }
    if (cred_cat != SYS_CRED_TC && cred_cat != SYS_CRED_CUPS) {
        return SYS_AUTH_NONE;
    }
    str_t* files = cred_files(cred_cat);
    /* 仅当文件存在且非空时，才把文件名交给 net.c（elemslen=0 表示文件路径模式） */
    int have_trust = cred_file_size(files[SYS_CRED_TRUST])  > 0;
    int have_cert  = cred_file_size(files[SYS_CRED_MYCERT]) > 0;
    int have_key   = cred_file_size(files[SYS_CRED_MYKEY])  > 0;
    if (have_trust) elems[SYS_CRED_TRUST]  = files[SYS_CRED_TRUST];
    if (have_cert)  elems[SYS_CRED_MYCERT] = files[SYS_CRED_MYCERT];
    if (have_key)   elems[SYS_CRED_MYKEY]  = files[SYS_CRED_MYKEY];

    if (!have_trust)               return SYS_AUTH_NONE;
    if (!have_cert && have_key)    return SYS_AUTH_TOKEN;   /* TTN：trust + token */
    if (!have_cert || !have_key)   return SYS_AUTH_SERVER;  /* 仅服务器证书校验 */
    return SYS_AUTH_BOTH;                                   /* 双向客户端证书 */
}

str_t sys_credcat2str (int cred_cat) { return cred_cat == SYS_CRED_TC ? "tc" : "cups"; }
str_t sys_credset2str (int cred_set) { (void)cred_set; return "reg"; }

void sys_credStart (int cred_cat, int len) {
    (void)cred_cat;
    free(s_pendData);
    s_pendData = malloc((size_t)len + 1);   /* +1 给 credComplete 的结尾 NUL */
}

void sys_credWrite (int cred_cat, u1_t* data, int off, int len) {
    if (!s_pendData) return;
    memcpy(s_pendData + off, data, (size_t)len);
    s_updateState |= 1u << cred_cat;
}

void sys_credComplete (int cred_cat, int len) {
    if (!s_pendData) return;
    s_pendData[len] = 0;
    char* data[SYS_CRED_NELEMS];
    int   datalen[SYS_CRED_NELEMS];
    u4_t to, co, ko, tl, cl, kl;

    /* Trust：必须是 ASN.1 SEQUENCE */
    if (!ASN1_ISSEQ(s_pendData)) {
        ESP_LOGE(SYSTAG, "credComplete(%s): ASN.1 SEQ expected for trust (0x%02x)",
                 sys_credcat2str(cred_cat), (unsigned char)s_pendData[0]);
        goto parsing_failed;
    }
    to = 0;
    tl = asn1_seqlen(s_pendData + to);

    /* Client cert：0x00 表示无证书；否则 ASN.1 SEQ */
    co = to + tl;
    if (s_pendData[co] == 0x00) {
        cl = 0;
        ko = co + 4;
    } else {
        if (!ASN1_ISSEQ(s_pendData + co)) {
            ESP_LOGE(SYSTAG, "credComplete(%s): ASN.1 SEQ expected for cert (0x%02x)",
                     sys_credcat2str(cred_cat), (unsigned char)s_pendData[co]);
            goto parsing_failed;
        }
        cl = asn1_seqlen(s_pendData + co);
        ko = co + cl;
    }
    if (ko > (u4_t)len) {
        ESP_LOGE(SYSTAG, "credComplete(%s): expecting more data (key_off=%u total=%d)",
                 sys_credcat2str(cred_cat), ko, len);
        goto parsing_failed;
    }

    /* Key：ASN.1 SEQ（DER 私钥）/ 0x00（无）/ 其它（token，取剩余全部） */
    if (ASN1_ISSEQ(&s_pendData[ko])) {
        kl = asn1_seqlen(s_pendData + ko);
    } else if (s_pendData[ko] == 0x00) {
        kl = 0;
    } else {
        kl = (u4_t)len - ko;
    }

    data[SYS_CRED_TRUST]  = s_pendData + to; datalen[SYS_CRED_TRUST]  = (int)tl;
    data[SYS_CRED_MYCERT] = s_pendData + co; datalen[SYS_CRED_MYCERT] = (int)cl;
    data[SYS_CRED_MYKEY]  = s_pendData + ko; datalen[SYS_CRED_MYKEY]  = (int)kl;

    if (tl + cl + kl > (u4_t)len) {
        ESP_LOGE(SYSTAG, "credComplete(%s): lengths do not align seg=%d parsed=%u. Ignoring.",
                 sys_credcat2str(cred_cat), len, tl + cl + kl);
        goto parsing_failed;
    }

    /* 三段各写 .tmp（缺失段建空文件，commit 时统一 rename） */
    for (int ext = SYS_CRED_TRUST; ext < SYS_CRED_NELEMS; ext++) {
        char path[64];
        cred_path(path, sizeof(path), cred_cat, ext, 1);
        if (!cred_writeFile(path, data[ext], datalen[ext])) {
            ESP_LOGE(SYSTAG, "credComplete(%s): write %s failed", sys_credcat2str(cred_cat), path);
            goto parsing_failed;
        }
    }
    ESP_LOGI(SYSTAG, "credComplete(%s): trust=%u cert=%u key=%u bytes -> .tmp",
             sys_credcat2str(cred_cat), tl, cl, kl);
    free(s_pendData);
    s_pendData = NULL;
    return;

parsing_failed:
    /* 已写的部分 .tmp 残留无害：错误路径不会触发 commit（cups.c 仅在 CUPS_DONE
     * 调 sys_commitConfigUpdate），下次交互开头的 sys_resetConfigUpdate 会清理。 */
    free(s_pendData);
    s_pendData = NULL;
}

void sys_backupConfig (int cred_cat) { (void)cred_cat; }

/* sys_saveUri：URI 直写永久路径（cups.uri/tc.uri），非事务——与凭据三件套
 * （trust/crt/key 走 .tmp + commit）不同。CUPS 同批下发的 uri+cred 由 server
 * 保证一致，故 URI 立即生效、不需 commit、不设 s_updateState 位（见 spec §5）。
 * 写失败仅记 ERROR：保留旧 URI，下次 CUPS check-in（RESYNC_INTV）自动重试。 */
void sys_saveUri (int cred_cat, str_t uri) {
    const char* path = (cred_cat == SYS_CRED_CUPS) ? SPIFFS_BASE "cups.uri" : SPIFFS_BASE "tc.uri";
    if (!cred_writeFile(path, uri, (int)strlen(uri)))
        ESP_LOGE(SYSTAG, "saveUri(%s): write %s failed", sys_credcat2str(cred_cat), path);
}

/* 对 trust/crt/key 三文件顺序 crc32；缺失/空文件按 4 字节 0 计入
 * （须与服务端算法一致，移植上游 sys.c）。POST 里报给 CUPS 判断是否需轮转。 */
u4_t sys_crcCred (int cred_cat, int cred_set) {
    (void)cred_set;
    u4_t crc = 0;
    str_t* files = cred_files(cred_cat);
    for (int ext = SYS_CRED_TRUST; ext < SYS_CRED_NELEMS; ext++) {
        dbuf_t d = sys_readFile(files[ext]);
        if (d.buf && d.bufsize != 0) {
            crc = rt_crc32(crc, d.buf, d.bufsize);
        } else {
            u1_t z[4] = {0, 0, 0, 0};
            crc = rt_crc32(crc, z, 4);
        }
        if (d.buf) free(d.buf);
    }
    return crc;
}

/* s2e_handleCommands：平台特定下行命令钩子（上游完整实现在 src-linux/commands.c，
 * 那里也只是 switch default 返回 0）。ESP32 无额外平台命令，照搬上游空壳：
 * 返回 0 表示 msgtype 未被处理（s2e.c 据此报 "Unknown msgtype"）。 */
int s2e_handleCommands (ujcrc_t msgtype, s2ctx_t* s2ctx, ujdec_t* D) {
    (void)msgtype; (void)s2ctx; (void)D;
    return 0;
}

/* ---------- 网络辅助 ---------- */

void sys_keepAlive (int fd) {
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
}

/* ---------- 平台回调 stub：固件升级 / web / 远程 shell / 签名 / GPS（CUPS 引擎已由 vendored cups.c 提供，非此处） ---------- */
void sys_updateStart  (int len) { (void)len; }
void sys_updateWrite  (u1_t* data, int off, int len) { (void)data; (void)off; (void)len; }
int  sys_updateCommit (int len) { (void)len; return 0; }
/* 删所有类别的 .tmp 凭据（放弃未提交的更新） */
void sys_resetConfigUpdate (void) {
    for (int cat = 0; cat < SYS_CRED_MAX; cat++) {
        for (int ext = SYS_CRED_TRUST; ext < SYS_CRED_NELEMS; ext++) {
            char path[64];
            cred_path(path, sizeof(path), cat, ext, 1);
            remove(path);
        }
    }
    s_updateState = 0;
}

/* 把 updateState 标记类别的 3 个 .tmp 原子 rename 为正式文件（提交更新）。
 * SPIFFS rename 不覆盖已存在目标，故先 remove(perm) 再 rename。 */
void sys_commitConfigUpdate (void) {
    for (int cat = 0; cat < SYS_CRED_MAX; cat++) {
        if (!(s_updateState & (1u << cat))) continue;
        for (int ext = SYS_CRED_TRUST; ext < SYS_CRED_NELEMS; ext++) {
            char tmp[64], perm[64];
            cred_path(tmp,  sizeof(tmp),  cat, ext, 1);
            cred_path(perm, sizeof(perm), cat, ext, 0);
            remove(perm);
            if (rename(tmp, perm) != 0)
                ESP_LOGE(SYSTAG, "commitConfigUpdate: rename %s->%s failed", tmp, perm);
        }
        ESP_LOGI(SYSTAG, "commitConfigUpdate(%s): credentials committed", sys_credcat2str(cat));
    }
    s_updateState = 0;
}
void sys_runUpdate (void) {}
void sys_abortUpdate (void) {}
void sys_iniWeb (void) {}
void sys_stopWeb (void) {}
int  sys_execCommand (ustime_t max_wait, str_t* argv) { (void)max_wait; (void)argv; return 0; }
/* sys_sigKey：读可选 /spiffs/sig-<id>.key（必须正好 64 字节裸 P-256 公钥 X‖Y）。
 * 文件级静态缓冲：cups.c 取回后立即使用、随后 sys_sigKey(-1) 释放（本实现无堆，空操作）。
 * cups_verifySig 要求 bufsize==64，否则跳过该 key。 */
static u1_t s_sigkey_buf[64];
dbuf_t sys_sigKey (int key_id) {
    if (key_id < 0) return (dbuf_t){ .buf = NULL, .bufsize = 0 };  /* 释放信号 */
    char path[40];
    snprintf(path, sizeof(path), SPIFFS_BASE "sig-%d.key", key_id);
    FILE* f = fopen(path, "rb");
    if (!f) return (dbuf_t){ .buf = NULL, .bufsize = 0 };
    size_t n = fread(s_sigkey_buf, 1, sizeof(s_sigkey_buf), f);
    u1_t extra;
    int overlong = (n == sizeof(s_sigkey_buf)) && (fread(&extra, 1, 1, f) == 1);
    fclose(f);
    if (n != sizeof(s_sigkey_buf) || overlong) return (dbuf_t){ .buf = NULL, .bufsize = 0 };
    return (dbuf_t){ .buf = (char*)s_sigkey_buf, .bufsize = (doff_t)n };
}

/* sys_crcSigkey：对该 key 的公钥做 crc32；无 key 返回 0（POST keys[] 循环据此收尾）。 */
u4_t sys_crcSigkey (int key_id) {
    dbuf_t data = sys_sigKey(key_id);
    u4_t crc = 0;
    if (data.buf) crc = rt_crc32(crc, data.buf, data.bufsize);
    return crc;
}
int  sys_getLatLon (double* lat, double* lon) { (void)lat; (void)lon; return 0; }
