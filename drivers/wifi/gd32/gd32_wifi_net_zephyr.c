/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Zephyr-side network bridge for the GD32VW55x WiFi driver.
 *
 * This translation unit deliberately includes ONLY Zephyr networking headers
 * (net_if.h / net_pkt.h / socket.h). It must NOT include the vendor
 * MSDK/macsw/import/lwip_import.h, because that header redeclares
 * net_if_up()/net_if_down() with a `void *` signature that conflicts with
 * Zephyr's `struct net_if *` prototypes at *compile* time (the
 * -Wl,--wrap=... trick in CMakeLists.txt only resolves the *link*-time
 * symbol redirection, not the C type clash).
 *
 * The vendor-facing functions (pbuf allocator, net_l2_send, the actual
 * __wrap_net_if_up/down bodies) live in gd32_wifi_net.c, which includes only
 * the vendor headers.
 */

#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <stdbool.h>

#include <zephyr/kernel.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/dhcpv4.h>
#include <zephyr/net/dhcpv4_server.h>

#include "gd32_wifi_net.h"

/* gd32_wifi.c: maps a vendor wvif (== the net_if pointer libwifi.a passes
 * back) to the Zephyr net_if.
 */
extern struct net_if *gd32_wifi_net_if_from_wvif(void *wvif);

/* wifi_manager/wifi_wpa.c: EAPOL RX entry point for the libwpas.a path.
 * First arg is the vendor wvif; it filters non-EAPOL ethertypes internally.
 */
extern int wifi_wpa_rx_eapol_event(void *wvif, uint16_t type, uint8_t *data, uint32_t len);

#define GD32_ETH_P_EAPOL 0x888EU
#define GD32_ETH_HDR_LEN 14U

/* Vendor RX entry point (libwifi.a -> here). `buf`/`free_fn` are opaque
 * vendor RX-slot handles that we never dereference on the Zephyr side; we
 * only copy `len` bytes out of `addr` and then release the slot.
 */
int net_if_input(net_buf_rx_t *buf, void *net_if, void *addr, uint16_t len, net_buf_free_fn free_fn)
{
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);
	struct net_pkt *pkt;
	const uint8_t *frame = addr;

	if (iface == NULL) {
		free_fn(buf);
		return -1;
	}

	/* Some APs echo a station's own broadcast/multicast frames back into the
	 * BSS without excluding the originator (observed on a phone hotspot: our
	 * DAD Neighbor Solicitation was returned verbatim, which the IPv6 stack
	 * treats as an address conflict and then drops the autoconfigured
	 * address). No legitimate peer can use our source MAC, so drop any such
	 * frame right at the entry point.
	 */
	const struct net_linkaddr *ll = net_if_get_link_addr(iface);

	if (len >= GD32_ETH_HDR_LEN && ll->len == 6U && memcmp(frame + 6, ll->addr, 6U) == 0) {
		free_fn(buf);
		return 0; /* swallowed by design, not an error */
	}

	/* EAPOL frames (WPA 4-way handshake) belong to libwpas.a, not to the
	 * Zephyr IP stack. This mirrors the vendor's
	 * LWIP_HOOK_UNKNOWN_ETH_PROTOCOL -> net_eth_receive() path.
	 */
	if (len >= GD32_ETH_HDR_LEN && frame[12] == (uint8_t)(GD32_ETH_P_EAPOL >> 8) &&
	    frame[13] == (uint8_t)(GD32_ETH_P_EAPOL & 0xff)) {
		/* wifi_wpa_rx_eapol_event() copies the frame internally. */
		wifi_wpa_rx_eapol_event(net_if, GD32_ETH_P_EAPOL, (uint8_t *)frame, len);
		free_fn(buf);
		return 0;
	}

	pkt = net_pkt_rx_alloc_with_buffer(iface, len, AF_UNSPEC, 0, K_NO_WAIT);

	if (pkt == NULL || net_pkt_write(pkt, addr, len) != 0) {
		if (pkt != NULL) {
			net_pkt_unref(pkt);
		}
		free_fn(buf);
		return -1;
	}

	/* Content copied into pkt; reclaim the vendor RX slot immediately. */
	free_fn(buf);

	if (net_recv_data(iface, pkt) < 0) {
		net_pkt_unref(pkt);
		return -1;
	}

	return 0;
}

/* --- Control-plane / loopback sockets (scan/DHCP/wpa_supplicant IPC) -------
 * The vendor code uses plain BSD sockets for these; forward straight to
 * Zephyr's native socket layer instead of vendoring lwIP for it.
 */

int lwip_socket(int domain, int type, int protocol)
{
	return zsock_socket(domain, type, protocol);
}

int lwip_send(int s, const void *dataptr, size_t size, int flags)
{
	return zsock_send(s, dataptr, size, flags);
}

