/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * HCI driver for the GD32VW55x on-chip BLE controller. The controller
 * (MSDK/lib/libble_max.a or libble_min.a, prebuilt) and Zephyr's own
 * Bluetooth host run on the same core; HCI packets are exchanged in-memory,
 * H:4-framed, through the vendor's "virtual HCI" facility
 * (MSDK/ble/app/virtual_hci.c) instead of a physical UART/SPI/USB bus.
 */

#define DT_DRV_COMPAT gd_gd32_bt_hci

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/irq.h>
#include <zephyr/sys/util.h>
#include <zephyr/drivers/bluetooth.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/buf.h>
#include <zephyr/sys/byteorder.h>

#define LOG_LEVEL CONFIG_BT_HCI_DRIVER_LOG_LEVEL
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(bt_hci_driver_gd32);

/* Vendor headers (MSDK/blesw/src/export, MSDK/ble/app, MSDK/rtos/rtos_wrapper, MSDK/plf/src). */
#include <ble_export.h>
#include <virtual_hci.h>
#include <wrapper_os_config.h>
#include <gd32vw55x_platform.h>
#include <gd32vw55x_rcu.h>
#include <gd32vw55x_pmu.h>
#include <raw_flash_api.h>

/* Shared with WiFi, implemented once in soc/gd/gd32/gd32vw55x/gd32_rtos_shim.c. */
extern void *sys_malloc(size_t size);
extern void *sys_calloc(size_t count, size_t size);
extern void sys_mfree(void *ptr);
extern void sys_memset(void *s, uint8_t c, uint32_t count);
extern void sys_memcpy(void *des, const void *src, uint32_t n);
extern int32_t sys_memcmp(const void *buf1, const void *buf2, uint32_t count);
extern void *sys_task_create(void *static_tcb, const uint8_t *name, uint32_t *stack_base,
			     uint32_t stack_size, uint32_t queue_size, uint32_t queue_item_size,
			     uint32_t priority, void (*func)(void *), void *ctx);
extern int sys_task_init_notification(void *task);
extern int sys_task_wait_notification(int timeout);
extern void sys_task_notify(void *task, bool isr);
extern void sys_task_delete(void *task);
extern void sys_ms_sleep(int ms);
extern void *sys_current_task_handle_get(void);
extern int32_t sys_queue_init(void **queue, int32_t queue_size, uint32_t item_size);
extern void sys_queue_free(void **queue);
extern int sys_queue_write(void **queue, void *message, int timeout, bool isr);
extern int sys_queue_read(void **queue, void *message, int timeout, bool isr);
extern int32_t sys_random_bytes_get(void *dst, uint32_t size);

/* WiFi/BLE coexistence: registration in libble_*.a, handler in libwifi.a. */
typedef void (*gd32_coex_ble_evt_notify_t)(uint32_t evt_start, uint32_t evt_window,
					   uint32_t iso_evt);
extern void ble_coex_evt_notify_register(gd32_coex_ble_evt_notify_t func);
extern void coex_ble_event_notify(uint32_t evt_start, uint32_t evt_window, uint32_t iso_evt);

/* libble_*.a internals behind the vendor host's GAPM_DISABLE handler (not in ble_export.h). */
extern void rwip_disable(void);
extern void ble_stack_task_deinit(void);

/* Vendor ble_init.c defaults; the stack size is in 32-bit words. */
#define GD32_BT_TASK_STACK_WORDS 768
#define GD32_BT_TASK_PRIO        OS_TASK_PRIORITY(2)

/* virtual_hci's send ring is 2 KiB; wait this long for room before failing a send. */
#define GD32_BT_SEND_RETRY_MS 100

#define GD32_BT_WAKE_TIMEOUT_MS 100

/* Interrupt order follows the bt_hci node in gd32vw55x.dtsi. */
#define GD32_BT_IRQN(idx)               DT_INST_IRQN_BY_IDX(0, idx)
#define GD32_BT_IRQN_LIST_ENTRY(idx, _) GD32_BT_IRQN(idx)

static const unsigned int gd32_bt_irqs[] = {
	LISTIFY(DT_NUM_IRQS(DT_DRV_INST(0)), GD32_BT_IRQN_LIST_ENTRY, (,)) };

