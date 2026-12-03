/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Zephyr implementation of the `sys_*` OS-abstraction contract shared by the
 * prebuilt GD32VW55x WiFi (MSDK/lib/libwifi.a and friends, see
 * macsw/import/rtos_import.h) and Bluetooth (MSDK/lib/libble_*.a, see
 * blesw/src/export/ble_export.h's `ble_os_api_t`) libraries. Kept here (SoC
 * layer) instead of under drivers/wifi or drivers/bluetooth so exactly one
 * copy of each symbol exists no matter which of the two is enabled -- do not
 * duplicate this file, and do not rename/reorder the sys_* signatures.
 *
 * sys_malloc() and friends use the SoC heap in gd32_heap.c (shared with
 * k_malloc()), so sys_mfree()/k_free() are interchangeable.
 */

#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/util.h>
#include <zephyr/sys/printk.h>
#include <string.h>

#include "gd32_heap.h"

/* Vendor ABI contract -- declares _sema/_mutex/_queue/_task/_timer and the
 * exact sys_* prototypes the prebuilt libwifi.a/libwpas.a expect.
 */
#include <rtos_import.h>

/* With PLATFORM_OS_ZEPHYR the vendor wrapper_os_config.h already expresses
 * task priorities in Zephyr numeric form (smaller value = higher priority).
 * Follow the SDK's own wrapper_zephyr.c: clamp into the application priority
 * range and pass through to k_thread_create(), instead of remapping again.
 */

struct gd32_task_wrapper {
	struct k_thread thread;
	k_tid_t tid;
	struct k_msgq msgq;
	void *msgq_buf;
	struct k_sem notify;
	wlan_task_func_t func;
	void *ctx;
	bool dynamic_stack;
	k_thread_stack_t *stack;
};

struct gd32_timer_wrapper {
	struct k_timer timer;
	wlan_timer_func_t func;
	void *arg;
};

/* Vendor WiFi tasks are created during gd32_wifi_dev_init() -> wifi_sw_init(),
 * before Zephyr's net_if for this driver exists (gd32_wifi_iface_init() runs
 * later in net init). Create them suspended and start them from
 * gd32_rtos_tasks_start_deferred() once the net_if is ready, otherwise a
 * high-priority vendor task can preempt the init thread at the first
 * irq_unlock() and touch a NULL iface.
 */
#define GD32_WIFI_DEFERRED_TASKS_MAX 8
static struct gd32_task_wrapper *gd32_deferred_tasks[GD32_WIFI_DEFERRED_TASKS_MAX];
static uint32_t gd32_deferred_count;
static bool gd32_wifi_tasks_start_immediately;

static unsigned int critical_key;
static int critical_nesting;
static struct k_spinlock critical_lock;

void *sys_malloc(size_t size)
{
	return gd32_heap_alloc(0U, size);
}

void *sys_calloc(size_t count, size_t size)
{
	return gd32_heap_calloc(count, size);
}

void *sys_realloc(void *mem, size_t size)
{
	return gd32_heap_realloc(mem, size);
}

void sys_mfree(void *ptr)
{
	gd32_heap_free(ptr);
}

void sys_memcpy(void *des, const void *src, uint32_t n)
{
	memcpy(des, src, n);
}

int32_t sys_memcmp(const void *buf1, const void *buf2, uint32_t count)
{
	return memcmp(buf1, buf2, count);
}

void sys_memset(void *s, uint8_t c, uint32_t count)
{
	memset(s, c, count);
}

void sys_memmove(void *des, const void *src, uint32_t n)
{
	memmove(des, src, n);
}

int32_t sys_sema_init(_sema *sema, int32_t init_val)
{
	return sys_sema_init_ext(sema, /* max_count (0 == binary in vendor API) */ 0, init_val);
}

int32_t sys_sema_init_ext(_sema *sema, int max_count, int init_count)
{
	struct k_sem *sem = sys_malloc(sizeof(*sem));

	if (sem == NULL) {
		return OS_ERROR;
	}

	k_sem_init(sem, init_count, max_count > 0 ? (unsigned int)max_count : K_SEM_MAX_LIMIT);
	*sema = sem;

	return OS_OK;
}

void sys_sema_free(_sema *sema)
{
	if (sema == NULL || *sema == NULL) {
		return;
	}

	sys_mfree(*sema);
	*sema = NULL;
}

void sys_sema_up(_sema *sema)
{
	k_sem_give((struct k_sem *)*sema);
}

