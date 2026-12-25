/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Implements MSDK/macsw/import/dbg_import.h for Zephyr.
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <zephyr/sys/printk.h>

uint32_t dbg_snprintf(char *buffer, uint32_t size, const char *fmt, ...)
{
	va_list args;
	int ret;

	va_start(args, fmt);
	ret = vsnprintf(buffer, size, fmt, args);
	va_end(args);

	return (ret < 0) ? 0 : (uint32_t)ret;
}

/* NOTE: best-effort port -- the vendor reference implementation of this
 * exact helper (used by the SDK's own printf-like formatter) was not
 * available to check, so `*out`/`space` are treated as a plain
 * snprintf-style bounded write rather than an incremental cursor.
 */
int print(char **out, const char *format, va_list args, int space)
{
	return vsnprintf(*out, (size_t)space, format, args);
}

/* Vendor debug-print level (util/src/util.c is NOT compiled to avoid the
 * trace_ext dependency chain). NOTICE == 3 in dbg_print.h's level enum
 * (NONE, ERR, WARNING, NOTICE, INFO, DEBUG, DUMP).
 */
uint8_t global_debug_level = 3;

/* Vendor co_printf (util/src/debug_print.c) routes through print() above and
 * the SDK's trace_console(); we go straight to Zephyr's console instead.
 */
int co_printf(const char *format, ...)
{
	va_list args;

	va_start(args, format);
	vprintk(format, args); /* Zephyr's vprintk returns void */
	va_end(args);

	return 0;
}

/* util_hexstr2bin (util/src/util.c): hex string -> binary, up to `len` bytes.
 * Returns the number of bytes written, or -1 on a malformed hex pair -- the
 * caller (wifi_netlink.c WEP path) detects a bad hex password via `ret == -1`.
 */
static int gd32_hex2nibble(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

int util_hexstr2bin(char *hex, uint8_t *buf, size_t len)
{
	size_t out = 0;
	size_t i;

	for (i = 0; hex[i] != '\0' && hex[i + 1] != '\0' && out < len; i += 2) {
		int hi = gd32_hex2nibble(hex[i]);
		int lo = gd32_hex2nibble(hex[i + 1]);

		if (hi < 0 || lo < 0) {
			return -1;
		}
		buf[out++] = (uint8_t)((hi << 4) | lo);
	}

	return (int)out;
}
