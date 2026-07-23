#pragma once

#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

typedef struct {
    char     version[32];
    char     build_date[48];   /* app_desc.date + " " + app_desc.time */
    char     idf_version[32];
    char     running_label[16];
    char     next_label[16];
    uint32_t next_size;
} ota_info_t;

typedef struct ota_session ota_session_t;

esp_err_t ota_get_info(ota_info_t *out);

/* 开会话：定位备用 OTA 分区并 esp_ota_begin。 */
esp_err_t ota_begin(ota_session_t **s);
esp_err_t ota_write(ota_session_t *s, const void *data, size_t len);
/* 结束并激活：esp_ota_end(含校验) + esp_ota_set_boot_partition。
 * version_out 回填新镜像版本（可为 NULL）。无论成功失败均释放 s。 */
esp_err_t ota_end_and_activate(ota_session_t *s, char *version_out, size_t vlen);
/* 错误路径中止：esp_ota_abort + 释放 s。 */
void ota_abort_session(ota_session_t *s);