void sys_sema_up_from_isr(_sema *sema)
{
	k_sem_give((struct k_sem *)*sema);
}

int32_t sys_sema_down(_sema *sema, uint32_t timeout_ms)
{
	k_timeout_t timeout = (timeout_ms == 0U) ? K_FOREVER : K_MSEC(timeout_ms);
	int ret = k_sem_take((struct k_sem *)*sema, timeout);

	if (ret == 0) {
		return OS_OK;
	}

	return (ret == -EAGAIN) ? OS_TIMEOUT : OS_ERROR;
}

int sys_mutex_init(_mutex *mutex)
{
	struct k_mutex *mtx = sys_malloc(sizeof(*mtx));

	if (mtx == NULL) {
		return OS_ERROR;
	}

	k_mutex_init(mtx);
	*mutex = mtx;

	return OS_OK;
}

void sys_mutex_free(_mutex *mutex)
{
	if (mutex == NULL || *mutex == NULL) {
		return;
	}

	sys_mfree(*mutex);
	*mutex = NULL;
}

int32_t sys_mutex_get(_mutex *mutex)
{
	return (k_mutex_lock((struct k_mutex *)*mutex, K_FOREVER) == 0) ? OS_OK : OS_ERROR;
}

void sys_mutex_put(_mutex *mutex)
{
	k_mutex_unlock((struct k_mutex *)*mutex);
}

uint32_t sys_os_now(bool isr)
{
	ARG_UNUSED(isr);

	return k_uptime_get_32();
}

void sys_ms_sleep(int ms)
{
	k_msleep(ms);
}

void sys_us_delay(uint32_t us)
{
	k_busy_wait(us);
}

void sys_sched_lock(void)
{
	k_sched_lock();
}

void sys_sched_unlock(void)
{
	k_sched_unlock();
}

static void gd32_timer_expiry(struct k_timer *timer)
{
	struct gd32_timer_wrapper *tw = k_timer_user_data_get(timer);

	if (tw->func != NULL) {
		tw->func(tw, tw->arg);
	}
}

void sys_timer_init(_timer *timer, const uint8_t *name, uint32_t delay, uint8_t periodic,
		    wlan_timer_func_t func, void *arg)
{
	ARG_UNUSED(name);

	struct gd32_timer_wrapper *tw = sys_malloc(sizeof(*tw));

	if (tw == NULL) {
		*timer = NULL;
		return;
	}

	tw->func = func;
	tw->arg = arg;
	ARG_UNUSED(delay);
	ARG_UNUSED(periodic);
	k_timer_init(&tw->timer, gd32_timer_expiry, NULL);
	k_timer_user_data_set(&tw->timer, tw);
	*timer = tw;
}

void sys_timer_delete(_timer *timer)
{
	struct gd32_timer_wrapper *tw = *timer;

	if (tw == NULL) {
		return;
	}

	k_timer_stop(&tw->timer);
	sys_mfree(tw);
	*timer = NULL;
}

void sys_timer_start_ext(_timer *timer, uint32_t delay, uint8_t from_isr)
{
	struct gd32_timer_wrapper *tw = *timer;

	ARG_UNUSED(from_isr);
	/* NOTE: vendor call sites always pass the desired period in `delay`;
	 * periodic vs one-shot is not distinguishable at this call, so treat
	 * every (re)start as one-shot and let the caller re-arm it, mirroring
	 * how `sys_timer_pending()` is polled in the reference wrapper.
	 */
	k_timer_start(&tw->timer, K_MSEC(delay), K_NO_WAIT);
}

uint8_t sys_timer_stop(_timer *timer, uint8_t from_isr)
{
	struct gd32_timer_wrapper *tw = *timer;

	ARG_UNUSED(from_isr);
	k_timer_stop(&tw->timer);

	return 0;
}

uint8_t sys_timer_pending(_timer *timer)
{
	struct gd32_timer_wrapper *tw = *timer;

	return k_timer_remaining_get(&tw->timer) > 0 ? 1 : 0;
}

int32_t sys_random_bytes_get(void *dst, uint32_t size)
{
	sys_rand_get(dst, size);

	return OS_OK;
}

uint16_t sys_heap_block_size(void)
{
	return sizeof(void *) * 2U;
}

int32_t sys_free_heap_size(void)
{
	size_t total, free, min_free;

	if (gd32_heap_stats(&total, &free, &min_free) == 0) {
		return (int32_t)free;
	}
	return -1;
}

