#pragma once

// The CYW43 driver's allocations (cyw43_hci.cpp), as the firmware has no heap

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
void* mite_cyw43_malloc(size_t size);
void mite_cyw43_free(void* block);
#ifdef __cplusplus
}
#endif

#define cyw43_malloc mite_cyw43_malloc
#define cyw43_free   mite_cyw43_free
