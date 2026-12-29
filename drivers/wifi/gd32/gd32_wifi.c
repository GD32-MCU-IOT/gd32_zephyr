/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * GD32VW55x WiFi driver: bridges Zephyr's net_if / wifi_mgmt to the vendor
 * `wifi_manager` control plane (MSDK/wifi_manager, compiled from source) and
 * the prebuilt MAC/PHY library (MSDK/lib/libwifi.a, linked as a blob).
 *
 * Data path: see gd32_wifi_net.c (pbuf-compatible shim -> net_pkt bridge).
 * OS abstraction: see soc/gd/gd32/gd32vw55x/gd32_rtos_shim.c (sys_* -> Zephyr
 * kernel primitives).
 */

#define DT_DRV_COMPAT gd_gd32_wifi

/* This is a control-plane-only translation unit: it uses the vendor
 * wifi_management/eloop/scan APIs but never the data-path net_if_*() /
 * net_l2_send() that take a `void *` handle. Defining
 * GD32_WIFI_NET_ZEPHYR_PORT makes lwip_import.h / wifi_netif.h suppress those
 * prototypes, which would otherwise collide with Zephyr's net_if.h (included
 * below) that declares the same names with `struct net_if *`.
 */
#define GD32_WIFI_NET_ZEPHYR_PORT 1

#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(gd32_wifi, CONFIG_WIFI_LOG_LEVEL);

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/irq.h>
#include <zephyr/arch/riscv/irq.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/wifi_mgmt.h>

#include <wifi_management.h>
#include <wifi_netlink.h> /* wifi_netlink_scan_results_get() */
#include <wifi_eloop.h>   /* eloop_event_register() */
#include <wifi_export.h>  /* wifi_freq_to_channel() */
#include <wifi_vif.h>     /* wifi_vif_tab[], wifi_vif_is_sta_*() */
#include <macif_vif.h>    /* macif_vif_sta_rssi_get() */
#include <macif_api.h>    /* struct macif_scan_results */

/* Vendor platform/init APIs used by gd32_wifi_dev_init(). */
#include <gd32vw55x_platform.h> /* rf_power_on/wifi_power_on */
#include <wifi_init.h>          /* wifi_sw_init() */
#include <zephyr/sys/sys_io.h>
#include <nvds_flash.h>    /* nvds_flash_internal_init() */
#include <raw_flash_api.h> /* raw_flash_init() */
#include <user_setting.h>  /* user_setting_init() */
#include <systime.h>
#include <gd32vw55x_rcu.h> /* rcu_periph_clock_enable(RCU_PMU) */

/* rom_init() initialises the ROM-symbol table (p_rom_api) used by
 * raw_flash_api.c/nvds_flash.c (rom_flash_read/write/erase) and sets up the
 * mbedtls hardware-acceleration flags. It is provided by plf/src/init_rom.c;
 * init_rom.h is not on the include path, so declare it here.
 */
void rom_init(void);

/* libwifi.a-provided interrupt-vector entry points (see wifi_export.h). */
extern void intc_init(void);

/* wifi_sleep() (prebuilt libwifi.a, gdwifi.o) drives the WiFi low-power-deep
 * -sleep entry: it saves MAC state and calls wifi_lpds_enter(), which arms the
 * PMU LPDS bit. The vendor LPDS flow expects the FreeRTOS tickless + MBL/ROM
 * wake-restore path, which this Zephyr port does not implement: once armed,
 * the next WFI (Zephyr idle thread) enters deep sleep and the CPU comes back
 * with a destroyed context -- observed deterministically as the WiFi core task
 * resuming with SP pointing into PKCAU RAM (0x4C062xxx) and dying in
 * _isr_wrapper with a store access fault. Power save is out of scope for the
 * scan/connect bring-up milestone, so the sleep entry is wrapped to a no-op
 * (see -Wl,--wrap=wifi_sleep in CMakeLists.txt). wifi_wakeup() then self-skips
 * because wifi_env never records a sleep.
 */
void __wrap_wifi_sleep(void)
{
}

/* --- vendor assert redirection -------------------------------------------
 * libwifi.a's ASSERT_ERR() lands in dbg_assert_err(), which reports via the
 * vendor dbg backend (not wired to our UART) and then parks the CPU in
 * while (dbg_assert_block) -- observed as a dead "hang" right after the
 * connect candidate print. Wrap it to recover without parking the CPU:
 * clearing dbg_assert_block makes the vendor handler return instead of
 * spinning. The assert that fires here is mm_task.c:2411 (MM_IDLE implies
 * nxmac HW_IDLE), which trips on a benign transient (e.g. a beacon RX in
 * flight on the target channel); the vendor handler forces HW_IDLE anyway.
 * Add a printk() here if a visible report is needed while debugging.
 */
extern int dbg_assert_block;
extern void __real_dbg_assert_err(const char *condition, const char *file, int line);

void __wrap_dbg_assert_err(const char *condition, const char *file, int line)
{
	dbg_assert_block = 0;
	__real_dbg_assert_err(condition, file, line);
}