int32_t sys_min_free_heap_size(void)
{
	size_t total, free, min_free;

	if (gd32_heap_stats(&total, &free, &min_free) == 0) {
		return (int32_t)min_free;
	}
	return -1;
}

void sys_heap_info(int *total_size, int *free_size, int *min_free_size)
{
	size_t total, free, min_free;

	if (gd32_heap_stats(&total, &free, &min_free) == 0) {
		*total_size = (int)total;
		*free_size = (int)free;
		*min_free_size = (int)min_free;
	} else {
		*total_size = 0;
		*free_size = 0;
		*min_free_size = 0;
	}
}

static void gd32_task_trampoline(void *p1, void *p2, void *p3)
{
	struct gd32_task_wrapper *tw = p1;

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	k_thread_custom_data_set(tw);
	tw->func(tw->ctx);

	/* Vendor tasks are not expected to return; delete like sys_task_delete(NULL) would. */
	sys_task_delete(NULL);
}

void *sys_task_create(void *static_tcb, const uint8_t *name, uint32_t *stack_base,
		      uint32_t stack_size, uint32_t queue_size, uint32_t queue_item_size,
		      uint32_t priority, wlan_task_func_t func, void *ctx)
{
	ARG_UNUSED(static_tcb);
	ARG_UNUSED(stack_base);

	struct gd32_task_wrapper *tw = sys_malloc(sizeof(*tw));

	if (tw == NULL) {
		return NULL;
	}

	memset(tw, 0, sizeof(*tw));
	tw->func = func;
	tw->ctx = ctx;
	/* wifi_core_task suspends with sys_task_wait_notification() (a0=-1), so
	 * the notification semaphore must be valid from birth -- the reference
	 * wrapper_zephyr.c also k_sem_init()s it inside sys_task_create(), not
	 * only in sys_task_init_notification(). Taking an uninitialised k_sem made
	 * the core task wedge and starve the shell right after iface_init.
	 */
	k_sem_init(&tw->notify, 0, 1);

	if (queue_size > 0U) {
		tw->msgq_buf = sys_malloc((size_t)queue_size * queue_item_size);
		if (tw->msgq_buf == NULL) {
			sys_mfree(tw);
			return NULL;
		}
		k_msgq_init(&tw->msgq, tw->msgq_buf, queue_item_size, queue_size);
	}

	size_t stack_bytes = (size_t)stack_size * sizeof(uint32_t);

	/* Plain heap buffer: with no MPU/userspace k_thread_stack_alloc() would be
	 * an 8-byte-aligned k_malloc() anyway.
	 */
	tw->stack = sys_malloc(stack_bytes);
	if (tw->stack == NULL) {
		sys_mfree(tw->msgq_buf);
		sys_mfree(tw);
		return NULL;
	}
	tw->dynamic_stack = true;

	int zprio = (int)priority;

	if (zprio < K_HIGHEST_APPLICATION_THREAD_PRIO) {
		zprio = K_HIGHEST_APPLICATION_THREAD_PRIO;
	} else if (zprio > K_LOWEST_APPLICATION_THREAD_PRIO) {
		zprio = K_LOWEST_APPLICATION_THREAD_PRIO;
	}

	/* Create suspended so custom_data is installed before the entry runs, and
	 * so early WiFi tasks cannot preempt before the Zephyr net_if is ready.
	 */
	tw->tid = k_thread_create(&tw->thread, tw->stack, stack_bytes, gd32_task_trampoline, tw,
				  NULL, NULL, zprio, K_FP_REGS, K_FOREVER);
	tw->thread.custom_data = tw;
	k_thread_name_set(tw->tid, (const char *)name);

	if (gd32_wifi_tasks_start_immediately) {
		k_thread_start(&tw->thread);
	} else if (gd32_deferred_count < ARRAY_SIZE(gd32_deferred_tasks)) {
		gd32_deferred_tasks[gd32_deferred_count++] = tw;
	} else {
		/* Fallback: never leave a vendor task permanently suspended. */
		k_thread_start(&tw->thread);
	}

	return tw;
}

void gd32_rtos_tasks_start_deferred(void)
{
	gd32_wifi_tasks_start_immediately = true;

	for (uint32_t i = 0; i < gd32_deferred_count; i++) {
		k_thread_start(&gd32_deferred_tasks[i]->thread);
	}
	gd32_deferred_count = 0;
}