static ble_os_api_t gd32_ble_os_api = {
	.os_malloc = sys_malloc,
	.os_calloc = sys_calloc,
	.os_mfree = sys_mfree,
	.os_memset = sys_memset,
	.os_memcpy = sys_memcpy,
	.os_memcmp = sys_memcmp,
	.os_task_create = sys_task_create,
	.os_task_init_notification = sys_task_init_notification,
	.os_task_wait_notification = sys_task_wait_notification,
	.os_task_notify = sys_task_notify,
	.os_task_delete = sys_task_delete,
	.os_ms_sleep = sys_ms_sleep,
	.os_current_task_handle_get = sys_current_task_handle_get,
	.os_queue_init = sys_queue_init,
	.os_queue_free = sys_queue_free,
	.os_queue_write = sys_queue_write,
	.os_queue_read = sys_queue_read,
	.os_random_bytes_get = sys_random_bytes_get,
};

struct bt_gd32_data {
	bt_hci_recv_t recv;
};

static struct bt_gd32_data bt_gd32_data0;

/* virtual_hci_init() creates a task and ring buffers with no deinit, so do it once. */
static ble_uart_func_t *gd32_vhci_uart_func;

static struct net_buf *bt_gd32_evt_recv(uint8_t *hdr, uint16_t payload_len)
{
	struct bt_hci_evt_hdr evt_hdr = {
		.evt = hdr[0],
		.len = (uint8_t)payload_len,
	};
	uint8_t subevt = 0U;
	bool discardable;
	struct net_buf *buf;

	/* hdr only holds the 2-byte event header; peek the LE subevent from the payload. */
	if (evt_hdr.evt == BT_HCI_EVT_LE_META_EVENT && payload_len > 0) {
		virtual_hci_get_payload(&subevt, 1);
	}
	discardable = (subevt == BT_HCI_EVT_LE_ADVERTISING_REPORT);

	/* Runs in the vendor virtual HCI task, so blocking for non-discardable events is fine. */
	buf = bt_buf_get_evt(evt_hdr.evt, discardable, discardable ? K_NO_WAIT : K_FOREVER);

	if (buf == NULL) {
		LOG_DBG("No event buffer available (discardable=%d)", discardable);
		return NULL;
	}

	net_buf_add_mem(buf, &evt_hdr, sizeof(evt_hdr));

	if (payload_len > net_buf_tailroom(buf)) {
		LOG_ERR("Event too big for buffer (%u)", payload_len);
		net_buf_unref(buf);
		return NULL;
	}

	if (payload_len > 0 &&
	    !virtual_hci_get_payload(net_buf_add(buf, payload_len), payload_len)) {
		net_buf_unref(buf);
		return NULL;
	}

	return buf;
}

static struct net_buf *bt_gd32_acl_recv(uint8_t *hdr, uint16_t payload_len)
{
	struct net_buf *buf = bt_buf_get_rx(BT_BUF_ACL_IN, K_FOREVER);

	if (buf == NULL) {
		LOG_ERR("No ACL buffer available");
		return NULL;
	}

	/* hdr already holds the raw little-endian handle/length preamble. */
	net_buf_add_mem(buf, hdr, BT_HCI_ACL_HDR_SIZE);

	if (payload_len > net_buf_tailroom(buf)) {
		LOG_ERR("ACL packet too big for buffer (%u)", payload_len);
		net_buf_unref(buf);
		return NULL;
	}

	if (payload_len > 0 &&
	    !virtual_hci_get_payload(net_buf_add(buf, payload_len), payload_len)) {
		net_buf_unref(buf);
		return NULL;
	}

	return buf;
}

static void gd32_deliver(struct net_buf *buf)
{
	bt_hci_recv_t recv = bt_gd32_data0.recv;

	if (buf == NULL) {
		return;
	}

	if (recv != NULL) {
		recv(DEVICE_DT_INST_GET(0), buf);
	} else {
		net_buf_unref(buf);
	}
}

static void gd32_handle_event(uint8_t *p_header, uint16_t payload_length)
{
	LOG_DBG("evt 0x%02x len %u", p_header[0], payload_length);

	if (bt_gd32_data0.recv != NULL) {
		gd32_deliver(bt_gd32_evt_recv(p_header, payload_length));
	}
}

static void gd32_handle_acl(uint8_t *p_header, uint16_t payload_length)
{
	if (bt_gd32_data0.recv != NULL) {
		gd32_deliver(bt_gd32_acl_recv(p_header, payload_length));
	}
}

static void gd32_handle_iso(uint8_t *p_header, uint16_t payload_length)
{
	/* TODO: LE Audio/ISO not wired up yet; drop rather than mis-frame it. */
	ARG_UNUSED(p_header);
	ARG_UNUSED(payload_length);
	LOG_WRN("Dropping unsupported ISO HCI packet (%u bytes)", payload_length);
}