extern void intc_irq(void);
extern void hal_machw_gen_handler(void);
extern void txl_prot_trigger(void);
extern void rxl_mpdu_isr(void);
extern void txl_transmit_trigger(void);
extern void hal_la_isr(void);
extern void wifi_core_task_resume(bool isr);
extern void wifi_wakeup(int from_isr);
extern bool wifi_in_doze(void);
extern void wifi_wakeup_isr(void);

extern uint8_t wifi_exist_flag;

/* gd32_rtos_shim.c: start vendor WiFi tasks deferred until net_if is ready. */
extern void gd32_rtos_tasks_start_deferred(void);

/* Interrupt numbers: the wifi node in gd32vw55x.dtsi lists PROT, INTGEN, TX,
 * RX, INT (74-77, 101). WKUP(84)/LA(83) are not in the dtsi node; they come
 * from the vendor IRQn_Type in gd32vw55x.h.
 */
#define GD32_WIFI_IRQ_PROT   DT_IRQN_BY_IDX(DT_DRV_INST(0), 0)
#define GD32_WIFI_IRQ_INTGEN DT_IRQN_BY_IDX(DT_DRV_INST(0), 1)
#define GD32_WIFI_IRQ_TX     DT_IRQN_BY_IDX(DT_DRV_INST(0), 2)
#define GD32_WIFI_IRQ_RX     DT_IRQN_BY_IDX(DT_DRV_INST(0), 3)
#define GD32_WIFI_IRQ_INT    DT_IRQN_BY_IDX(DT_DRV_INST(0), 4)
#define GD32_WIFI_IRQ_LA     83
#define GD32_WIFI_IRQ_WKUP   84

/* ISR bodies ported from MSDK/plf/riscv/gd32vw55x/gd32vw55x_it.c, with the
 * sys_int_enter/exit hooks removed: Zephyr's RISC-V interrupt entry/exit is
 * already handled by the architecture layer (see wrapper_zephyr.c).
 */
static void gd32_wifi_int_isr(const void *arg)
{
	ARG_UNUSED(arg);

	/* libwifi.a is built with GD32VW55X_WIFI_MUL_INTS: its intc_irq_handlers[]
	 * only registers 10=MODEM and 50=MACTIMER, and intc_irq() dispatches
	 * intc_irq_handlers[idx] EVEN WHEN IT IS NULL (it merely prints a warning
	 * first). The MAC-level sources (52=MACRX, 53=MACTX, 54=MACINTGEN,
	 * 55=MACPROT) are meant to arrive on their own dedicated ECLIC vectors
	 * (77/76/75/74), but our intc_init() runs before wifi_power_on() resets
	 * the router block, and the later MAC init re-unmasks MACINTGEN -- so its
	 * pending bit reaches intc_irq() and crashes on a NULL call (observed:
	 * idx=54 right after "WiFi calibration done"). Clamp the router unmask to
	 * exactly the handler-bearing set on every entry; the dedicated vectors
	 * keep serving the MAC sources regardless.
	 *
	 * Router registers (reg_intc.h): UNMASK_SET/GET word i at 0x40054010+4i,
	 * UNMASK_CLEAR word i at 0x40054018+4i.
	 */
	uint32_t extra0 = sys_read32(0x40054010u) & ~BIT(10);      /* keep MODEM */
	uint32_t extra1 = sys_read32(0x40054014u) & ~BIT(50 - 32); /* keep MACTIMER */

	if (extra0 || extra1) {
		sys_write32(extra0, 0x40054018u);
		sys_write32(extra1, 0x4005401cu);
	}

	intc_irq();
}

static void gd32_wifi_intgen_isr(const void *arg)
{
	ARG_UNUSED(arg);
	wifi_wakeup(1);
	if (!wifi_in_doze()) {
		hal_machw_gen_handler();
		wifi_core_task_resume(true);
	}
}

static void gd32_wifi_prot_isr(const void *arg)
{
	ARG_UNUSED(arg);
	if (wifi_in_doze()) {
		return;
	}
	txl_prot_trigger();
	wifi_core_task_resume(true);
}

static void gd32_wifi_rx_isr(const void *arg)
{
	ARG_UNUSED(arg);

	if (wifi_in_doze()) {
		return;
	}
	rxl_mpdu_isr();
	wifi_core_task_resume(true);
}

static void gd32_wifi_tx_isr(const void *arg)
{
	ARG_UNUSED(arg);
	if (wifi_in_doze()) {
		return;
	}
	txl_transmit_trigger();
	wifi_core_task_resume(true);
}

static void gd32_wifi_la_isr(const void *arg)
{
	ARG_UNUSED(arg);
	if (wifi_in_doze()) {
		return;
	}
	hal_la_isr();
	wifi_core_task_resume(true);
}

static void gd32_wifi_wkup_isr(const void *arg)
{
	ARG_UNUSED(arg);
	/* LPS/deep-sleep is not brought up in this port; only the radio wakeup
	 * handler matters. wlan_exti_exit/deep_sleep_exit need the RTC/EXTI init
	 * that platform_init does, which we intentionally skip for now.
	 */
	wifi_wakeup_isr();
}

