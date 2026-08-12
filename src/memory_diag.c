#include "memory_diag.h"

#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "memory_diag";

void memory_diag_log(const char *stage)
{
    ESP_LOGI(TAG,
             "stage=%s internal_free=%u internal_largest=%u internal_min=%u psram_free=%u",
             stage ? stage : "unknown",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}
