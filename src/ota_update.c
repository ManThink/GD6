#include "ota_update.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"

static const char *TAG = "ota";

struct ota_session {
    esp_ota_handle_t       handle;
    const esp_partition_t *part;
};

esp_err_t ota_get_info(ota_info_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));

    const esp_app_desc_t *d = esp_app_get_description();
    if (d) {
        strncpy(out->version, d->version, sizeof(out->version) - 1);
        snprintf(out->build_date, sizeof(out->build_date), "%s %s", d->date, d->time);
        strncpy(out->idf_version, d->idf_ver, sizeof(out->idf_version) - 1);
    }
    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *nxt = esp_ota_get_next_update_partition(NULL);
    if (run) strncpy(out->running_label, run->label, sizeof(out->running_label) - 1);
    if (nxt) {
        strncpy(out->next_label, nxt->label, sizeof(out->next_label) - 1);
        out->next_size = nxt->size;
    }
    return ESP_OK;
}

esp_err_t ota_begin(ota_session_t **s)
{
    if (!s) return ESP_ERR_INVALID_ARG;
    const esp_partition_t *nxt = esp_ota_get_next_update_partition(NULL);
    if (!nxt) return ESP_FAIL;
    ota_session_t *sess = calloc(1, sizeof(*sess));
    if (!sess) return ESP_ERR_NO_MEM;
    sess->part = nxt;
    esp_err_t e = esp_ota_begin(nxt, OTA_SIZE_UNKNOWN, &sess->handle);
    if (e != ESP_OK) { free(sess); return e; }
    *s = sess;
    ESP_LOGI(TAG, "OTA begin -> partition %s (%u bytes)", nxt->label, (unsigned)nxt->size);
    return ESP_OK;
}

esp_err_t ota_write(ota_session_t *s, const void *data, size_t len)
{
    if (!s) return ESP_ERR_INVALID_STATE;
    return esp_ota_write(s->handle, data, len);
}

esp_err_t ota_end_and_activate(ota_session_t *s, char *version_out, size_t vlen)
{
    if (!s) return ESP_ERR_INVALID_STATE;
    esp_err_t e = esp_ota_end(s->handle);   /* 校验镜像 magic / SHA256 */
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_end: %s", esp_err_to_name(e));
        free(s);
        return e;
    }
    if (version_out && vlen) {
        esp_app_desc_t d;
        if (esp_ota_get_partition_description(s->part, &d) == ESP_OK) {
            strncpy(version_out, d.version, vlen - 1);
            version_out[vlen - 1] = '\0';
        }
    }
    e = esp_ota_set_boot_partition(s->part);
    if (e != ESP_OK) ESP_LOGE(TAG, "set_boot_partition: %s", esp_err_to_name(e));
    free(s);
    return e;
}

void ota_abort_session(ota_session_t *s)
{
    if (!s) return;
    esp_ota_abort(s->handle);
    free(s);
}