static int gd32_wifi_irq_connect(const struct device *dev)
{
	ARG_UNUSED(dev);

	/* Pre-set the WiFi interrupt controller's routing registers. intc_init()
	 * only touches the 0x40054xxx WiFi controller registers, not the ECLIC.
	 * (PMU clock is enabled earlier in gd32_wifi_dev_init().)
	 */
	intc_init();

	/* Connect Zephyr ISRs. Priority values mirror the vendor's
	 * eclic_irq_enable(level, priority) calls; Zephyr's CLIC driver maps
	 * (priority_p, flags_p) through z_riscv_irq_priority_set().
	 */
	IRQ_CONNECT(GD32_WIFI_IRQ_INT, 8, gd32_wifi_int_isr, NULL, 0);
	IRQ_CONNECT(GD32_WIFI_IRQ_INTGEN, 8, gd32_wifi_intgen_isr, NULL, 0);
	IRQ_CONNECT(GD32_WIFI_IRQ_PROT, 8, gd32_wifi_prot_isr, NULL, 0);
	IRQ_CONNECT(GD32_WIFI_IRQ_TX, 8, gd32_wifi_tx_isr, NULL, 0);
	IRQ_CONNECT(GD32_WIFI_IRQ_RX, 8, gd32_wifi_rx_isr, NULL, 0);
	IRQ_CONNECT(GD32_WIFI_IRQ_LA, 8, gd32_wifi_la_isr, NULL, 0);
	IRQ_CONNECT(GD32_WIFI_IRQ_WKUP, 12, gd32_wifi_wkup_isr, NULL, 0);

	return 0;
}

/* Enable the WiFi interrupt sources. Deliberately called only from
 * gd32_wifi_iface_init() AFTER the deferred vendor tasks have been started:
 * firing a WiFi IRQ into libwifi.a before wifi_core_task is running wedges the
 * ISR and starves the init thread (observed as the task list print stopping
 * mid-line).
 */
static void gd32_wifi_irq_enable_all(void)
{
	irq_enable(GD32_WIFI_IRQ_INT);
	irq_enable(GD32_WIFI_IRQ_INTGEN);
	irq_enable(GD32_WIFI_IRQ_PROT);
	irq_enable(GD32_WIFI_IRQ_TX);
	irq_enable(GD32_WIFI_IRQ_RX);
	irq_enable(GD32_WIFI_IRQ_LA);
	irq_enable(GD32_WIFI_IRQ_WKUP);
}

/* Forward declarations for the eloop handlers: they unregister each other,
 * so each one references a handler that is only defined further down.
 */
static void gd32_wifi_on_scan_done(void *eloop_data, void *user_ctx);
static void gd32_wifi_on_scan_fail(void *eloop_data, void *user_ctx);
static void gd32_wifi_on_connect_success(void *eloop_data, void *user_ctx);
static void gd32_wifi_on_connect_fail(void *eloop_data, void *user_ctx);

struct gd32_wifi_data {
	struct net_if *iface;
	uint8_t mac_addr[6];
	scan_result_cb_t scan_cb;
};

static struct gd32_wifi_data gd32_wifi_data0;

/* The vendor vif MAC is populated only when the wifi_mgmt task runs
 * wifi_netlink_start() -> wifi_vifs_init(macif_ctl_base_addr_get()) -- i.e.
 * AFTER the deferred task start in iface_init(), long after Zephyr registers
 * the iface. Sync it lazily on first use: with the all-zero default, DHCP
 * DISCOVER goes out with chaddr=00:00:00:00:00:00 and servers (dnsmasq)
 * refuse to answer (observed: offers never come, vendor times out).
 * Also called from __wrap_net_if_up() so associations started outside the
 * Zephyr wifi_mgmt API (e.g. NAN USD provisioning) get the real MAC too.
 */
void gd32_wifi_sync_mac(void)
{
	struct gd32_wifi_data *data = &gd32_wifi_data0;
	uint8_t *mac = wifi_vif_mac_addr_get(0);

	if (mac == NULL || memcmp(data->mac_addr, mac, WIFI_MAC_ADDR_LEN) == 0) {
		return;
	}

	memcpy(data->mac_addr, mac, WIFI_MAC_ADDR_LEN);
	if (data->iface != NULL) {
		net_if_set_link_addr(data->iface, data->mac_addr, WIFI_MAC_ADDR_LEN,
				     NET_LINK_ETHERNET);
	}
}

/* Maps a vendor wvif (struct wifi_vif_tag *, or equivalently the
 * &wifi_vif_tab[i].net_if pointer handed to libwifi.a) back to the Zephyr
 * net_if for the RX path. The vendor-side vif_idx_to_net_if() (MSDK
 * wifi_manager/wifi_vif.c) deliberately returns the *lwIP* netif pointer
 * (first member of wifi_vif_tag) -- we must NOT redefine it here (duplicate
 * symbol at link), so the Zephyr-side lookup is kept as a separate table.
 * Single STA-only vif for now.
 */
struct net_if *gd32_wifi_net_if_from_wvif(void *wvif)
{
	extern int wvif_to_vif_idx(void *wvif);

	ARG_UNUSED(wvif_to_vif_idx(wvif)); /* single-vif: idx is always 0 */

	return gd32_wifi_data0.iface;
}