int lwip_recv(int s, void *mem, size_t len, int flags)
{
	return zsock_recv(s, mem, len, flags);
}

int lwip_close(int s)
{
	return zsock_close(s);
}

int net_lpbk_socket_create(int protocol)
{
	return zsock_socket(AF_INET, SOCK_DGRAM, protocol);
}

/* Loopback IPv4 address 127.0.0.1 in host byte order. Zephyr has no numeric
 * INADDR_LOOPBACK macro (only the INADDR_LOOPBACK_INIT in6_addr initializer),
 * so spell it out for the sockaddr_in s_addr assignment below.
 */
#define GD32_INADDR_LOOPBACK 0x7f000001U

int net_lpbk_socket_bind(int sock_recv, uint32_t port)
{
	struct sockaddr_in addr = {
		.sin_family = AF_INET,
		.sin_port = htons((uint16_t)port),
		.sin_addr.s_addr = htonl(GD32_INADDR_LOOPBACK),
	};

	return zsock_bind(sock_recv, (struct sockaddr *)&addr, sizeof(addr));
}

int net_lpbk_socket_connect(int sock_send, uint32_t port)
{
	struct sockaddr_in addr = {
		.sin_family = AF_INET,
		.sin_port = htons((uint16_t)port),
		.sin_addr.s_addr = htonl(GD32_INADDR_LOOPBACK),
	};

	return zsock_connect(sock_send, (struct sockaddr *)&addr, sizeof(addr));
}

/* --- libwifi.a net_if_up/down redirection ----------------------------------
 * libwifi.a calls net_if_up()/net_if_down() with a `void *` handle that is
 * the VENDOR's embedded lwIP `struct netif` (&wifi_vif_tab[i].net_if), NOT a
 * Zephyr net_if -- never forward it to Zephyr APIs directly (a blind cast
 * made __real_net_if_*() walk garbage and log "Failed to update oper
 * state"). The vendor calls these at association up/down, i.e. link state,
 * so map them to Zephyr carrier on/off for the Zephyr net_if (looked up via
 * gd32_wifi_net_if_from_wvif) and separately maintain the vendor netif's
 * lwIP flags that netif_is_up() reads (gd32_vendor_netif_set_up()).
 */
extern void gd32_vendor_netif_set_up(void *netif, int up);
extern void gd32_wifi_sync_mac(void);

void __wrap_net_if_up(void *net_if)
{
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);

	gd32_vendor_netif_set_up(net_if, 1);
	if (iface != NULL) {
		/* Must precede carrier-on: the link address is read-only once the
		 * iface is RUNNING, and DHCP needs the real chaddr.
		 */
		gd32_wifi_sync_mac();
		net_if_carrier_on(iface);
	}
}

void __wrap_net_if_down(void *net_if)
{
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);

	gd32_vendor_netif_set_up(net_if, 0);
	if (iface != NULL) {
		net_if_carrier_off(iface);
	}
}

/* mgmt_dhcp_polling() also calls net_if_set_default(vendor_netif) once DHCP
 * succeeds; without a wrap it would resolve to Zephyr's net_if_set_default()
 * and stash a lwIP struct into Zephyr's default-iface slot.
 */
extern void __real_net_if_set_default(struct net_if *iface);

void __wrap_net_if_set_default(void *net_if)
{
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);

	if (iface != NULL) {
		__real_net_if_set_default(iface);
	}
}

/* --- newlib libm errno shim -------------------------------------------------
 * We build with the minimal libc (the Nuclei prebuilt newlib is single-threaded
 * and incompatible with Zephyr's MULTITHREADING newlib hooks). The toolchain's
 * libm.a (linked for frexp/ceil/floor/ldexp in wifi_shell.c) references
 * newlib's __errno() from s_ldexp.c. Provide it on top of Zephyr's per-thread
 * errno so libm links and reports ERANGE etc. correctly.
 */
int *__errno(void);

int *__errno(void)
{
	/* `errno` is a macro for (*z_errno()); &errno therefore yields the
	 * per-thread errno pointer z_errno() returns.
	 */
	return &errno;
}

/* =============================================================================
 * Vendor net_if / DHCP / DNS shims
 * -----------------------------------------------------------------------------
 * The vendor SDK implements these in lwip/lwip/port/*.c on top of lwIP.
 * Per the port plan we do NOT compile that directory; the data path already
 * goes through Zephyr (net_recv_data / net_l2_send), so the remaining
 * control-plane functions are reimplemented here against Zephyr APIs:
 *   - DHCP client  -> Zephyr net_dhcpv4_*()
 *   - DHCP server  -> stubbed (STA-only scope: scan/connect)
 *   - DNS set/get  -> stubbed (Zephyr manages DNS via its own resolver)
 *   - IP get/set   -> read/write the Zephyr iface's IPv4 config
 *   - low power    -> stubbed off (always "busy", never enters LPDS)
 * =============================================================================
 */

