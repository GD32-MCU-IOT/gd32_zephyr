/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Shared types between the Zephyr-side (gd32_wifi_net_zephyr.c) and the
 * vendor-side (gd32_wifi_net.c) of the GD32VW55x WiFi data-path bridge.
 *
 * This header is safe to include from BOTH sides: it only forward-declares
 * the vendor buffer handle types as opaque pointers, so the Zephyr side never
 * has to pull in MSDK/macsw/import/lwip_import.h (which would clash with
 * Zephyr's own net_if.h prototypes). The vendor side gets the real struct
 * definitions from lwip_import.h as usual.
 */

#ifndef ZEPHYR_DRIVERS_WIFI_GD32_GD32_WIFI_NET_H_
#define ZEPHYR_DRIVERS_WIFI_GD32_GD32_WIFI_NET_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque vendor RX buffer handle. On the vendor side this is
 * `struct pbuf_custom *` (lwip_import.h: typedef ... net_buf_rx_t); the
 * Zephyr side only ever passes it through to free_fn(), so an incomplete
 * type is sufficient and keeps the two header namespaces separate.
 */
typedef struct pbuf_custom net_buf_rx_t;

/* Prototype for the vendor's buffer-free callback (lwip_import.h). */
typedef void (*net_buf_free_fn)(void *net_buf);

/* Vendor RX entry point, implemented in gd32_wifi_net_zephyr.c and called
 * from libwifi.a's RX path.
 */
int net_if_input(net_buf_rx_t *buf, void *net_if, void *addr, uint16_t len,
		 net_buf_free_fn free_fn);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_DRIVERS_WIFI_GD32_GD32_WIFI_NET_H_ */