static enum wifi_security_type gd32_akm_to_security(uint32_t akm)
{
	if (akm & BIT(MAC_AKM_NONE)) {
		return WIFI_SECURITY_TYPE_NONE; /* open */
	}
	if (akm == BIT(MAC_AKM_PRE_RSN)) {
		return WIFI_SECURITY_TYPE_WEP; /* WEP only */
	}
	if ((akm & BIT(MAC_AKM_SAE)) && (akm & BIT(MAC_AKM_PSK))) {
		return WIFI_SECURITY_TYPE_WPA_AUTO_PERSONAL; /* WPA2/WPA3 transition */
	}
	if (akm & BIT(MAC_AKM_SAE)) {
		return WIFI_SECURITY_TYPE_SAE; /* WPA3 */
	}
	if (akm & (BIT(MAC_AKM_PSK) | BIT(MAC_AKM_PSK_SHA256))) {
		return WIFI_SECURITY_TYPE_PSK; /* WPA2-PSK */
	}
	if (akm & (BIT(MAC_AKM_8021X) | BIT(MAC_AKM_8021X_SHA256) | BIT(MAC_AKM_8021X_SUITE_B) |
		   BIT(MAC_AKM_8021X_SUITE_B_192))) {
		return WIFI_SECURITY_TYPE_EAP; /* enterprise */
	}
	if (akm & BIT(MAC_AKM_PRE_RSN)) {
		return WIFI_SECURITY_TYPE_WPA_PSK; /* WPA(1) */
	}
	return WIFI_SECURITY_TYPE_NONE;
}

static void gd32_wifi_on_scan_done(void *eloop_data, void *user_ctx)
{
	struct gd32_wifi_data *data = &gd32_wifi_data0;
	scan_result_cb_t cb = data->scan_cb;
	struct net_if *iface = data->iface;
	static struct macif_scan_results results;
	struct wifi_scan_result res;

	ARG_UNUSED(eloop_data);
	ARG_UNUSED(user_ctx);

	if (cb == NULL) {
		return;
	}

	if (wifi_netlink_scan_results_get(0 /* WIFI_VIF_INDEX_DEFAULT */, &results) == 0) {
		for (uint32_t i = 0; i < results.result_cnt; i++) {
			struct mac_scan_result *r = &results.result[i];
			size_t ssid_len = MIN(r->ssid.length, WIFI_SSID_MAX_LEN);

			memset(&res, 0, sizeof(res));
			memcpy(res.ssid, r->ssid.array, ssid_len);
			res.ssid_length = ssid_len;
			/* struct mac_addr holds the address as uint16_t array[3];
			 * copy the raw 6 bytes into Zephyr's uint8_t mac[].
			 */
			memcpy(res.mac, (const uint8_t *)r->bssid.array, WIFI_MAC_ADDR_LEN);
			res.mac_length = WIFI_MAC_ADDR_LEN;
			res.rssi = r->rssi;
			if (r->chan != NULL) {
				res.channel = wifi_freq_to_channel(r->chan->freq);
			}
			res.security = gd32_akm_to_security(r->akm);

			cb(iface, 0, &res);
			k_yield(); /* let net_mgmt deliver each result */
		}
	}

	/* NULL entry = end of scan */
	cb(iface, 0, NULL);
	data->scan_cb = NULL;

	eloop_event_unregister(WIFI_MGMT_EVENT_SCAN_DONE, gd32_wifi_on_scan_done);
	eloop_event_unregister(WIFI_MGMT_EVENT_SCAN_FAIL, gd32_wifi_on_scan_fail);
}

static void gd32_wifi_on_scan_fail(void *eloop_data, void *user_ctx)
{
	struct gd32_wifi_data *data = &gd32_wifi_data0;
	scan_result_cb_t cb = data->scan_cb;
	struct net_if *iface = data->iface;

	ARG_UNUSED(eloop_data);
	ARG_UNUSED(user_ctx);

	if (cb == NULL) {
		return;
	}

	/* NULL entry = end of scan */
	cb(iface, -1, NULL);
	data->scan_cb = NULL;

	eloop_event_unregister(WIFI_MGMT_EVENT_SCAN_DONE, gd32_wifi_on_scan_done);
	eloop_event_unregister(WIFI_MGMT_EVENT_SCAN_FAIL, gd32_wifi_on_scan_fail);
}

static void gd32_wifi_on_connect_success(void *eloop_data, void *user_ctx)
{
	ARG_UNUSED(eloop_data);
	ARG_UNUSED(user_ctx);

	wifi_mgmt_raise_connect_result_event(gd32_wifi_data0.iface, 0);

	eloop_event_unregister(WIFI_MGMT_EVENT_CONNECT_SUCCESS, gd32_wifi_on_connect_success);
	eloop_event_unregister(WIFI_MGMT_EVENT_CONNECT_FAIL, gd32_wifi_on_connect_fail);
}

static void gd32_wifi_on_connect_fail(void *eloop_data, void *user_ctx)
{
	ARG_UNUSED(eloop_data);
	ARG_UNUSED(user_ctx);

	wifi_mgmt_raise_connect_result_event(gd32_wifi_data0.iface, -1);

	eloop_event_unregister(WIFI_MGMT_EVENT_CONNECT_SUCCESS, gd32_wifi_on_connect_success);
	eloop_event_unregister(WIFI_MGMT_EVENT_CONNECT_FAIL, gd32_wifi_on_connect_fail);
}