/* net_if_add(void *net_if, mac, ip, mask, gw, void *vif_priv): the vendor
 * passes &wvif->net_if as the token and wvif itself as vif_priv. The Zephyr
 * iface is already registered by gd32_wifi.c, so this only needs to succeed.
 */
int net_if_add(void *net_if, const uint8_t *mac_addr, const uint32_t *ipaddr,
	       const uint32_t *netmask, const uint32_t *gw, void *vif_priv)
{
	ARG_UNUSED(net_if);
	ARG_UNUSED(mac_addr);
	ARG_UNUSED(ipaddr);
	ARG_UNUSED(netmask);
	ARG_UNUSED(gw);
	ARG_UNUSED(vif_priv);
	return 0;
}

int net_if_remove(void *net_if)
{
	ARG_UNUSED(net_if);
	return 0;
}

const uint8_t *net_if_get_mac_addr(void *net_if)
{
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);

	if (iface == NULL) {
		return NULL;
	}
	return net_if_get_link_addr(iface)->addr;
}

void *net_if_find_from_name(const char *name)
{
	ARG_UNUSED(name);
	/* Single-STA build: the vendor only ever looks up the default iface. */
	return gd32_wifi_net_if_from_wvif(NULL);
}

/* NOTE: no net_if_get_name() shim here -- Zephyr 4.2 already provides
 * net_if_get_name(struct net_if *, char *, int) in subsys/net/ip/net_if.c,
 * and nothing in the prebuilt vendor libraries references the vendor
 * variant, so a second definition would only clash.
 */

void net_if_set_ip(void *net_if, uint32_t ip, uint32_t mask, uint32_t gw)
{
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);
	struct in_addr a, m;

	if (iface == NULL) {
		return;
	}

	if (ip == 0U) {
		/* Vendor "clear the address" call (wifi_net_ip.c: IP_ADDR_NONE at
		 * every mode switch). Do NOT net_if_ipv4_addr_add(0.0.0.0) -- it
		 * occupies the single IPv4 unicast slot as a MANUAL address and DHCP
		 * can then never add the leased address (observed: "Failed to add
		 * IPv4 addr to iface" on every DHCP ACK, address stays unassigned).
		 * Remove whatever is there instead.
		 */
		struct net_if_ipv4 *ipv4 = iface->config.ip.ipv4;

		if (ipv4 != NULL && ipv4->unicast[0].ipv4.is_used) {
			net_if_ipv4_addr_rm(iface, &ipv4->unicast[0].ipv4.address.in_addr);
		}
		return;
	}

	a.s_addr = ip; /* vendor lwIP convention: network byte order, no htonl */
	if (net_if_ipv4_addr_add(iface, &a, NET_ADDR_MANUAL, 0) != NULL) {
		m.s_addr = mask;
		net_if_ipv4_set_netmask_by_addr(iface, &a, &m);
	}
	a.s_addr = gw;
	net_if_ipv4_set_gw(iface, &a);
}

int net_if_get_ip(void *net_if, uint32_t *ip, uint32_t *mask, uint32_t *gw)
{
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);
	struct net_if_ipv4 *ipv4;

	if (iface == NULL || iface->config.ip.ipv4 == NULL) {
		return -1;
	}
	ipv4 = iface->config.ip.ipv4;
	/* Vendor lwIP convention (wifi_netif.c): addresses are returned as raw
	 * network-order uint32_t (the wire bytes in memory order), which is also
	 * Zephyr's in_addr.s_addr storage -- so NO ntohl() here. The vendor prints
	 * them with IP_ARG() which emits the low byte first; converting would
	 * display them byte-swapped (observed: "IPv4 addr got 185.1.168.192"
	 * instead of 192.168.1.185).
	 */
	if (ip != NULL) {
		*ip = (ipv4->unicast[0].ipv4.is_used) ? ipv4->unicast[0].ipv4.address.in_addr.s_addr
						      : 0U;
	}
	if (mask != NULL) {
		*mask = ipv4->unicast[0].netmask.s_addr;
	}
	if (gw != NULL) {
		*gw = ipv4->gw.s_addr;
	}
	return 0;
}

/* Gratuitous ARP after DHCP: Zephyr sends it from its own IPv4/ARP layer when
 * the address is added (CONFIG_ARP_GRATUITOUS...). Nothing to do here.
 */
void net_if_send_gratuitous_arp(void *net_if)
{
	ARG_UNUSED(net_if);
}

bool net_if_is_static_ip(void)
{
	return false; /* DHCP client is used */
}

/* --- DHCP client: forward to Zephyr net_dhcpv4 --- */

