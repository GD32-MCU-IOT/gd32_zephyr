/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_SOC_GD_GD32VW55X_GD32_HEAP_H_
#define ZEPHYR_SOC_GD_GD32VW55X_GD32_HEAP_H_

#include <stddef.h>
#include <stdint.h>

void *gd32_heap_alloc(size_t align, size_t size);
void *gd32_heap_calloc(size_t nmemb, size_t size);
void *gd32_heap_realloc(void *ptr, size_t size);
void gd32_heap_free(void *ptr);
void gd32_heap_add_region(uintptr_t start, size_t size);
int gd32_heap_stats(size_t *total, size_t *free_sz, size_t *min_free);

#endif /* ZEPHYR_SOC_GD_GD32VW55X_GD32_HEAP_H_ */