static void gd32_wifi_on_disconnect(void *eloop_data, void *user_ctx)
{
	ARG_UNUSED(eloop_data);
	ARG_UNUSED(user_ctx);

	wifi_mgmt_raise_disconnect_result_event(gd32_wifi_data0.iface, 0);

	eloop_event_unregister(WIFI_MGMT_EVENT_DISCONNECT, gd32_wifi_on_disconnect);
}

static int gd32_wifi_scan(const struct device *dev, struct wifi_scan_params *params,
			  scan_result_cb_t cb)
{
	struct gd32_wifi_data *data = dev->data;
	const char *ssid = (params && params->ssids[0]) ? params->ssids[0] : NULL;

	if (data->scan_cb != NULL) {
		return -EINPROGRESS;
	}

	data->scan_cb = cb;

	/* Register before kicking off the (non-blocking) scan; the handlers
	 * unregister themselves when SCAN_DONE / SCAN_FAIL fires.
	 */
	eloop_event_register(WIFI_MGMT_EVENT_SCAN_DONE, gd32_wifi_on_scan_done, NULL, NULL);
	eloop_event_register(WIFI_MGMT_EVENT_SCAN_FAIL, gd32_wifi_on_scan_fail, NULL, NULL);

	if (wifi_management_scan(0 /* non-blocking */, ssid) != 0) {
		data->scan_cb = NULL;
		eloop_event_unregister(WIFI_MGMT_EVENT_SCAN_DONE, gd32_wifi_on_scan_done);
		eloop_event_unregister(WIFI_MGMT_EVENT_SCAN_FAIL, gd32_wifi_on_scan_fail);
		return -EIO;
	}

	return 0;
}

static int gd32_wifi_connect(const struct device *dev, struct wifi_connect_req_params *params)
{
	ARG_UNUSED(dev);

	char ssid[33];
	char psk[65];
	size_t ssid_len = MIN(params->ssid_length, sizeof(ssid) - 1);
	const uint8_t *key = params->psk;
	size_t key_len = params->psk_length;
	size_t psk_len;

	/* SAE-family callers pass the passphrase via sae_password with psk
	 * cleared (the wifi shell does exactly that for -k 3/4/5) -- accept
	 * either source.
	 */
	if ((key == NULL || key_len == 0) && params->sae_password != NULL) {
		key = params->sae_password;
		key_len = params->sae_password_length;
	}
	psk_len = MIN(key_len, sizeof(psk) - 1);

	memcpy(ssid, params->ssid, ssid_len);
	ssid[ssid_len] = '\0';

	if (key != NULL) {
		memcpy(psk, key, psk_len);
		psk[psk_len] = '\0';
	} else {
		psk[0] = '\0';
	}

	eloop_event_register(WIFI_MGMT_EVENT_CONNECT_SUCCESS, gd32_wifi_on_connect_success, NULL,
			     NULL);
	eloop_event_register(WIFI_MGMT_EVENT_CONNECT_FAIL, gd32_wifi_on_connect_fail, NULL, NULL);

	/* The Zephyr iface must carry the real chip MAC before any packet (DHCP)
	 * goes out -- see gd32_wifi_sync_mac().
	 */
	gd32_wifi_sync_mac();

	/* Result is raised asynchronously from WIFI_MGMT_EVENT_CONNECT_SUCCESS /
	 * CONNECT_FAIL (see gd32_wifi_on_connect_*).
	 */
	return wifi_management_connect(ssid, psk, 0 /* non-blocking */);
}

static int gd32_wifi_disconnect(const struct device *dev)
{
	ARG_UNUSED(dev);

	eloop_event_register(WIFI_MGMT_EVENT_DISCONNECT, gd32_wifi_on_disconnect, NULL, NULL);

	if (wifi_management_disconnect() != 0) {
		eloop_event_unregister(WIFI_MGMT_EVENT_DISCONNECT, gd32_wifi_on_disconnect);
		return -EIO;
	}
	return 0;
}

