/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * GD32VW55x system heap, built for every application on this SoC.
 *
 * Instead of a fixed CONFIG_HEAP_MEM_POOL_SIZE pool, the main heap spans all
 * sram0 left after the linked image (_end .. end of sram0), the same "heap
 * eats the rest" policy as the vendor SDK. Extra regions (e.g. the top 32 KiB
 * at 0x20048000 handed over by the vendor WiFi stack) can be added at runtime.
 *
 * Every block carries its owning k_heap pointer just below the returned
 * address, as in kernel/mempool.c, so the kernel's k_free() and
 * gd32_heap_free() are interchangeable. Provides the k_malloc() family
 * (mempool.c omits it when K_HEAP_MEM_POOL_SIZE == 0) and routes mbedTLS
 * calloc/free here.
 */

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/sys/util.h>
#include <zephyr/sys/sys_heap.h>
#include <zephyr/sys/math_extras.h>
#include <string.h>

#include "gd32_heap.h"

#if defined(CONFIG_SYS_HEAP_RUNTIME_STATS) && defined(CONFIG_SHELL)
#include <zephyr/shell/shell.h>
#endif

#define GD32_EXTRA_HEAP_MAX 2

struct gd32_extra_heap {
	struct k_heap heap;
	uintptr_t start;
	size_t size;
};

static struct gd32_extra_heap gd32_extra_heaps[GD32_EXTRA_HEAP_MAX];
static uint32_t gd32_extra_heap_count;

extern char _end[];

static struct k_heap gd32_main_heap;
static bool gd32_main_heap_ready;

static int gd32_main_heap_init(void)
{
	uintptr_t start = ROUND_UP((uintptr_t)_end, sizeof(double));
	uintptr_t end = (uintptr_t)CONFIG_SRAM_BASE_ADDRESS + (uintptr_t)CONFIG_SRAM_SIZE * 1024U;

	if (end <= start) {
		/* Asserts may be compiled out: stay un-ready rather than build a corrupt heap. */
		__ASSERT_NO_MSG(false);
		return 0;
	}
	k_heap_init(&gd32_main_heap, (void *)start, end - start);
	gd32_main_heap_ready = true;
	return 0;
}
SYS_INIT(gd32_main_heap_init, PRE_KERNEL_1, 0);

void *gd32_heap_alloc(size_t align, size_t size)
{
	struct k_heap **heap_ref;
	size_t __align;
	void *mem;

	if (size_add_overflow(size, sizeof(heap_ref), &size)) {
		return NULL;
	}

	/* Rewind bit, same trick as z_alloc_helper() in kernel/mempool.c. */
	__align = align | sizeof(heap_ref);

	for (int32_t i = -1; i < (int32_t)gd32_extra_heap_count; i++) {
		struct k_heap *heap = (i < 0) ? &gd32_main_heap : &gd32_extra_heaps[i].heap;
		k_spinlock_key_t key;

		if ((i < 0) && !gd32_main_heap_ready) {
			continue;
		}
		key = k_spin_lock(&heap->lock);
		if (align == 0U) {
			mem = sys_heap_noalign_alloc(&heap->heap, __align, size);
		} else {
			mem = sys_heap_aligned_alloc(&heap->heap, __align, size);
		}
		k_spin_unlock(&heap->lock, key);

		if (mem != NULL) {
			heap_ref = mem;
			*heap_ref = heap;
			return (void *)(++heap_ref);
		}
	}
	return NULL;
}

/* Same as k_free(); kept local so it does not depend on CONFIG_KERNEL_MEM_POOL. */
void gd32_heap_free(void *ptr)
{
	struct k_heap **heap_ref;

	if (ptr == NULL) {
		return;
	}
	heap_ref = ptr;
	--heap_ref;
	k_heap_free(*heap_ref, heap_ref);
}

void *gd32_heap_calloc(size_t nmemb, size_t size)
{
	void *ret;
	size_t bounds;

	if (size_mul_overflow(nmemb, size, &bounds)) {
		return NULL;
	}
	ret = gd32_heap_alloc(0U, bounds);
	if (ret != NULL) {
		(void)memset(ret, 0, bounds);
	}
	return ret;
}

/* Same as k_realloc(): alignment is not preserved. */
void *gd32_heap_realloc(void *ptr, size_t size)
{
	struct k_heap *heap, **heap_ref;
	k_spinlock_key_t key;
	void *ret;

	if (size == 0U) {
		gd32_heap_free(ptr);
		return NULL;
	}
	if (ptr == NULL) {
		return gd32_heap_alloc(0U, size);
	}
	heap_ref = ptr;
	ptr = --heap_ref;
	heap = *heap_ref;

	if (size_add_overflow(size, sizeof(heap_ref), &size)) {
		return NULL;
	}
	key = k_spin_lock(&heap->lock);
	ret = sys_heap_realloc(&heap->heap, ptr, size);
	k_spin_unlock(&heap->lock, key);
	if (ret != NULL) {
		heap_ref = ret;
		ret = ++heap_ref;
	}
	return ret;
}