void sys_task_delete(void *task)
{
	struct gd32_task_wrapper *tw = task;

	if (tw == NULL) {
		/* Self-delete: nothing to free from inside the running thread. */
		k_thread_abort(k_current_get());
		return;
	}

	k_thread_abort(tw->tid);
	if (tw->msgq_buf != NULL) {
		k_msgq_purge(&tw->msgq);
		sys_mfree(tw->msgq_buf);
	}
	if (tw->dynamic_stack) {
		sys_mfree(tw->stack);
	}
	sys_mfree(tw);
}

int32_t sys_task_wait(uint32_t timeout_ms, void *msg_ptr)
{
	struct gd32_task_wrapper *tw = k_thread_custom_data_get();
	k_timeout_t timeout = (timeout_ms == 0U) ? K_FOREVER : K_MSEC(timeout_ms);

	if (tw == NULL) {
		return OS_ERROR;
	}

	int ret = k_msgq_get(&tw->msgq, msg_ptr, timeout);

	if (ret == 0) {
		return OS_OK;
	}

	return (ret == -EAGAIN) ? OS_TIMEOUT : OS_ERROR;
}

int32_t sys_task_post(void *receiver_task, void *msg_ptr, uint8_t from_isr)
{
	struct gd32_task_wrapper *tw = receiver_task;

	ARG_UNUSED(from_isr);

	if (tw == NULL) {
		return OS_ERROR;
	}

	return (k_msgq_put(&tw->msgq, msg_ptr, K_NO_WAIT) == 0) ? OS_OK : OS_ERROR;
}

int32_t sys_task_msg_num(void *task, uint8_t from_isr)
{
	struct gd32_task_wrapper *tw = task;

	ARG_UNUSED(from_isr);

	return (tw != NULL) ? (int32_t)k_msgq_num_used_get(&tw->msgq) : 0;
}

uint32_t sys_stack_free_get(void *task)
{
	struct gd32_task_wrapper *tw = task;
	size_t unused = 0;

	if (tw == NULL || k_thread_stack_space_get(tw->tid, &unused) != 0) {
		return 0;
	}

	return (uint32_t)unused;
}

int sys_queue_init(_queue *queue, int32_t queue_size, uint32_t item_size)
{
	struct k_msgq *msgq = sys_malloc(sizeof(*msgq));
	void *buf;

	if (msgq == NULL) {
		return OS_ERROR;
	}

	buf = sys_malloc((size_t)queue_size * item_size);
	if (buf == NULL) {
		sys_mfree(msgq);
		return OS_ERROR;
	}

	k_msgq_init(msgq, buf, item_size, queue_size);
	*queue = msgq;

	return OS_OK;
}

void sys_queue_free(_queue *queue)
{
	struct k_msgq *msgq = *queue;

	if (msgq == NULL) {
		return;
	}

	sys_mfree(msgq->buffer_start);
	sys_mfree(msgq);
	*queue = NULL;
}

int sys_queue_write(_queue *queue, void *msg, int timeout, bool isr)
{
	k_timeout_t t = (timeout < 0) ? K_FOREVER : K_MSEC(timeout);

	ARG_UNUSED(isr);

	return (k_msgq_put((struct k_msgq *)*queue, msg, t) == 0) ? OS_OK : OS_ERROR;
}

int sys_queue_read(_queue *queue, void *msg, int timeout, bool isr)
{
	k_timeout_t t = (timeout < 0) ? K_FOREVER : K_MSEC(timeout);

	ARG_UNUSED(isr);

	return (k_msgq_get((struct k_msgq *)*queue, msg, t) == 0) ? OS_OK : OS_ERROR;
}

bool sys_queue_is_empty(_queue *queue)
{
	return k_msgq_num_used_get((struct k_msgq *)*queue) == 0;
}

int sys_queue_cnt(_queue *queue)
{
	return (int)k_msgq_num_used_get((struct k_msgq *)*queue);
}

void sys_task_notify(void *task, bool isr)
{
	struct gd32_task_wrapper *tw = task;

	ARG_UNUSED(isr);
	k_sem_give(&tw->notify);
}

int sys_task_init_notification(void *task)
{
	struct gd32_task_wrapper *tw = task;

	if (tw == NULL) {
		return OS_ERROR;
	}

	k_sem_init(&tw->notify, 0, 1);

	return OS_OK;
}

