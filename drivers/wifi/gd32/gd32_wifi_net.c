/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Implements the VENDOR side of MSDK/macsw/import/lwip_import.h for Zephyr,
 * *without* vendoring real lwIP: the vendor libraries only need a memory
 * block shaped like lwIP's `struct pbuf` (guaranteed layout, see
 * lwip_import.h) -- they never dereference lwIP internals beyond that, so we
 * back it with our own allocator (k_malloc) here.
 *
 * This file is split from the Zephyr-facing bridge to keep the two header
 * namespaces apart: lwip_import.h redeclares net_if_up()/net_if_down() with
 * a `void *` signature that conflicts with Zephyr's `struct net_if *`
 * prototypes at compile time. The Zephyr-side pieces (net_if_input bridging
 * to net_pkt/net_recv_data, the __wrap_net_if_up/down bodies, and the
 * loopback/control BSD sockets) live in gd32_wifi_net_zephyr.c, which only
 * includes Zephyr headers. The --wrap=net_if_up/down redirection (see
 * CMakeLists.txt) is link-time only and operates on the blob's references.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Vendor-side translation unit: include ONLY the vendor lwIP-compat headers.
 * Zephyr's net_if.h/socket.h are deliberately NOT included here -- their
 * net_if_up()/net_if_down()/net_l2_send() prototypes clash with the vendor
 * ones below. The Zephyr-side bridge (net_if_input, __wrap_net_if_up/down,
 * the loopback/control sockets) lives in gd32_wifi_net_zephyr.c. The opaque
 * buffer handle types shared by both come from gd32_wifi_net.h.
 */
#include <zephyr/kernel.h> /* k_malloc/k_free for the pbuf backing store */

#include <lwip_import.h>
#include <macif_api.h> /* cb_macif_tx, macif_tx_start() */

#define TX_HEADROOM NET_AL_TX_HEADROOM

/* Backing allocation for a net_buf_tx_t (== struct pbuf). Only the fields
 * required by lwip_import.h's documented layout are meaningful to the
 * vendor side; `data[]` is our own addition and safe because the vendor
 * code only ever follows `payload`, never sizeof(struct pbuf).
 */
struct gd32_tx_buf {
	struct pbuf hdr;
	uint8_t data[];
};

net_buf_tx_t *net_buf_tx_alloc(uint32_t length)
{
	struct gd32_tx_buf *buf = k_malloc(sizeof(*buf) + TX_HEADROOM + length);

	if (buf == NULL) {
		return NULL;
	}

	memset(&buf->hdr, 0, sizeof(buf->hdr));
	buf->hdr.payload = &buf->data[TX_HEADROOM];
	buf->hdr.tot_len = (uint16_t)length;
	buf->hdr.len = (uint16_t)length;
	buf->hdr.ref = 1;

	return &buf->hdr;
}

net_buf_tx_t *net_buf_tx_alloc_ref(uint32_t length)
{
	/* No external-payload/zero-copy support yet; behaves like net_buf_tx_alloc(). */
	return net_buf_tx_alloc(length);
}

static void gd32_tx_buf_free(net_buf_tx_t *buf)
{
	struct pbuf *p = buf;

	while (p != NULL) {
		struct pbuf *next = p->next;

		k_free(CONTAINER_OF(p, struct gd32_tx_buf, hdr));
		p = next;
	}
}

void net_buf_tx_pbuf_free(net_buf_tx_t *buf)
{
	gd32_tx_buf_free(buf);
}

void net_buf_tx_free(net_buf_tx_t *buf)
{
	gd32_tx_buf_free(buf);
}

void net_buf_tx_cat(net_buf_tx_t *buf1, net_buf_tx_t *buf2)
{
	struct pbuf *tail = buf1;

	while (tail->next != NULL) {
		tail->tot_len += buf2->tot_len;
		tail = tail->next;
	}
	tail->tot_len += buf2->tot_len;
	tail->next = buf2;
}

void *net_buf_tx_info(net_buf_tx_t *buf, uint16_t *tot_len, int *seg_cnt, uint32_t seg_addr[],
		      uint16_t seg_len[])
{
	int max_segs = *seg_cnt;
	int idx = 0;
	void *headroom = (uint8_t *)buf->payload - TX_HEADROOM;

	*tot_len = buf->tot_len;

	for (struct pbuf *p = buf; p != NULL && idx < max_segs; p = p->next, idx++) {
		seg_addr[idx] = (uint32_t)(uintptr_t)p->payload;
		seg_len[idx] = p->len;
	}
	*seg_cnt = idx;

	return headroom;
}

/* The RX path (net_if_input) and the loopback/control sockets live in
 * gd32_wifi_net_zephyr.c -- they need Zephyr's net_pkt/socket APIs which
 * clash with the vendor headers used below. See that file.
 */

/* ---------------------------------------------------------------------------
 * Vendor L2 (EAPOL) transmit path -- replacement for wifi_netif.c's
 * net_init()/net_l2_send(), which are built on lwIP (pbuf_alloc / struct
 * netif / netif_is_up) and therefore cannot be compiled in this no-lwIP port.
 *
 * libwpas.a (wpas_eapol_send) -> net_l2_send() -> macif_tx_start() is the
 * only path that matters here; the l2_filter[]/net_l2_socket_* part of
 * wifi_netif.c is only used by the WPA supplicant's l2_packet_gdwifi.c
 * and is intentionally omitted.
 * -------------------------------------------------------------------------
 */

