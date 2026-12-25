/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * GD32VW55x NAN USD (Unsynchronized Service Discovery) shell commands, a port
 * of the nan_* commands of the vendor MSDK app/cmd_shell.c on top of
 * MSDK/wifi_manager/wifi_nan_usd.c. Built when CONFIG_WIFI_GD32_NAN_USD and
 * CONFIG_SHELL are set; the former also defines the vendor CFG_NAN_USD macro.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/shell/shell.h>

#include <wifi_nan_usd.h>

#ifdef CFG_NAN_USD

static int cmd_nan_pub(const struct shell *sh, size_t argc, char **argv)
{
	int freq = WIFI_NAN_USD_DEF_FREQ, ttl = WIFI_NAN_USD_DEF_TTL;

	if (argc >= 3) {
		freq = atoi(argv[2]);
	}
	if (argc >= 4) {
		ttl = atoi(argv[3]);
	}
	wifi_nan_usd_publish(argv[1], freq, ttl, argc == 5 ? argv[4] : NULL);
	return 0;
}

static int cmd_nan_sub(const struct shell *sh, size_t argc, char **argv)
{
	int freq = WIFI_NAN_USD_DEF_FREQ, ttl = WIFI_NAN_USD_DEF_TTL;

	if (argc >= 3) {
		freq = atoi(argv[2]);
	}
	if (argc >= 4) {
		ttl = atoi(argv[3]);
	}
	wifi_nan_usd_subscribe(argv[1], freq, ttl);
	return 0;
}

static int cmd_nan_tx(const struct shell *sh, size_t argc, char **argv)
{
	if (wifi_nan_usd_transmit(atoi(argv[1]), atoi(argv[2]), argv[3], argv[4])) {
		return -EIO;
	}
	shell_print(sh, "NAN: transmit OK");
	return 0;
}

static int cmd_nan_cancel(const struct shell *sh, size_t argc, char **argv)
{
	int ret;

	if (!strcmp(argv[1], "pub")) {
		ret = wifi_nan_usd_cancel_publish(atoi(argv[2]));
	} else if (!strcmp(argv[1], "sub")) {
		ret = wifi_nan_usd_cancel_subscribe(atoi(argv[2]));
	} else {
		shell_error(sh, "Usage: nan cancel <pub|sub> <id>");
		return -EINVAL;
	}
	if (ret) {
		return -EIO;
	}
	shell_print(sh, "NAN: cancel OK");
	return 0;
}

static int cmd_nan_flush(const struct shell *sh, size_t argc, char **argv)
{
	if (wifi_nan_usd_flush()) {
		return -EIO;
	}
	shell_print(sh, "NAN: flush OK");
	return 0;
}

static int cmd_nan_prov_wait(const struct shell *sh, size_t argc, char **argv)
{
	int freq = WIFI_NAN_USD_DEF_FREQ, ttl = WIFI_NAN_USD_DEF_TTL;

	if (argc >= 2) {
		freq = atoi(argv[1]);
	}
	if (argc >= 3) {
		ttl = atoi(argv[2]);
	}
	wifi_nan_usd_prov_enrollee_start(freq, ttl);
	return 0;
}

static int cmd_nan_prov_send(const struct shell *sh, size_t argc, char **argv)
{
	int freq = WIFI_NAN_USD_DEF_FREQ;
	const char *password = NULL;

	if (argc >= 3 && strcmp(argv[2], "NULL")) {
		password = argv[2];
	}
	if (argc == 4) {
		freq = atoi(argv[3]);
	}
	wifi_nan_usd_prov_configurator_start(argv[1], password, freq);
	return 0;
}

#define NAN_DEF_FREQ_STR STRINGIFY(WIFI_NAN_USD_DEF_FREQ)
#define NAN_DEF_TTL_STR  STRINGIFY(WIFI_NAN_USD_DEF_TTL)

SHELL_STATIC_SUBCMD_SET_CREATE(
	sub_nan,
	SHELL_CMD_ARG(pub, NULL,
		      "Publish a service\n"
		      "Usage: nan pub <service_name> [freq] [ttl] [ssi_hex]\n"
		      "freq: MHz, default " NAN_DEF_FREQ_STR
		      "; ttl: seconds, default " NAN_DEF_TTL_STR,
		      cmd_nan_pub, 2, 3),
	SHELL_CMD_ARG(sub, NULL,
		      "Active subscribe a service\n"
		      "Usage: nan sub <service_name> [freq] [ttl]\n"
		      "freq: MHz, default " NAN_DEF_FREQ_STR
		      "; ttl: seconds, default " NAN_DEF_TTL_STR,
		      cmd_nan_sub, 2, 2),
	SHELL_CMD_ARG(tx, NULL,
		      "Transmit a follow-up frame\n"
		      "Usage: nan tx <handle> <peer_instance_id> <peer_mac> <ssi_hex>\n"
		      "handle: local publish_id/subscribe_id; peer_mac: xx:xx:xx:xx:xx:xx",
		      cmd_nan_tx, 5, 0),
	SHELL_CMD_ARG(cancel, NULL,
		      "Cancel a publish or subscribe\n"
		      "Usage: nan cancel <pub|sub> <id>",
		      cmd_nan_cancel, 3, 0),
	SHELL_CMD_ARG(flush, NULL,
		      "Flush all NAN USD services\n"
		      "Usage: nan flush",
		      cmd_nan_flush, 1, 0),
	SHELL_CMD_ARG(prov_wait, NULL,
		      "Enrollee: publish \"" WIFI_NAN_USD_PROV_SERVICE
		      "\" and wait for credentials\n"
		      "Usage: nan prov_wait [freq] [ttl]",
		      cmd_nan_prov_wait, 1, 2),
	SHELL_CMD_ARG(prov_send, NULL,
		      "Configurator: subscribe \"" WIFI_NAN_USD_PROV_SERVICE
		      "\" and send AP credentials\n"
		      "Usage: nan prov_send <ssid> [password] [freq]\n"
		      "password \"NULL\" means open AP, e.g. nan prov_send OPEN_AP NULL 2412",
		      cmd_nan_prov_send, 2, 2),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(nan, &sub_nan, "Wi-Fi Aware NAN USD commands", NULL);

#endif /* CFG_NAN_USD */
