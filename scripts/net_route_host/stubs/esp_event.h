#pragma once

#include <stdint.h>
#include "esp_err.h"

typedef const char *esp_event_base_t;
typedef int32_t esp_event_id_t;
typedef void (*esp_event_handler_t)(void *arg, esp_event_base_t base,
                                    int32_t id, void *data);

extern const char *IP_EVENT;

#define IP_EVENT_ETH_GOT_IP   1
#define IP_EVENT_ETH_LOST_IP  2
#define IP_EVENT_STA_GOT_IP   3

esp_err_t esp_event_handler_register(esp_event_base_t event_base,
                                     int32_t event_id,
                                     esp_event_handler_t event_handler,
                                     void *event_handler_arg);