static void gd32_handle_sco(uint8_t *p_header, uint16_t payload_length)
{
	ARG_UNUSED(p_header);
	ARG_UNUSED(payload_length);
	LOG_WRN("Dropping unsupported SCO HCI packet (%u bytes)", payload_length);
}

static const hci_recv_callback_t gd32_hci_recv_cb = {
	.handle_event = gd32_handle_event,
	.handle_acl = gd32_handle_acl,
	.handle_iso = gd32_handle_iso,
	.handle_sco = gd32_handle_sco,
};

static bool gd32_vhci_send(uint8_t h4_type, uint8_t *payload, uint16_t payload_len)
{
	switch (h4_type) {
	case BT_HCI_H4_CMD:
		/* virtual_hci_send_command() re-adds the opcode/length framing
		 * itself, so peel the HCI command header back off first.
		 */
		return virtual_hci_send_command(sys_get_le16(payload), payload[2], &payload[3]);
	case BT_HCI_H4_ACL:
		return virtual_hci_send_acl_data(sys_get_le16(payload), sys_get_le16(&payload[2]),
						 &payload[4]);
	default:
		if (payload_len > UINT8_MAX) {
			return false;
		}
		return virtual_hci_send_raw_data(h4_type, (uint8_t)payload_len, payload);
	}
}

static int bt_gd32_send(const struct device *dev, struct net_buf *buf)
{
	uint8_t h4_type = buf->data[0];
	uint8_t *payload = &buf->data[1];
	uint16_t payload_len = buf->len - 1;
	bool ok;

	ARG_UNUSED(dev);

	LOG_DBG("buf %p type %u len %u", buf, h4_type, buf->len);

	for (int i = 0;; i++) {
		ok = gd32_vhci_send(h4_type, payload, payload_len);
		if (ok || i >= GD32_BT_SEND_RETRY_MS || k_is_in_isr()) {
			break;
		}
		k_msleep(1);
	}

	if (!ok) {
		LOG_ERR("virtual HCI send failed (type %u len %u)", h4_type, buf->len);
	}

	net_buf_unref(buf);

	return ok ? 0 : -EIO;
}

/* ISR bodies ported from MSDK/plf/riscv/gd32vw55x/gd32vw55x_it.c. */
static void gd32_bt_isr(const void *arg)
{
	((void (*)(void))arg)();
	ble_stack_task_resume(true);
}

static void gd32_bt_fine_tgt_isr(const void *arg)
{
	ARG_UNUSED(arg);
	ble_fine_tgt_isr();
}

static void gd32_bt_power_status_isr(const void *arg)
{
	ARG_UNUSED(arg);

	if (ble_power_status_fall_status() != 0U) {
		ble_power_status_fall_clear();
		ble_pmu_config(0);
		ble_exti_enter();
		ble_wakelock_release();
	}

	if (ble_power_status_rise_status() != 0U) {
		ble_power_status_rise_clear();
		ble_pmu_config(1);
		/* The modem loses its configuration while the BLE core is powered off. */
		ble_modem_config();
		ble_exti_exit();
		ble_wakelock_acquire();
	}
}

static void gd32_bt_wkup_isr(const void *arg)
{
	ARG_UNUSED(arg);
	/* CPU deep sleep is not used by this port, so deep_sleep_exit() is skipped. */
	ble_exti_exit();
}

static void gd32_bt_irq_connect(void)
{
	/* Priorities/triggers mirror the vendor ble_irq_enable(); flags 1 = rising edge. */
	IRQ_CONNECT(GD32_BT_IRQN(0), 12, gd32_bt_wkup_isr, NULL, 0);
	IRQ_CONNECT(GD32_BT_IRQN(1), 11, gd32_bt_power_status_isr, NULL, 0);
	IRQ_CONNECT(GD32_BT_IRQN(2), 8, gd32_bt_isr, ble_sw_isr, 1);
	IRQ_CONNECT(GD32_BT_IRQN(3), 8, gd32_bt_fine_tgt_isr, NULL, 1);
	IRQ_CONNECT(GD32_BT_IRQN(4), 8, gd32_bt_isr, ble_ts_tgt1_isr, 1);
	IRQ_CONNECT(GD32_BT_IRQN(5), 8, gd32_bt_isr, ble_ts_tgt2_isr, 1);
	IRQ_CONNECT(GD32_BT_IRQN(6), 8, gd32_bt_isr, ble_ts_tgt3_isr, 1);
	IRQ_CONNECT(GD32_BT_IRQN(7), 8, gd32_bt_isr, ble_crypt_isr, 1);
	IRQ_CONNECT(GD32_BT_IRQN(8), 8, gd32_bt_isr, ble_slp_isr, 1);
	IRQ_CONNECT(GD32_BT_IRQN(9), 8, gd32_bt_isr, ble_hslot_isr, 1);
	IRQ_CONNECT(GD32_BT_IRQN(10), 8, gd32_bt_isr, ble_fifo_isr, 1);
	IRQ_CONNECT(GD32_BT_IRQN(11), 8, gd32_bt_isr, ble_error_isr, 1);
	IRQ_CONNECT(GD32_BT_IRQN(12), 8, gd32_bt_isr, ble_hop_isr, 1);
}