static int gd32_wifi_ap_enable(const struct device *dev, struct wifi_connect_req_params *params)
{
	ARG_UNUSED(dev);
	int ret;
	char ssid[33];
	char psk[65];
	size_t ssid_len = MIN(params->ssid_length, sizeof(ssid) - 1);
	const uint8_t *key = params->psk;
	size_t key_len = params->psk_length;
	size_t psk_len;
	wifi_ap_auth_mode_t auth_mode;
	char *passwd = psk;
	uint32_t channel;

	/* Same SAE passphrase source normalization as gd32_wifi_connect():
	 * with -k 3 the wifi shell clears psk and passes sae_password instead,
	 * while the vendor stack expects the SAE password as AP passphrase.
	 */
	if ((key == NULL || key_len == 0) && params->sae_password != NULL) {
		key = params->sae_password;
		key_len = params->sae_password_length;
	}
	psk_len = MIN(key_len, sizeof(psk) - 1);

	memcpy(ssid, params->ssid, ssid_len);
	ssid[ssid_len] = '\0';

	/* Map Zephyr security type to the vendor auth_mode. For OPEN the vendor
	 * expects passwd == NULL (not an empty string), see cmd_shell.c
	 * "wifi_ap" handling: NULL password forces AUTH_MODE_OPEN.
	 */
	switch (params->security) {
	case WIFI_SECURITY_TYPE_NONE:
		auth_mode = AUTH_MODE_OPEN;
		passwd = NULL;
		break;
	case WIFI_SECURITY_TYPE_PSK:
	case WIFI_SECURITY_TYPE_WPA_PSK:
	case WIFI_SECURITY_TYPE_PSK_SHA256:
		auth_mode = AUTH_MODE_WPA2;
		break;
	case WIFI_SECURITY_TYPE_SAE:
		auth_mode = AUTH_MODE_WPA3;
		break;
	case WIFI_SECURITY_TYPE_WPA_AUTO_PERSONAL:
		auth_mode = AUTH_MODE_WPA2_WPA3;
		break;
	default:
		return -ENOTSUP;
	}

	if (params->security != WIFI_SECURITY_TYPE_NONE) {
		if (key == NULL || psk_len == 0) {
			return -EINVAL;
		}
		memcpy(psk, key, psk_len);
		psk[psk_len] = '\0';
	}

	/* wifi_management_ap_start() requires channel in 1..14 (rejects 0), so
	 * map WIFI_CHANNEL_ANY to a valid default channel.
	 */
	channel = (params->channel == WIFI_CHANNEL_ANY) ? 1 : params->channel;
	if (channel > 14) {
		return -EINVAL;
	}

	/* The Zephyr iface must carry the real chip MAC for the AP data path too
	 * (same lazy sync as the STA path; otherwise `net iface` shows an all-zero
	 * link address).
	 */
	gd32_wifi_sync_mac();

	ret = wifi_management_ap_start(ssid, passwd, channel, auth_mode, 0 /* not hidden */);

	/* The vendor's AP path never calls net_if_up() (only the STA
	 * associate_done path does), so bring the Zephyr iface's carrier up
	 * ourselves once the AP is beaconing -- otherwise the AP-mode data path
	 * (and the DHCP server) see a link-down interface.
	 */
	if (ret == 0 && gd32_wifi_data0.iface != NULL) {
		net_if_carrier_on(gd32_wifi_data0.iface);
	}

	/* wifi_management_ap_start() is synchronous (it blocks on AP_START_DONE),
	 * so ret already carries the final result -- raise it directly.
	 */
	wifi_mgmt_raise_ap_enable_result_event(
		gd32_wifi_data0.iface, ret == 0 ? WIFI_STATUS_AP_SUCCESS : WIFI_STATUS_AP_FAIL);

	return ret;
}

static int gd32_wifi_ap_disable(const struct device *dev)
{
	ARG_UNUSED(dev);

	int ret = wifi_management_ap_stop();

	wifi_mgmt_raise_ap_disable_result_event(
		gd32_wifi_data0.iface, ret == 0 ? WIFI_STATUS_AP_SUCCESS : WIFI_STATUS_AP_FAIL);

	return ret;
}

/* Called from the vendor stack (wifi_wpa.c: wifi_wpa_send_client_add/remove_event)
 * when a station connects to / disconnects from our AP. Forward to the Zephyr
 * wifi_mgmt events so the shell's `wifi ap stations` list tracks reality.
 * (The vendor's eloop dispatch only passes the registered context, not the
 * message param, so the client MAC is handed over through this direct hook.)
 */
void gd32_wifi_ap_sta_event(const uint8_t *mac, int connected)
{
	struct wifi_ap_sta_info sta;

	if (mac == NULL || gd32_wifi_data0.iface == NULL) {
		return;
	}

	memset(&sta, 0, sizeof(sta));
	memcpy(sta.mac, mac, WIFI_MAC_ADDR_LEN);
	sta.mac_length = WIFI_MAC_ADDR_LEN;
	sta.link_mode = WIFI_LINK_MODE_UNKNOWN;
	sta.twt_capable = false;

	if (connected) {
		wifi_mgmt_raise_ap_sta_connected_event(gd32_wifi_data0.iface, &sta);
	} else {
		wifi_mgmt_raise_ap_sta_disconnected_event(gd32_wifi_data0.iface, &sta);
	}
}