extern uint32_t wifi_vif_history_ip_get(void);

int net_dhcp_start(void *net_if)
{
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);

	if (iface == NULL) {
		return -1;
	}

	/* Zephyr keeps the last lease in requested_ip across stop/start and, with
	 * CONFIG_NET_DHCPV4_INIT_REBOOT, re-REQUESTs it on the next start. After
	 * switching to another AP that server stays silent (RFC 2131 4.3.2) and
	 * the 3 INIT-REBOOT retries outlast the vendor's 20 s DHCP polling
	 * (observed: first DHCP after changing AP always timed out). Follow the
	 * vendor rule instead: reuse the address only while history_ip is set,
	 * which wifi_management_connect() clears when the SSID changes.
	 */
	if (iface->config.dhcpv4.state == NET_DHCPV4_DISABLED && wifi_vif_history_ip_get() == 0U) {
		iface->config.dhcpv4.requested_ip.s_addr = NET_INADDR_ANY;
	}

	net_dhcpv4_start(iface);
	return 0;
}

void net_dhcp_stop(void *net_if)
{
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);

	if (iface != NULL) {
		net_dhcpv4_stop(iface);
	}
}

int net_dhcp_release(void *net_if)
{
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);

	/* Startup calls wifi_set_vif_ip(IP_ADDR_NONE) before Zephyr's net_if
	 * registration has run gd32_wifi_iface_init(), so the iface lookup can be
	 * NULL here. With no DHCP lease there is nothing to release; report
	 * success instead of logging a spurious "Failed to release DHCP".
	 */
	if (iface == NULL) {
		return 0;
	}
	net_dhcpv4_stop(iface);
	return 0;
}

bool net_dhcp_address_obtained(void *net_if)
{
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);

	if (iface == NULL || iface->config.ip.ipv4 == NULL) {
		return false;
	}
	return iface->config.ip.ipv4->unicast[0].ipv4.is_used &&
	       !net_ipv4_is_addr_unspecified(
		       &iface->config.ip.ipv4->unicast[0].ipv4.address.in_addr);
}

/* --- DHCP server (AP mode): forward to Zephyr net_dhcpv4_server --- */

int net_dhcpd_start(void *net_if)
{
#if defined(CONFIG_NET_DHCPV4_SERVER)
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);
	struct net_if_ipv4 *ipv4;
	struct in_addr base;

	if (iface == NULL) {
		return -1;
	}
	ipv4 = iface->config.ip.ipv4;
	if (ipv4 == NULL || !ipv4->unicast[0].ipv4.is_used) {
		return -1;
	}

	/* Lease pool base: the AP's own subnet with the host octet moved up to
	 * .100. Copy the installed AP address and set the 4th byte (the host part
	 * for the /24 the vendor uses); accessing s_addr as a byte array keeps this
	 * endian-agnostic. The server increments that octet per lease
	 * (htonl(ntohl(base)+i)), giving a pool of .100 .. .100+ADDR_COUNT-1.
	 */
	base = ipv4->unicast[0].ipv4.address.in_addr;
	((uint8_t *)&base.s_addr)[3] = 100;

	return net_dhcpv4_server_start(iface, &base);
#else
	ARG_UNUSED(net_if);
	return -1; /* DHCP server not enabled */
#endif
}

void net_dhcpd_stop(void *net_if)
{
#if defined(CONFIG_NET_DHCPV4_SERVER)
	struct net_if *iface = gd32_wifi_net_if_from_wvif(net_if);

	if (iface != NULL) {
		net_dhcpv4_server_stop(iface);
	}
#else
	ARG_UNUSED(net_if);
#endif
}

int dhcpd_delete_ipaddr_by_macaddr(uint8_t *mac)
{
	ARG_UNUSED(mac);
	return -1;
}

/* --- DNS: Zephyr owns DNS configuration; vendor hooks become no-ops --- */

int net_set_dns(uint32_t dns_server)
{
	ARG_UNUSED(dns_server);
	return 0;
}

int net_get_dns(uint32_t *dns_server)
{
	if (dns_server == NULL) {
		return -1;
	}
	*dns_server = 0U;
	return 0;
}

/* --- misc vendor helpers -------------------------------------------------- */

uint16_t lwip_htons(uint16_t x)
{
	return __builtin_bswap16(x);
}

/* --- low-power note --------------------------------------------------------
 * wifi_lpds_enter/exit/preconfig, wlan_exti_enter/exit, wifi_is_not_idle and
 * the wifi_wakelock_* functions are provided by the SDK platform layer
 * (plf/src/gd32vw55x_platform.c, compiled in drivers/wifi/gd32/CMakeLists.txt)
 * -- do NOT stub them here or the link fails with duplicate definitions.
 */