static uint8_t gd32_bt_flash_erase_sleep_mode;

/*
 * The vendor platform_init() starts IRC32K in rtc_32k_config(), which the Zephyr WiFi
 * bring-up skips; without it ble_sw_init() spins in rwip_measure_deep_sleep_clock().
 */
static int gd32_bt_lp_clock_init(void)
{
	rcu_periph_clock_enable(RCU_PMU);
	pmu_backup_write_enable();

	rcu_osci_on(RCU_IRC32K);
	if (rcu_osci_stab_wait(RCU_IRC32K) != SUCCESS) {
		return -ETIMEDOUT;
	}
	rcu_rtc_clock_config(RCU_RTCSRC_IRC32K);

	return 0;
}

/* Port of ble_flash_erase_handler(): the BLE core must be awake during flash erase. */
static void gd32_bt_flash_erase_handler(raw_erase_type_t type)
{
	if (type == RAW_FLASH_ERASE_BLE_PRE_HANDLE) {
		gd32_bt_flash_erase_sleep_mode = ble_sleep_mode_get();
		if (gd32_bt_flash_erase_sleep_mode != 0U) {
			ble_sleep_mode_set(0);
			ble_stack_task_resume(false);
			ble_wait_sleep_exit(10);
		}
	} else if (type == RAW_FLASH_ERASE_BLE_AFTER_HANDLE &&
		   gd32_bt_flash_erase_sleep_mode != 0U) {
		ble_sleep_mode_set(gd32_bt_flash_erase_sleep_mode);
	}
}

static int bt_gd32_open(const struct device *dev, bt_hci_recv_t recv)
{
	struct bt_gd32_data *hci = dev->data;
	ble_init_param_t param = {
		.p_os_api = &gd32_ble_os_api,
	};
	ble_task_param_t task_param = {
		.ble_task_stack_size = GD32_BT_TASK_STACK_WORDS,
		.ble_task_priority = GD32_BT_TASK_PRIO,
	};
	ble_status_t ret;

	/* Pairing/privacy fields configure the vendor host; Zephyr's host owns GAP/SMP here. */
	if (IS_ENABLED(CONFIG_BT_OBSERVER)) {
		param.role |= BLE_GAP_ROLE_OBSERVER;
	}
	if (IS_ENABLED(CONFIG_BT_BROADCASTER)) {
		param.role |= BLE_GAP_ROLE_BROADCASTER;
	}
	if (IS_ENABLED(CONFIG_BT_CENTRAL)) {
		param.role |= BLE_GAP_ROLE_CENTRAL;
	}
	if (IS_ENABLED(CONFIG_BT_PERIPHERAL)) {
		param.role |= BLE_GAP_ROLE_PERIPHERAL;
	}

	if (gd32_bt_lp_clock_init() != 0) {
		LOG_ERR("IRC32K did not stabilize");
		return -EIO;
	}

	if (gd32_vhci_uart_func == NULL) {
		if (!virtual_hci_init(gd32_hci_recv_cb, &gd32_vhci_uart_func)) {
			LOG_ERR("virtual_hci_init() failed");
			return -EIO;
		}
	} else {
		virtual_hci_reset();
	}
	param.p_hci_uart_func = gd32_vhci_uart_func;

	hci->recv = recv;

	/* Same order as the vendor ble_init(). */
	gd32_bt_irq_connect();
	ble_power_on();

	ret = ble_sw_init(&param);
	if (ret != BLE_ERR_NO_ERROR) {
		LOG_ERR("ble_sw_init failed (0x%x)", ret);
		ble_power_off();
		hci->recv = NULL;
		return -EIO;
	}

	/* ble_sw_init() loads the sleep mode from NVDS, so override it afterwards. */
	if (!IS_ENABLED(CONFIG_BT_GD32_DEEP_SLEEP)) {
		ble_sleep_mode_set(0);
	}

	if (IS_ENABLED(CONFIG_WIFI_GD32)) {
		ble_coex_evt_notify_register(coex_ble_event_notify);
	}
	raw_flash_erase_handler_register(gd32_bt_flash_erase_handler);

	/* Must come after ble_sw_init(). */
	ARRAY_FOR_EACH(gd32_bt_irqs, i) {
		irq_enable(gd32_bt_irqs[i]);
	}

	/* Last, as in the vendor ble_init(): the BLE task may preempt us and run immediately. */
	ret = ble_sw_task_create(&task_param);
	if (ret != BLE_ERR_NO_ERROR) {
		LOG_ERR("ble_sw_task_create failed (0x%x)", ret);
		return -EIO;
	}

	/* No HCI_Reset here: the Zephyr host sends it itself from bt_enable(). */
	return 0;
}