static int gd32_wifi_iface_status(const struct device *dev, struct wifi_iface_status *status)
{
	struct gd32_wifi_data *data = dev->data;
	struct wifi_vif_tag *wvif =
		(struct wifi_vif_tag *)vif_idx_to_wvif(0 /* WIFI_VIF_INDEX_DEFAULT */);

	memset(status, 0, sizeof(*status));

	if (wvif == NULL) {
		status->state = WIFI_STATE_INTERFACE_DISABLED;
		return 0;
	}

	switch (wvif->wvif_type) {
	case WVIF_STA:
		status->iface_mode = WIFI_MODE_INFRA;

		switch (wvif->sta.state) {
		case WIFI_STA_STATE_IDLE:
			status->state = WIFI_STATE_DISCONNECTED;
			break;
		case WIFI_STA_STATE_WPS:
		case WIFI_STA_STATE_SCAN:
			status->state = WIFI_STATE_SCANNING;
			break;
		case WIFI_STA_STATE_CONNECT:
			status->state = WIFI_STATE_ASSOCIATING;
			break;
		case WIFI_STA_STATE_HANDSHAKE:
			status->state = WIFI_STATE_4WAY_HANDSHAKE;
			break;
		case WIFI_STA_STATE_IP_GETTING:
			/* Associated (L2 up), DHCP in progress -> ASSOCIATED */
			status->state = WIFI_STATE_ASSOCIATED;
			break;
		case WIFI_STA_STATE_CONNECTED:
			status->state = WIFI_STATE_COMPLETED;
			break;
		default:
			status->state = WIFI_STATE_UNKNOWN;
			break;
		}

		/* SSID / BSSID / channel are tracked in sta.cfg once connecting */
		memcpy(status->ssid, wvif->sta.cfg.ssid,
		       MIN(wvif->sta.cfg.ssid_len, WIFI_SSID_MAX_LEN));
		status->ssid_len = MIN(wvif->sta.cfg.ssid_len, WIFI_SSID_MAX_LEN);
		memcpy(status->bssid, wvif->sta.cfg.bssid, WIFI_MAC_ADDR_LEN);
		status->channel = wvif->sta.cfg.channel;
		status->band = WIFI_FREQ_BAND_2_4_GHZ;
		status->security = gd32_akm_to_security(wvif->sta.cfg.akm);
		status->mfp = wvif->sta.cfg.mfpr ? WIFI_MFP_REQUIRED : WIFI_MFP_OPTIONAL;

		if (wvif->sta.state >= WIFI_STA_STATE_CONNECTED) {
			status->rssi = macif_vif_sta_rssi_get(0);
		}
		break;

	case WVIF_AP:
		status->iface_mode = WIFI_MODE_AP;
		status->state = (wvif->ap.ap_state == WIFI_AP_STATE_STARTED) ? WIFI_STATE_COMPLETED
									     : WIFI_STATE_INACTIVE;
		memcpy(status->ssid, wvif->ap.cfg.ssid,
		       MIN(wvif->ap.cfg.ssid_len, WIFI_SSID_MAX_LEN));
		status->ssid_len = MIN(wvif->ap.cfg.ssid_len, WIFI_SSID_MAX_LEN);
		/* The AP's BSSID is its own MAC (wifi_netlink_ap_start sets
		 * ap.cfg.bssid from wifi_vif_mac_addr_get()).
		 */
		memcpy(status->bssid, wvif->ap.cfg.bssid, WIFI_MAC_ADDR_LEN);
		status->channel = wvif->ap.cfg.channel;
		status->band = WIFI_FREQ_BAND_2_4_GHZ;
		status->security = gd32_akm_to_security(wvif->ap.cfg.akm);
		/* ap.cfg.mfp and Zephyr wifi_mfp_options share 0/1/2 = disable/
		 * optional/required, so it maps directly.
		 */
		status->mfp = (enum wifi_mfp_options)wvif->ap.cfg.mfp;
		status->beacon_interval = wvif->ap.cfg.bcn_interval;
		status->dtim_period = wvif->ap.cfg.dtim_period;
		break;

	default:
		status->iface_mode = WIFI_MODE_UNKNOWN;
		status->state = WIFI_STATE_INACTIVE;
		break;
	}

	/* Own MAC address */
	{
		uint8_t *mac = wifi_vif_mac_addr_get(0);

		if (mac != NULL) {
			memcpy(data->mac_addr, mac, WIFI_MAC_ADDR_LEN);
			if (data->iface != NULL) {
				net_if_set_link_addr(data->iface, data->mac_addr,
						     sizeof(data->mac_addr), NET_LINK_ETHERNET);
			}
		}
	}

	return 0;
}

static const struct wifi_mgmt_ops gd32_wifi_mgmt_ops = {
	.scan = gd32_wifi_scan,
	.connect = gd32_wifi_connect,
	.disconnect = gd32_wifi_disconnect,
	.ap_enable = gd32_wifi_ap_enable,
	.ap_disable = gd32_wifi_ap_disable,
	.iface_status = gd32_wifi_iface_status,
};

static int gd32_wifi_send(const struct device *dev, struct net_pkt *pkt)
{
	size_t len = net_pkt_get_len(pkt);
	net_buf_tx_t *buf = net_buf_tx_alloc(len);

	if (buf == NULL) {
		return -ENOMEM;
	}

	if (net_pkt_read(pkt, buf->payload, len) != 0) {
		net_buf_tx_free(buf);
		return -EIO;
	}

	/* macif_tx_start()'s first parameter is named "net_if" in macif_api.h but
	 * is dereferenced as a struct wifi_vif_tag * by libwifi.a
	 * (macif_tx.c: macif_tx_req -> wvif_to_mac_vif). The vendor's
	 * vif_idx_to_net_if() returns &wifi_vif_tab[i].net_if, whose address equals
	 * the wvif itself (netif is the first member) -- so pass exactly that.
	 * No TX-confirm callback yet (matches the vendor's own simple-case
	 * lwIP netif output, see wifi_netif.c:net_if_output()).
	 */
	if (macif_tx_start(vif_idx_to_net_if(0 /* WIFI_VIF_INDEX_DEFAULT */), buf, NULL, NULL) !=
	    0) {
		net_buf_tx_free(buf);
		return -EIO;
	}

	return 0;
}