void gd32_heap_add_region(uintptr_t start, size_t size)
{
	struct gd32_extra_heap *h;

	for (uint32_t i = 0; i < gd32_extra_heap_count; i++) {
		if (gd32_extra_heaps[i].start == start) {
			return;
		}
	}

	if (gd32_extra_heap_count >= GD32_EXTRA_HEAP_MAX) {
		return;
	}

	h = &gd32_extra_heaps[gd32_extra_heap_count];
	h->start = start;
	h->size = size;
	k_heap_init(&h->heap, (void *)h->start, h->size);
	gd32_extra_heap_count++;
}

#if defined(CONFIG_KERNEL_MEM_POOL) && (K_HEAP_MEM_POOL_SIZE == 0)

void *k_aligned_alloc(size_t align, size_t size)
{
	return gd32_heap_alloc(align, size);
}

void *k_malloc(size_t size)
{
	return gd32_heap_alloc(0U, size);
}

void *k_calloc(size_t nmemb, size_t size)
{
	return gd32_heap_calloc(nmemb, size);
}

void *k_realloc(void *ptr, size_t size)
{
	return gd32_heap_realloc(ptr, size);
}

#endif /* CONFIG_KERNEL_MEM_POOL && K_HEAP_MEM_POOL_SIZE == 0 */

#if defined(CONFIG_MBEDTLS) && !defined(CONFIG_MBEDTLS_ENABLE_HEAP)
#include <mbedtls/platform.h>

/* libc malloc arena is 0 here; must run before _mbedtls_init() (POST_KERNEL). */
static int gd32_mbedtls_heap_init(void)
{
	mbedtls_platform_set_calloc_free(gd32_heap_calloc, gd32_heap_free);
	return 0;
}
SYS_INIT(gd32_mbedtls_heap_init, PRE_KERNEL_1, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);
#endif

#ifdef CONFIG_SYS_HEAP_RUNTIME_STATS
static void gd32_heap_stats_add(struct k_heap *heap, size_t *t, size_t *f, size_t *m)
{
	struct sys_memory_stats stats;

	if (sys_heap_runtime_stats_get(&heap->heap, &stats) == 0) {
		*t += stats.free_bytes + stats.allocated_bytes;
		*f += stats.free_bytes;
		*m += stats.free_bytes + stats.allocated_bytes - stats.max_allocated_bytes;
	}
}
#endif

/* Aggregated over main + extra heaps; -1 without CONFIG_SYS_HEAP_RUNTIME_STATS. */
int gd32_heap_stats(size_t *total, size_t *free_sz, size_t *min_free)
{
#ifdef CONFIG_SYS_HEAP_RUNTIME_STATS
	size_t t = 0, f = 0, m = 0;

	if (gd32_main_heap_ready) {
		gd32_heap_stats_add(&gd32_main_heap, &t, &f, &m);
	}
	for (uint32_t i = 0; i < gd32_extra_heap_count; i++) {
		gd32_heap_stats_add(&gd32_extra_heaps[i].heap, &t, &f, &m);
	}
	if (t == 0) {
		return -1;
	}
	*total = t;
	*free_sz = f;
	*min_free = m;
	return 0;
#else
	ARG_UNUSED(total);
	ARG_UNUSED(free_sz);
	ARG_UNUSED(min_free);
	return -1;
#endif
}

#if defined(CONFIG_SYS_HEAP_RUNTIME_STATS) && defined(CONFIG_SHELL)
static int cmd_gd32_heap(const struct shell *sh, size_t argc, char **argv)
{
	struct sys_memory_stats stats;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	if (gd32_main_heap_ready && sys_heap_runtime_stats_get(&gd32_main_heap.heap, &stats) == 0) {
		shell_print(sh, "main  heap (rest-of-SRAM): size %6u  free %6u  min free ever %6u",
			    stats.free_bytes + stats.allocated_bytes, stats.free_bytes,
			    stats.free_bytes + stats.allocated_bytes - stats.max_allocated_bytes);
	}
	for (uint32_t i = 0; i < gd32_extra_heap_count; i++) {
		struct gd32_extra_heap *h = &gd32_extra_heaps[i];

		if (sys_heap_runtime_stats_get(&h->heap.heap, &stats) == 0) {
			shell_print(sh, "extra heap @0x%08x: size %6u  free %6u  min free ever %6u",
				    (unsigned int)h->start,
				    stats.free_bytes + stats.allocated_bytes, stats.free_bytes,
				    stats.free_bytes + stats.allocated_bytes -
					    stats.max_allocated_bytes);
		}
	}
	return 0;
}

SHELL_CMD_REGISTER(gd32_heap, NULL, "GD32 heap usage (free / min-free watermark)", cmd_gd32_heap);
#endif
