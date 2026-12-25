/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Sets the lwIP NETIF_FLAG_UP / NETIF_FLAG_LINK_UP bits on the vendor's
 * embedded `struct netif` (e.g. &wifi_vif_tab[i].net_if). The vendor lwIP
 * port that used to do this (lwip/port/wifi_netif.c: net_if_up()) is
 * deliberately not compiled in this no-lwIP port, but the vendor DHCP flow
 * (wifi_net_ip.c: wifi_dhcp_start()) still gates on netif_is_up() -- without
 * this the DHCP client is never started (observed: "net_if is not up, stop
 * dhcp" followed by "WIFI_MGMT: DHCP: IP request timeout!").
 *
 * Vendor-side translation unit: includes the real lwIP netif.h so the
 * flags offset matches wifi_net_ip.c's netif_is_up() exactly. Do NOT include
 * Zephyr net headers here (symbol/prototype clashes, see gd32_wifi_net.c).
 */

#include "lwip/netif.h"

void gd32_vendor_netif_set_up(void *netif, int up)
{
	struct netif *n = (struct netif *)netif;

	if (n == NULL) {
		return;
	}

	if (up) {
		n->flags |= (uint8_t)(NETIF_FLAG_UP | NETIF_FLAG_LINK_UP);
	} else {
		n->flags &= (uint8_t)~(NETIF_FLAG_UP | NETIF_FLAG_LINK_UP);
	}
}