int sys_task_wait_notification(int timeout)
{
	struct gd32_task_wrapper *tw = k_thread_custom_data_get();
	k_timeout_t t = (timeout < 0) ? K_FOREVER : K_MSEC(timeout);

	if (tw == NULL) {
		return OS_ERROR;
	}

	return (k_sem_take(&tw->notify, t) == 0) ? OS_OK : OS_TIMEOUT;
}

_task sys_current_task_handle_get(void)
{
	return k_thread_custom_data_get();
}

uint32_t sys_in_critical(void)
{
	return critical_nesting > 0;
}

void sys_enter_critical(void)
{
	k_spinlock_key_t key = k_spin_lock(&critical_lock);

	if (critical_nesting == 0) {
		critical_key = irq_lock();
	}
	critical_nesting++;
	k_spin_unlock(&critical_lock, key);
}

void sys_exit_critical(void)
{
	k_spinlock_key_t key = k_spin_lock(&critical_lock);

	if (--critical_nesting <= 0) {
		critical_nesting = 0;
		irq_unlock(critical_key);
	}
	k_spin_unlock(&critical_lock, key);
}

/* ---------------------------------------------------------------------------
 * Additions below mirror the semantics of the SDK's own reference port
 * (MSDK/rtos/rtos_wrapper/wrapper_zephyr.c).
 */

uint32_t sys_current_time_get(void)
{
	return k_uptime_get_32();
}

void sys_yield(void)
{
	k_yield();
}

int32_t sys_queue_post(_queue *queue, void *msg)
{
	struct k_msgq *q = (struct k_msgq *)*queue;

	if (q == NULL) {
		return OS_ERROR;
	}

	return (k_msgq_put(q, msg, K_NO_WAIT) == 0) ? OS_OK : OS_ERROR;
}

int32_t sys_queue_post_with_timeout(_queue *queue, void *msg, int32_t timeout_ms)
{
	struct k_msgq *q = (struct k_msgq *)*queue;
	k_timeout_t t;

	if (q == NULL) {
		return OS_ERROR;
	}

	t = (timeout_ms < 0) ? K_FOREVER : K_MSEC(timeout_ms);
	return (k_msgq_put(q, msg, t) == 0) ? OS_OK : OS_ERROR;
}

int32_t sys_queue_fetch(_queue *queue, void *msg, uint32_t timeout_ms, uint8_t is_blocking)
{
	struct k_msgq *q = (struct k_msgq *)*queue;
	k_timeout_t t;

	if (q == NULL) {
		return OS_ERROR;
	}

	if (!is_blocking) {
		t = K_NO_WAIT;
	} else {
		/* wrapper_os.h: for a blocking fetch, timeout_ms == 0 means forever
		 * (see wrapper_zephyr.c:sys_blocking_2_ktimeout). Mapping 0 to
		 * K_MSEC(0) here made vendor tasks spin instead of block.
		 */
		t = (timeout_ms == 0U) ? K_FOREVER : K_MSEC(timeout_ms);
	}

	return (k_msgq_get(q, msg, t) == 0) ? OS_OK : OS_TIMEOUT;
}

/* rand()/srand() for libwifi.a (rc.c rate control). The minimal libc only
 * compiles its rand.c when CONFIG_MINIMAL_LIBC_NON_REENTRANT_FUNCTIONS=y, and
 * even then the archive member can be missed because the vendor libraries are
 * scanned after libc on the link line. Provide a self-contained LCG here; the
 * libc copy stays in its archive unused. Same algorithm as the minimal libc.
 */
static unsigned int gd32_rand_seed = 1;

void srand(unsigned int s)
{
	gd32_rand_seed = s;
}

int rand(void)
{
	gd32_rand_seed = (1103515245U * gd32_rand_seed + 12345U) & 0x7fffffffU;
	return (int)gd32_rand_seed;
}

uint8_t sys_ps_get(void)
{
	/* Low-power/doze mode is not wired up yet; always report "active". */
	return 0;
}

void sys_add_heap_region(uint32_t start_address, uint32_t size_in_bytes)
{
	/* Only the vendor wifi_ready_cb() adds 0x20048000, deliberately late: it
	 * doubles as PHY_K_MEM (ILA capture buffer for RF calibration).
	 */
	gd32_heap_add_region((uintptr_t)start_address, (size_t)size_in_bytes);
}

uint8_t sys_task_exist(const uint8_t *name)
{
	ARG_UNUSED(name);
	return 0;
}