/* Same handle types as the vendor's (rtos_import.h: typedef void *_sema/_mutex). */
typedef void *os_sema_t;
typedef void *os_mutex_t;

static os_sema_t gd32_l2_sema;
static os_mutex_t gd32_l2_mutex;

/* Vendor sys_* primitives (soc/gd/gd32/gd32vw55x/gd32_rtos_shim.c) */
extern int32_t sys_sema_init_ext(os_sema_t *sema, int max_count, int init_count);
extern void sys_sema_up(os_sema_t *sema);
extern int32_t sys_sema_down(os_sema_t *sema, uint32_t timeout_ms);
extern int sys_mutex_init(os_mutex_t *mutex);
extern int32_t sys_mutex_get(os_mutex_t *mutex);
extern void sys_mutex_put(os_mutex_t *mutex);

/* Vendor macif API (macsw/export/macif_api.h) */
extern int macif_tx_start(void *net_if, net_buf_tx_t *net_buf, cb_macif_tx cfm_cb,
			  void *cfm_cb_arg);

/* Vendor vif table accessors (wifi_manager/wifi_vif.c) */
extern uint8_t *wifi_vif_mac_addr_get(int vif_idx);
extern int wvif_to_vif_idx(void *wvif);

/* wifi_sw_init() calls this; replaces wifi_netif.c:net_init(). Only the L2
 * sync primitives are needed by the no-lwIP net_l2_send() below.
 */
int net_init(void)
{
	if (sys_sema_init_ext(&gd32_l2_sema, 1, 0) != 0) {
		return -1;
	}
	if (sys_mutex_init(&gd32_l2_mutex) != 0) {
		return -1;
	}
	return 0;
}

/* TX-confirm callback given to macif_tx_start(); unblocks net_l2_send(). */
static void gd32_net_l2_send_cfm(uint32_t frame_id, bool acknowledged, void *arg)
{
	ARG_UNUSED(frame_id);

	if (arg != NULL) {
		*((bool *)arg) = acknowledged;
	}
	sys_sema_up(&gd32_l2_sema);
}

/* Drop-in replacement for wifi_netif.c:net_l2_send(), without lwIP.
 *
 * `net_if` is the vendor handle (&wifi_vif_tab[i].net_if, whose address ==
 * the wvif). When dst_addr != NULL we build a 14-byte Ethernet header
 * contiguous with the payload at buf->payload -- the descriptor headroom that
 * net_buf_tx_info() exposes (payload - NET_AL_TX_HEADROOM) must stay intact,
 * so the eth header is NOT prepended into the headroom.
 *
 * Blocks until the MAC confirms transmission (EAPOL key frames must be on
 * the air before the supplicant programs crypto keys).
 */
int net_l2_send(void *net_if, const uint8_t *data, int data_len, uint16_t ethertype,
		const uint8_t *dst_addr, bool *ack)
{
	net_buf_tx_t *buf;
	int res;
	uint16_t total = (uint16_t)data_len;
	bool need_hdr = (dst_addr != NULL);
	uint8_t *payload;

	if (data == NULL || data_len <= 0) {
		return -1;
	}

	if (need_hdr) {
		total += 14; /* sizeof(struct eth_hdr) */
	}

	buf = net_buf_tx_alloc(total);
	if (buf == NULL) {
		return -2;
	}

	payload = buf->payload;

	if (need_hdr) {
		uint8_t *src = wifi_vif_mac_addr_get(wvif_to_vif_idx(net_if));

		if (src == NULL) {
			net_buf_tx_free(buf);
			return -1;
		}

		/* Build the frame as [eth hdr][payload] CONTIGUOUS starting at
		 * buf->payload -- do NOT shift payload back into the headroom.
		 * net_buf_tx_info() locates the macif TX descriptor at
		 * (payload - NET_AL_TX_HEADROOM), so if payload is moved down by the
		 * 14-byte eth prepend the descriptor lands OUTSIDE the reserved
		 * headroom and the MAC is handed a corrupt descriptor -> the frame is
		 * never transmitted (the EAPOL TX-confirm timeout we were chasing).
		 * net_buf_tx_alloc() already reserved 14 extra bytes in `total`.
		 */
		memcpy(payload, dst_addr, 6);
		memcpy(payload + 6, src, 6);
		payload[12] = (uint8_t)(ethertype >> 8);
		payload[13] = (uint8_t)(ethertype & 0xff);
		memcpy(payload + 14, data, data_len);
		/* buf->payload stays at the frame start; buf->len/tot_len already == total */
	} else {
		memcpy(payload, data, data_len);
	}

	/* Serialize L2 transmits so the TX-confirm semaphore below pairs with
	 * the right frame.
	 */
	sys_mutex_get(&gd32_l2_mutex);

	res = macif_tx_start(net_if, buf, gd32_net_l2_send_cfm, ack);

	/* Block until the MAC confirms transmission (vendor semantics:
	 * sys_sema_down(sem, 0) == K_FOREVER in our shim).
	 */
	(void)sys_sema_down(&gd32_l2_sema, 0);

	sys_mutex_put(&gd32_l2_mutex);

	return res;
}

/* --- Control-plane / loopback sockets (lwip_* / net_lpbk_socket_*) ---
 * Moved to gd32_wifi_net_zephyr.c: they forward to Zephyr's zsock_* API,
 * whose <zephyr/net/socket.h> must not be mixed with lwip_import.h here.
 */
