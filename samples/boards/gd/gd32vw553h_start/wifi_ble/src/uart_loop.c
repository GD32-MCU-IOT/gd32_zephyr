/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * "uart_loop" shell command: send text on one UART and check it arrives on
 * another (or the same one with TX/RX shorted).
 */

#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <string.h>

#if defined(CONFIG_UART_SHELL)

#define UART_LOOP_BYTE_TIMEOUT_MS 10

static int cmd_uart_loop(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *tx = shell_device_get_binding(argv[1]);
	const struct device *rx = shell_device_get_binding(argv[2]);
	const char *msg = argv[3];
	size_t len = strlen(msg);
	unsigned char c;

	if ((tx == NULL) || (rx == NULL) || !DEVICE_API_IS(uart, tx) || !DEVICE_API_IS(uart, rx)) {
		shell_error(sh, "UART device not found");
		return -ENODEV;
	}

	while (uart_poll_in(rx, &c) == 0) {
	}
	(void)uart_err_check(rx);

	/* Byte by byte: the RX data register holds a single byte. */
	for (size_t i = 0; i < len; i++) {
		int64_t end = k_uptime_get() + UART_LOOP_BYTE_TIMEOUT_MS;
		int ret;

		uart_poll_out(tx, msg[i]);
		do {
			ret = uart_poll_in(rx, &c);
		} while ((ret == -1) && (k_uptime_get() < end));

		if (ret != 0) {
			shell_error(sh, "FAIL: byte %zu '%c' not received (%d)", i, msg[i], ret);
			return -EIO;
		}
		if (c != (unsigned char)msg[i]) {
			shell_error(sh, "FAIL: byte %zu sent 0x%02x got 0x%02x", i,
				    (unsigned char)msg[i], c);
			return -EIO;
		}
	}

	shell_print(sh, "PASS: %zu bytes %s -> %s", len, tx->name, rx->name);
	return 0;
}

SHELL_CMD_ARG_REGISTER(uart_loop, NULL, "Loopback test: uart_loop <tx_dev> <rx_dev> <text>",
		       cmd_uart_loop, 4, 0);

#endif /* CONFIG_UART_SHELL */
