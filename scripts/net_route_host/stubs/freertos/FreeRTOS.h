#pragma once

typedef int BaseType_t;
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(lock) ((void)(lock))
#define portEXIT_CRITICAL(lock) ((void)(lock))
#define configASSERT(x) do { if (!(x)) { abort(); } } while (0)

#include <stdlib.h>
