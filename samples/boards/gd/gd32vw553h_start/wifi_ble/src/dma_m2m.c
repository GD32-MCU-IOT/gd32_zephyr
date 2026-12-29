/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * "dma_m2m" shell command: memory-to-memory copy on one DMA channel and verify.
 */

#include <zephyr/device.h>
#include <zephyr/drivers/dma.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <stdlib.h>
#include <string.h>

#if DT_HAS_COMPAT_STATUS_OKAY(gd_gd32_dma_v1)

#define DMA_M2M_MAX_BYTES  1024
#define DMA_M2M_TIMEOUT_MS 100

static const struct device *const dma_dev = DEVICE_DT_GET(DT_NODELABEL(dma));

static uint8_t src_buf[DMA_M2M_MAX_BYTES] __aligned(4);
static uint8_t dst_buf[DMA_M2M_MAX_BYTES] __aligned(4);
static K_SEM_DEFINE(dma_m2m_done, 0, 1);
static volatile int dma_m2m_status;

static void dma_m2m_cb(const struct device *dev, void *user_data, uint32_t channel, int status)
{
	dma_m2m_status = status;
	k_sem_give(&dma_m2m_done);
}

static int dma_m2m_run(const struct shell *sh, uint32_t ch, uint32_t len, uint32_t width)
{
	struct dma_block_config blk = {
		.source_address = (uint32_t)src_buf,
		.dest_address = (uint32_t)dst_buf,
		/* dma_gd32 programs CNT with block_size as-is, i.e. in data items. */
		.block_size = len / width,
		.source_addr_adj = DMA_ADDR_ADJ_INCREMENT,
		.dest_addr_adj = DMA_ADDR_ADJ_INCREMENT,
	};
	struct dma_config cfg = {
		.channel_direction = MEMORY_TO_MEMORY,
		.source_data_size = width,
		.dest_data_size = width,
		.source_burst_length = 1,
		.dest_burst_length = 1,
		.block_count = 1,
		.head_block = &blk,
		.dma_callback = dma_m2m_cb,
	};
	struct dma_status st;
	int ret;

	for (uint32_t i = 0; i < len; i++) {
		src_buf[i] = (uint8_t)(i * 7U + ch + 1U);
	}
	memset(dst_buf, 0, sizeof(dst_buf));
	k_sem_reset(&dma_m2m_done);

	ret = dma_config(dma_dev, ch, &cfg);
	if (ret != 0) {
		shell_error(sh, "FAIL: ch%u dma_config %d", ch, ret);
		return ret;
	}
	ret = dma_start(dma_dev, ch);
	if (ret != 0) {
		shell_error(sh, "FAIL: ch%u dma_start %d", ch, ret);
		return ret;
	}

	if (k_sem_take(&dma_m2m_done, K_MSEC(DMA_M2M_TIMEOUT_MS)) != 0) {
		(void)dma_get_status(dma_dev, ch, &st);
		(void)dma_stop(dma_dev, ch);
		shell_error(sh, "FAIL: ch%u timeout (pending %u)", ch, st.pending_length);
		return -ETIMEDOUT;
	}
	(void)dma_stop(dma_dev, ch);

	if (dma_m2m_status != 0) {
		shell_error(sh, "FAIL: ch%u callback status %d", ch, dma_m2m_status);
		return -EIO;
	}
	for (uint32_t i = 0; i < len; i++) {
		if (dst_buf[i] != src_buf[i]) {
			shell_error(sh, "FAIL: ch%u byte %u exp 0x%02x got 0x%02x", ch, i,
				    src_buf[i], dst_buf[i]);
			return -EIO;
		}
	}
	if (dst_buf[len] != 0U) {
		shell_error(sh, "FAIL: ch%u overrun at byte %u", ch, len);
		return -EIO;
	}

	shell_print(sh, "PASS: ch%u %u bytes width %u", ch, len, width);
	return 0;
}

static int cmd_dma_m2m(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t len = (argc > 2) ? strtoul(argv[2], NULL, 0) : 64U;
	uint32_t width = (argc > 3) ? strtoul(argv[3], NULL, 0) : 1U;
	uint32_t first = 0U;
	uint32_t last = 7U;
	int ret = 0;

	if (!device_is_ready(dma_dev)) {
		shell_error(sh, "DMA device not ready");
		return -ENODEV;
	}
	if ((width != 1U) && (width != 2U) && (width != 4U)) {
		shell_error(sh, "width must be 1, 2 or 4");
		return -EINVAL;
	}
	/* Leave one spare byte so an overrun past len is detectable. */
	if ((len == 0U) || (len >= DMA_M2M_MAX_BYTES) || ((len % width) != 0U)) {
		shell_error(sh, "len must be 1..%u and a multiple of width", DMA_M2M_MAX_BYTES - 1);
		return -EINVAL;
	}
	if (strcmp(argv[1], "all") != 0) {
		first = strtoul(argv[1], NULL, 0);
		if (first > 7U) {
			shell_error(sh, "channel must be 0..7 or all");
			return -EINVAL;
		}
		last = first;
	}

	for (uint32_t ch = first; ch <= last; ch++) {
		int r = dma_m2m_run(sh, ch, len, width);

		if (r != 0) {
			ret = r;
		}
	}
	return ret;
}

SHELL_CMD_ARG_REGISTER(dma_m2m, NULL,
		       "Memory-to-memory DMA test: dma_m2m <ch|all> [bytes=64] [width=1|2|4]",
		       cmd_dma_m2m, 2, 2);

#endif /* DT_HAS_COMPAT_STATUS_OKAY(gd_gd32_dma_v1) */