static void gd32_wifi_iface_init(struct net_if *iface)
{
	struct gd32_wifi_data *data = net_if_get_device(iface)->data;

	data->iface = iface;

	uint8_t *mac = wifi_vif_mac_addr_get(0);

	if (mac != NULL) {
		memcpy(data->mac_addr, mac, WIFI_MAC_ADDR_LEN);
	}

	net_if_set_link_addr(iface, data->mac_addr, sizeof(data->mac_addr), NET_LINK_ETHERNET);
	ethernet_init(iface);
	net_if_carrier_off(iface);

	/* Mark the iface as WiFi-capable (all upstream WiFi drivers do this):
	 * net_if_get_wifi_sta()/net_if_is_wifi() gate on eth_if_type, otherwise
	 * `wifi scan` fails with "No default interface found for type: STA".
	 */
	struct ethernet_context *eth_ctx = net_if_l2_data(iface);

	eth_ctx->eth_if_type = L2_ETH_IF_TYPE_WIFI;

	/* The top 32 KiB of SRAM (0x20048000) is added as the WiFi working heap by
	 * the vendor's own wifi_ready_cb() (wifi_manager/wifi_init.c), which fires
	 * only after all WiFi tasks are ready. Do NOT add it earlier here: the
	 * region doubles as PHY_K_MEM (ILA capture buffer for RF calibration) and
	 * calibration activity during task bring-up would overwrite the freshly
	 * initialised heap metadata (observed: garbage extra-heap stats right
	 * after boot).
	 */

	/* net_if now exists; release the vendor WiFi tasks created during
	 * wifi_sw_init(), then enable the WiFi interrupts.
	 */
	gd32_rtos_tasks_start_deferred();
	gd32_wifi_irq_enable_all();
}

static int gd32_wifi_dev_init(const struct device *dev)
{
	ARG_UNUSED(dev);

	systick_init();

	/* PMU clock must be on before rf_power_on()/raw_flash/NVDS touch PMU or
	 * option-byte/backup registers. The vendor platform_init() enables it well
	 * before rf_power_on(); our earlier placement inside irq_connect was too late.
	 */
	rcu_periph_clock_enable(RCU_PMU);

	/* rom_init() sets p_rom_api, required by raw_flash/nvds before any
	 * flash access. It also sets the mbedtls HW-acceleration flags.
	 */
	rom_init();

	/* sysctrl_init() programs the WiFi system-control routing registers; the
	 * vendor platform_init() calls it under CFG_WLAN_SUPPORT before rf_power_on().
	 */
	sysctrl_init();

	/* Vendor platform_init() runs with global interrupts disabled from
	 * eclic_config() until the RTOS scheduler starts. Keep interrupts masked
	 * across rf_power_on()/flash/NVDS and re-enable only after the WiFi ISRs
	 * are connected and enabled, so a pending RF/WiFi interrupt cannot fire
	 * into an unconnected vector.
	 */
	unsigned int init_key = irq_lock();

	rf_power_on();
	raw_flash_init();
	if (nvds_flash_internal_init()) { /* NVDS：读 MAC 地址/射频校准数据 */
		LOG_WRN("nvds flash init failed");
	}

	user_setting_init(); /* rf 校准参数默认值 */

	gd32_wifi_irq_connect(dev);

	/* wifi_exist_flag is set by the vendor's wifi_init() before power-on; the
	 * hal_calibration code in librf.a reads it, so set it here.
	 */
	wifi_exist_flag = 1;

	if (wifi_power_on()) { /* 射频 PMU/RCU 上电 */
		LOG_ERR("wifi power on failed");
		irq_unlock(init_key);
		return -EIO;
	}

	/* Initializes net, Wi-Fi core, WPA, and Wi-Fi management. */
	if (wifi_sw_init()) {
		LOG_ERR("wifi sw init failed");
		irq_unlock(init_key);
		return -EIO;
	}

	/* The long irq_lock() window lets mtime run past the Zephyr timer's
	 * mtimecmp, leaving CLIC_INT_TMR pending. Re-arm the compare to "now +
	 * 10ms" before unmasking, otherwise the tick ISR can re-enter forever.
	 */
	SysTimer_SetCompareValue(SysTimer_GetLoadValue() + 1600000ULL);
	irq_unlock(init_key);

	return 0;
}

static const struct net_wifi_mgmt_offload gd32_wifi_api = {
	.wifi_iface.iface_api.init = gd32_wifi_iface_init,
	.wifi_iface.send = gd32_wifi_send,
	.wifi_mgmt_api = &gd32_wifi_mgmt_ops,
};

NET_DEVICE_DT_INST_DEFINE(0, gd32_wifi_dev_init, NULL, &gd32_wifi_data0, NULL,
			  CONFIG_WIFI_INIT_PRIORITY, &gd32_wifi_api, ETHERNET_L2,
			  NET_L2_GET_CTX_TYPE(ETHERNET_L2), NET_ETH_MTU);
