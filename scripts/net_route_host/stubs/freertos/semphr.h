#pragma once

#include "freertos/FreeRTOS.h"

typedef int StaticSemaphore_t;
typedef void *SemaphoreHandle_t;

#define portMAX_DELAY 0
#define pdTRUE 1

static inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *storage)
{
    (void)storage;
    return (SemaphoreHandle_t)1;
}

static inline BaseType_t xSemaphoreTake(SemaphoreHandle_t mutex, int ticks)
{
    (void)mutex;
    (void)ticks;
    return pdTRUE;
}

static inline BaseType_t xSemaphoreGive(SemaphoreHandle_t mutex)
{
    (void)mutex;
    return pdTRUE;
}
