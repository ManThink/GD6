#include "uplink_driver.h"
#include <string.h>
#include "parson.h"
#include "esp_log.h"

static const char *TAG = "uplink_driver";

const char *uplink_driver_str(uplink_driver_t d) {
    return d == UPLINK_STATION ? "station" : "pktfwd";
}

uplink_driver_t uplink_driver_parse(const char *s) {
    if (s && strcmp(s, "station") == 0) return UPLINK_STATION;
    return UPLINK_PKTFWD;   /* 含 "pktfwd"、NULL、非法值 */
}

uplink_driver_t uplink_driver_get(void) {
    JSON_Value *root = json_parse_file_with_comments("/spiffs/global_conf.json");
    if (!root) {
        ESP_LOGW(TAG, "global_conf.json parse failed; default pktfwd");
        return UPLINK_PKTFWD;
    }
    JSON_Object *o = json_value_get_object(root);
    const char *s = o ? json_object_get_string(o, "uplink_driver") : NULL;
    uplink_driver_t d = uplink_driver_parse(s);
    json_value_free(root);
    return d;
}
