#include "json_memory.h"

#include <stddef.h>

#include "esp_heap_caps.h"
#include "parson.h"

static void *json_psram_malloc(size_t size)
{
    void *ptr = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ptr == NULL) {
        ptr = heap_caps_malloc(size, MALLOC_CAP_DEFAULT);
    }
    return ptr;
}

static void json_psram_free(void *ptr)
{
    heap_caps_free(ptr);
}

void json_memory_init(void)
{
    json_set_allocation_functions(json_psram_malloc, json_psram_free);
}