/*
 * ble_sw_deinit() only forwards to the vendor host's ble_gap_disable(), which is compiled out of
 * the controller-only libble, so replay what its GAPM_DISABLE handler and ble_deinit() do.
 */
static int bt_gd32_close(const struct device *dev)
{
	struct bt_gd32_data *hci = dev->data;

	/*
	 * rwip_disable() samples the BLE core clock and spins until the core answers, so wake the
	 * core and keep it awake first; the power-status IRQ that re-powers it must still be live.
	 * ble_sw_init() reloads the sleep mode from NVDS on the next open.
	 */
	ble_sleep_mode_set(0);
	ble_stack_task_resume(false);
	ble_wait_sleep_exit(GD32_BT_WAKE_TIMEOUT_MS);
	if (ble_core_is_deep_sleep()) {
		LOG_ERR("BLE core did not leave deep sleep, cannot shut down");
		return -EIO;
	}

	ARRAY_FOR_EACH(gd32_bt_irqs, i) {
		irq_disable(gd32_bt_irqs[i]);
	}
	hci->recv = NULL;

	raw_flash_erase_handler_unregister(gd32_bt_flash_erase_handler);

	/* Keep the BLE task from running between the stack teardown and its deletion. */
	k_sched_lock();
	rwip_disable();
	ble_stack_task_deinit();
	k_sched_unlock();

	ble_power_off();
	LOG_INF("BLE controller stopped and powered off");

	return 0;
}

#if !defined(CONFIG_BT_HOST_CRYPTO) && !defined(CONFIG_BT_CTLR_CRYPTO)
/* Stand-ins for host/crypto_psa.c when no PSA Crypto provider (mbedtls module) is available. */
#include <zephyr/bluetooth/crypto.h>
#include <aes_ecb.h>

/* Host-internal, subsys/bluetooth/host/hci_core.c. */
extern int bt_hci_le_rand(void *buffer, size_t len);

int bt_rand(void *buf, size_t len)
{
	if (buf == NULL || len == 0) {
		return -EINVAL;
	}

	return bt_hci_le_rand(buf, len);
}

int bt_encrypt_le(const uint8_t key[16], const uint8_t plaintext[16], uint8_t enc_data[16])
{
	if (key == NULL || plaintext == NULL || enc_data == NULL) {
		return -EINVAL;
	}

	/* Vendor helper is little-endian in and out, matching bt_encrypt_le(). */
	return aes_ecb_encrypt_128(key, plaintext, enc_data) ? 0 : -EIO;
}

int bt_encrypt_be(const uint8_t key[16], const uint8_t plaintext[16], uint8_t enc_data[16])
{
	uint8_t key_le[16];
	uint8_t plaintext_le[16];
	int err;

	if (key == NULL || plaintext == NULL || enc_data == NULL) {
		return -EINVAL;
	}

	sys_memcpy_swap(key_le, key, sizeof(key_le));
	sys_memcpy_swap(plaintext_le, plaintext, sizeof(plaintext_le));

	err = bt_encrypt_le(key_le, plaintext_le, enc_data);
	if (err == 0) {
		sys_mem_swap(enc_data, 16);
	}

	return err;
}
#endif /* !CONFIG_BT_HOST_CRYPTO && !CONFIG_BT_CTLR_CRYPTO */

static DEVICE_API(bt_hci, gd32_bt_hci_driver_api) = {
	.open = bt_gd32_open,
	.send = bt_gd32_send,
	.close = bt_gd32_close,
};

DEVICE_DT_INST_DEFINE(0, NULL, NULL, &bt_gd32_data0, NULL, POST_KERNEL,
		      CONFIG_KERNEL_INIT_PRIORITY_DEVICE, &gd32_bt_hci_driver_api);
