/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT gd_gd32_qspi_nor

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/gd32.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/drivers/reset.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/util.h>
#include <zephyr/logging/log.h>

#include "spi_nor.h"
#include "jesd216.h"

#include <gd32_qspi.h>

LOG_MODULE_REGISTER(flash_gd32_qspi, CONFIG_FLASH_LOG_LEVEL);

#define GD32_QSPI_FLASH_NODE DT_DRV_INST(0)
#define GD32_QSPI_CTRL_NODE  DT_INST_PARENT(0)

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) <= 1,
	     "flash_gd32_qspi.c supports one gd,gd32-qspi-nor instance");

#if defined(CONFIG_FLASH_GD32_QSPI_DMA) && DT_NODE_HAS_PROP(GD32_QSPI_CTRL_NODE, dmas)
#define GD32_QSPI_USE_DMA 1
#include <zephyr/drivers/dma.h>
#else
#define GD32_QSPI_USE_DMA 0
#endif

#if defined(CONFIG_FLASH_GD32_QSPI_MEMORY_MAPPED)
#include <zephyr/drivers/flash/gd32_qspi_flash_api_extensions.h>
#endif

/* Register offsets; the HAL register macros are bound to a fixed base */
#define GD32_QSPI_CTL   0x00U
#define GD32_QSPI_DCFG  0x04U
#define GD32_QSPI_STAT  0x08U
#define GD32_QSPI_STATC 0x0CU
#define GD32_QSPI_DTLEN 0x10U
#define GD32_QSPI_TCFG  0x14U
#define GD32_QSPI_ADDR  0x18U
#define GD32_QSPI_ALTE  0x1CU
#define GD32_QSPI_DATA  0x20U

#define GD32_QSPI_STATC_ALL                                                                        \
	(QSPI_STATC_TERRC | QSPI_STATC_TCC | QSPI_STATC_SMC | QSPI_STATC_TMOUTC | QSPI_STATC_WSC)

#define GD32_QSPI_XFER_TIMEOUT_MS 100U
#define GD32_QSPI_PP_TIMEOUT_MS   10U
#define GD32_QSPI_WRSR_TIMEOUT_MS 50U
#define GD32_QSPI_SE_TIMEOUT_MS   1000U
#define GD32_QSPI_BE_TIMEOUT_MS   3000U
#define GD32_QSPI_CE_TIMEOUT_MS   60000U
/* Reset recovery time when the reset interrupts an erase */
#define GD32_QSPI_RESET_WAIT_MS 12U

/* Keeps every data phase within the 16-bit DMA transfer counter */
#define GD32_QSPI_MAX_CHUNK 0x8000U

/* Command address is 24 bits wide, so larger capacities are not reachable */
#define GD32_QSPI_MAX_FLASH_SIZE 0x1000000U

#define GD32_QSPI_SR2_QE BIT(1)
#define GD32_QSPI_SR1_QE BIT(6)

/* Alternate byte sent by 1-4-4 read; M5-4 != 0b10 keeps continuous mode off */
#define GD32_QSPI_4READ_MODE_BITS 0xFFU
#define GD32_QSPI_4READ_DUMMY     4U

#define GD32_QSPI_DMA_PRIO(cfg) (((cfg) >> 16) & 0x3U)

enum gd32_qspi_readoc {
	GD32_QSPI_READOC_AUTO = 0,
	GD32_QSPI_READOC_READ,
	GD32_QSPI_READOC_FAST_READ,
	GD32_QSPI_READOC_READ_1_1_4,
	GD32_QSPI_READOC_READ_1_4_4,
};

enum gd32_qspi_writeoc {
	GD32_QSPI_WRITEOC_AUTO = 0,
	GD32_QSPI_WRITEOC_PP,
	GD32_QSPI_WRITEOC_PP_1_1_4,
};

#define GD32_QSPI_READOC_FROM_DT(inst)                                                             \
	COND_CODE_1(DT_INST_NODE_HAS_PROP(inst, readoc),                                           \
		    (_CONCAT(GD32_QSPI_READOC_, DT_INST_STRING_UPPER_TOKEN(inst, readoc))),        \
		    (GD32_QSPI_READOC_AUTO))

#define GD32_QSPI_WRITEOC_FROM_DT(inst)                                                            \
	COND_CODE_1(DT_INST_NODE_HAS_PROP(inst, writeoc),                                          \
		    (_CONCAT(GD32_QSPI_WRITEOC_, DT_INST_STRING_UPPER_TOKEN(inst, writeoc))),      \
		    (GD32_QSPI_WRITEOC_AUTO))

#define GD32_QSPI_QER_FROM_DT(inst)                                                                \
	COND_CODE_1(DT_INST_NODE_HAS_PROP(inst, quad_enable_requirements),                         \
		    (_CONCAT(JESD216_DW15_QER_VAL_,                                                \
			     DT_INST_STRING_TOKEN(inst, quad_enable_requirements))),               \
		    (JESD216_DW15_QER_VAL_NONE))

BUILD_ASSERT(GD32_QSPI_QER_FROM_DT(0) != JESD216_DW15_QER_VAL_S2B7,
	     "quad-enable-requirements S2B7 is not supported by flash_gd32_qspi.c");

struct gd32_qspi_cmd {
	uint8_t opcode;
	/* 0 means the phase is skipped */
	uint8_t addr_lines;
	uint8_t alt_lines;
	uint8_t data_lines;
	uint8_t alt;
	uint8_t dummy;
	uint32_t addr;
};

struct flash_gd32_qspi_config {
	uintptr_t reg;
	uintptr_t mmap_base;
	uint32_t flash_size;
	uint32_t max_frequency;
	uint8_t bus_width;
	uint8_t readoc;
	uint8_t writeoc;
	uint8_t qer;
	bool has_jedec_id;
	uint8_t jedec_id[JESD216_READ_ID_LEN];
	uint16_t clkid;
	const struct device *clock;
	struct reset_dt_spec reset;
	const struct pinctrl_dev_config *pcfg;
#if GD32_QSPI_USE_DMA
	const struct device *dma_dev;
	uint32_t dma_channel;
	uint32_t dma_slot;
	uint32_t dma_priority;
#endif
};

struct flash_gd32_qspi_data {
	struct k_sem lock;
#if defined(CONFIG_FLASH_PAGE_LAYOUT)
	struct flash_pages_layout layout;
#endif
	struct gd32_qspi_cmd read_cmd;
	struct gd32_qspi_cmd program_cmd;
	uint32_t sck_hz;
	bool mmap_enabled;
#if GD32_QSPI_USE_DMA
	struct k_sem dma_sync;
	int dma_status;
#endif
};

static inline uint32_t gd32_qspi_read_reg(const struct flash_gd32_qspi_config *cfg, uint32_t off)
{
	return sys_read32(cfg->reg + off);
}

static inline void gd32_qspi_write_reg(const struct flash_gd32_qspi_config *cfg, uint32_t off,
				       uint32_t val)
{
	sys_write32(val, cfg->reg + off);
}

static inline void gd32_qspi_lock(const struct device *dev)
{
	struct flash_gd32_qspi_data *data = dev->data;

	k_sem_take(&data->lock, K_FOREVER);
}

static inline void gd32_qspi_unlock(const struct device *dev)
{
	struct flash_gd32_qspi_data *data = dev->data;

	k_sem_give(&data->lock);
}

static bool gd32_qspi_address_is_valid(const struct device *dev, off_t addr, size_t len)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;

	return (addr >= 0) && ((uint64_t)addr + (uint64_t)len <= cfg->flash_size);
}

static uint32_t gd32_qspi_lines(uint8_t lines)
{
	switch (lines) {
	case 0U:
		return 0U;
	case 1U:
		return 1U;
	case 2U:
		return 2U;
	default:
		return 3U;
	}
}

static uint32_t gd32_qspi_tcfg(const struct gd32_qspi_cmd *cmd, uint32_t fmode)
{
	uint32_t tcfg = (uint32_t)cmd->opcode | TCFG_IMODE(1U) | fmode;

	if (cmd->addr_lines != 0U) {
		tcfg |= TCFG_ADDRMOD(gd32_qspi_lines(cmd->addr_lines)) | QSPI_ADDR_24_BITS;
	}

	if (cmd->alt_lines != 0U) {
		tcfg |= TCFG_ALTEMOD(gd32_qspi_lines(cmd->alt_lines)) | QSPI_ALTE_BYTES_8_BITS;
	}

	tcfg |= ((uint32_t)cmd->dummy << 18) & QSPI_TCFG_DUMYC;

	if (cmd->data_lines != 0U) {
		tcfg |= TCFG_DATAMOD(gd32_qspi_lines(cmd->data_lines));
	}

	return tcfg;
}

static int gd32_qspi_wait_idle(const struct flash_gd32_qspi_config *cfg)
{
	int64_t deadline = k_uptime_get() + GD32_QSPI_XFER_TIMEOUT_MS;

	while ((gd32_qspi_read_reg(cfg, GD32_QSPI_CTL) & QSPI_CTL_BUSY) != 0U) {
		if (k_uptime_get() > deadline) {
			return -ETIMEDOUT;
		}
	}

	return 0;
}

/* Data phase time on a single line at the programmed clock plus a fixed margin */
static uint32_t gd32_qspi_xfer_timeout_ms(const struct flash_gd32_qspi_data *data, size_t len)
{
	uint64_t data_ms = DIV_ROUND_UP((uint64_t)len * 8U * MSEC_PER_SEC, data->sck_hz);

	return GD32_QSPI_XFER_TIMEOUT_MS + (uint32_t)data_ms;
}

static int gd32_qspi_wait_stat(const struct flash_gd32_qspi_config *cfg, uint32_t mask,
			       int64_t deadline)
{
	for (;;) {
		uint32_t stat = gd32_qspi_read_reg(cfg, GD32_QSPI_STAT);

		if ((stat & QSPI_STAT_TERR) != 0U) {
			gd32_qspi_write_reg(cfg, GD32_QSPI_STATC, QSPI_STATC_TERRC);
			return -EIO;
		}

		if ((stat & mask) != 0U) {
			return 0;
		}

		if (k_uptime_get() > deadline) {
			return -ETIMEDOUT;
		}
	}
}

static int gd32_qspi_abort(const struct flash_gd32_qspi_config *cfg)
{
	int64_t deadline = k_uptime_get() + GD32_QSPI_XFER_TIMEOUT_MS;
	int ret = 0;

	gd32_qspi_write_reg(cfg, GD32_QSPI_CTL,
			    gd32_qspi_read_reg(cfg, GD32_QSPI_CTL) | QSPI_CTL_ABORT);

	while ((gd32_qspi_read_reg(cfg, GD32_QSPI_CTL) & QSPI_CTL_ABORT) != 0U) {
		if (k_uptime_get() > deadline) {
			LOG_ERR("abort timeout");
			ret = -ETIMEDOUT;
			break;
		}
	}

	if (ret == 0) {
		ret = gd32_qspi_wait_idle(cfg);
	}

	gd32_qspi_write_reg(cfg, GD32_QSPI_STATC, GD32_QSPI_STATC_ALL);

	return ret;
}

static int gd32_qspi_pio(const struct flash_gd32_qspi_config *cfg, uint8_t *buf, size_t len,
			 bool read, int64_t deadline)
{
	volatile uint8_t *dr = (volatile uint8_t *)(cfg->reg + GD32_QSPI_DATA);
	uint32_t mask = read ? (QSPI_STAT_FT | QSPI_STAT_TC) : QSPI_STAT_FT;
	int ret;

	for (size_t i = 0U; i < len; i++) {
		ret = gd32_qspi_wait_stat(cfg, mask, deadline);
		if (ret != 0) {
			return ret;
		}

		if (read) {
			buf[i] = *dr;
		} else {
			*dr = buf[i];
		}
	}

	return 0;
}

#if GD32_QSPI_USE_DMA
static void gd32_qspi_dma_cb(const struct device *dma_dev, void *user_data, uint32_t channel,
			     int status)
{
	struct flash_gd32_qspi_data *data = user_data;

	ARG_UNUSED(dma_dev);
	ARG_UNUSED(channel);

	data->dma_status = status;
	k_sem_give(&data->dma_sync);
}

static int gd32_qspi_dma_start(const struct device *dev, uint8_t *buf, size_t len, bool read)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;
	struct flash_gd32_qspi_data *data = dev->data;
	struct dma_block_config blk = {0};
	struct dma_config dma_cfg = {0};
	uint32_t dr = (uint32_t)(cfg->reg + GD32_QSPI_DATA);
	int ret;

	blk.block_size = len;
	if (read) {
		blk.source_address = dr;
		blk.source_addr_adj = DMA_ADDR_ADJ_NO_CHANGE;
		blk.dest_address = (uint32_t)buf;
		blk.dest_addr_adj = DMA_ADDR_ADJ_INCREMENT;
		dma_cfg.channel_direction = PERIPHERAL_TO_MEMORY;
	} else {
		blk.source_address = (uint32_t)buf;
		blk.source_addr_adj = DMA_ADDR_ADJ_INCREMENT;
		blk.dest_address = dr;
		blk.dest_addr_adj = DMA_ADDR_ADJ_NO_CHANGE;
		dma_cfg.channel_direction = MEMORY_TO_PERIPHERAL;
	}

	dma_cfg.dma_slot = cfg->dma_slot;
	dma_cfg.channel_priority = cfg->dma_priority;
	dma_cfg.source_data_size = 1U;
	dma_cfg.dest_data_size = 1U;
	dma_cfg.source_burst_length = 1U;
	dma_cfg.dest_burst_length = 1U;
	dma_cfg.block_count = 1U;
	dma_cfg.head_block = &blk;
	dma_cfg.dma_callback = gd32_qspi_dma_cb;
	dma_cfg.user_data = data;

	k_sem_reset(&data->dma_sync);
	data->dma_status = 0;

	ret = dma_config(cfg->dma_dev, cfg->dma_channel, &dma_cfg);
	if (ret != 0) {
		return ret;
	}

	ret = dma_start(cfg->dma_dev, cfg->dma_channel);
	if (ret != 0) {
		return ret;
	}

	return 0;
}

static int gd32_qspi_dma_wait(const struct device *dev, uint32_t timeout_ms)
{
	struct flash_gd32_qspi_data *data = dev->data;

	if (k_sem_take(&data->dma_sync, K_MSEC(timeout_ms)) != 0) {
		return -ETIMEDOUT;
	}

	return data->dma_status;
}

static void gd32_qspi_dma_stop(const struct device *dev)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;

	gd32_qspi_write_reg(cfg, GD32_QSPI_STAT,
			    gd32_qspi_read_reg(cfg, GD32_QSPI_STAT) & ~QSPI_STAT_DMAEN);
	(void)dma_stop(cfg->dma_dev, cfg->dma_channel);
}
#endif /* GD32_QSPI_USE_DMA */

static int gd32_qspi_xfer(const struct device *dev, const struct gd32_qspi_cmd *cmd, uint8_t *buf,
			  size_t len, bool read)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;
	const struct flash_gd32_qspi_data *data = dev->data;
	uint32_t fmode = read ? QSPI_INDIRECT_READ : QSPI_INDIRECT_WRITE;
	uint32_t timeout_ms = gd32_qspi_xfer_timeout_ms(data, len);
	int64_t deadline;
	bool use_dma = false;
	int ret;

	ret = gd32_qspi_wait_idle(cfg);
	if (ret != 0) {
		goto abort;
	}

	gd32_qspi_write_reg(cfg, GD32_QSPI_STATC, GD32_QSPI_STATC_ALL);

#if GD32_QSPI_USE_DMA
	if ((len > 0U) && (len >= CONFIG_FLASH_GD32_QSPI_DMA_THRESHOLD)) {
		ret = gd32_qspi_dma_start(dev, buf, len, read);
		if (ret != 0) {
			return ret;
		}
		use_dma = true;
	}
#endif

	if (len > 0U) {
		gd32_qspi_write_reg(cfg, GD32_QSPI_DTLEN, (uint32_t)len - 1U);
	}

	if (cmd->alt_lines != 0U) {
		gd32_qspi_write_reg(cfg, GD32_QSPI_ALTE, cmd->alt);
	}

	/* The transfer starts on the TCFG write, or on the ADDR write if any */
	gd32_qspi_write_reg(cfg, GD32_QSPI_TCFG, gd32_qspi_tcfg(cmd, fmode));

	if (cmd->addr_lines != 0U) {
		gd32_qspi_write_reg(cfg, GD32_QSPI_ADDR, cmd->addr);
	}

	/* A write starts once the FIFO has data, so DMA must not run before ADDR is set */
	if (use_dma) {
		gd32_qspi_write_reg(cfg, GD32_QSPI_STAT,
				    gd32_qspi_read_reg(cfg, GD32_QSPI_STAT) | QSPI_STAT_DMAEN);
	}

	deadline = k_uptime_get() + timeout_ms;

	if (use_dma) {
#if GD32_QSPI_USE_DMA
		ret = gd32_qspi_dma_wait(dev, timeout_ms);
#endif
	} else if (len > 0U) {
		ret = gd32_qspi_pio(cfg, buf, len, read, deadline);
	}

	if (ret == 0) {
		ret = gd32_qspi_wait_stat(cfg, QSPI_STAT_TC, deadline);
	}

#if GD32_QSPI_USE_DMA
	if (use_dma) {
		gd32_qspi_dma_stop(dev);
	}
#endif

	if (ret == 0) {
		gd32_qspi_write_reg(cfg, GD32_QSPI_STATC, QSPI_STATC_TCC);
		return 0;
	}

abort:
	LOG_ERR("opcode 0x%02x transfer failed: %d", cmd->opcode, ret);
	(void)gd32_qspi_abort(cfg);

	return ret;
}

static int gd32_qspi_cmd_simple(const struct device *dev, uint8_t opcode)
{
	const struct gd32_qspi_cmd cmd = {.opcode = opcode};

	return gd32_qspi_xfer(dev, &cmd, NULL, 0U, false);
}

static int gd32_qspi_cmd_read(const struct device *dev, uint8_t opcode, uint8_t *buf, size_t len)
{
	const struct gd32_qspi_cmd cmd = {.opcode = opcode, .data_lines = 1U};

	return gd32_qspi_xfer(dev, &cmd, buf, len, true);
}

static int gd32_qspi_cmd_write(const struct device *dev, uint8_t opcode, uint8_t *buf, size_t len)
{
	const struct gd32_qspi_cmd cmd = {.opcode = opcode, .data_lines = 1U};

	return gd32_qspi_xfer(dev, &cmd, buf, len, false);
}

static int gd32_qspi_wait_status(const struct device *dev, uint32_t timeout_ms, bool sleep,
				 bool check_accepted)
{
	int64_t deadline = k_uptime_get() + timeout_ms;
	bool rechecked = false;
	uint8_t sr;
	int ret;

	for (;;) {
		ret = gd32_qspi_cmd_read(dev, SPI_NOR_CMD_RDSR, &sr, 1U);
		if (ret != 0) {
			return ret;
		}

		if ((sr & SPI_NOR_WIP_BIT) == 0U) {
			if (!check_accepted || ((sr & SPI_NOR_WEL_BIT) == 0U)) {
				return 0;
			}

			/* WEL is only cleared by an accepted operation, so it stays set when
			 * the flash ignored a program or erase of a protected range.
			 */
			if (rechecked) {
				(void)gd32_qspi_cmd_simple(dev, SPI_NOR_CMD_WRDI);
				LOG_ERR("command rejected, range may be write protected");
				return -EACCES;
			}

			rechecked = true;
			continue;
		}

		if (k_uptime_get() > deadline) {
			LOG_ERR("flash busy timeout");
			return -ETIMEDOUT;
		}

		if (sleep) {
			k_msleep(1);
		}
	}
}

/* Wait until the flash is idle before sending a command that it would ignore while busy */
static int gd32_qspi_wait_ready(const struct device *dev, uint32_t timeout_ms, bool sleep)
{
	return gd32_qspi_wait_status(dev, timeout_ms, sleep, false);
}

/* Wait for a WREN-gated operation to finish and report if the flash did not accept it */
static int gd32_qspi_wait_done(const struct device *dev, uint32_t timeout_ms, bool sleep)
{
	return gd32_qspi_wait_status(dev, timeout_ms, sleep, true);
}

static int gd32_qspi_write_enable(const struct device *dev)
{
	uint8_t sr;
	int ret;

	ret = gd32_qspi_cmd_simple(dev, SPI_NOR_CMD_WREN);
	if (ret != 0) {
		return ret;
	}

	ret = gd32_qspi_cmd_read(dev, SPI_NOR_CMD_RDSR, &sr, 1U);
	if (ret != 0) {
		return ret;
	}

	return ((sr & SPI_NOR_WEL_BIT) != 0U) ? 0 : -EIO;
}

static int gd32_qspi_write_status(const struct device *dev, uint8_t opcode, uint8_t *val,
				  size_t len)
{
	int ret;

	ret = gd32_qspi_write_enable(dev);
	if (ret != 0) {
		return ret;
	}

	ret = gd32_qspi_cmd_write(dev, opcode, val, len);
	if (ret != 0) {
		return ret;
	}

	return gd32_qspi_wait_done(dev, GD32_QSPI_WRSR_TIMEOUT_MS, false);
}

static int gd32_qspi_quad_enable(const struct device *dev)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;
	uint8_t sr[2];
	int ret;

	switch (cfg->qer) {
	case JESD216_DW15_QER_VAL_NONE:
		return 0;
	case JESD216_DW15_QER_VAL_S1B6:
		ret = gd32_qspi_cmd_read(dev, SPI_NOR_CMD_RDSR, &sr[0], 1U);
		if ((ret != 0) || ((sr[0] & GD32_QSPI_SR1_QE) != 0U)) {
			return ret;
		}
		sr[0] |= GD32_QSPI_SR1_QE;
		ret = gd32_qspi_write_status(dev, SPI_NOR_CMD_WRSR, sr, 1U);
		if (ret == 0) {
			ret = gd32_qspi_cmd_read(dev, SPI_NOR_CMD_RDSR, &sr[0], 1U);
		}
		if ((ret == 0) && ((sr[0] & GD32_QSPI_SR1_QE) == 0U)) {
			ret = -EIO;
		}
		break;
	case JESD216_DW15_QER_VAL_S2B1v1:
		/* This variant has no 35h read, so QE can only be written, not read back */
		ret = gd32_qspi_cmd_read(dev, SPI_NOR_CMD_RDSR, &sr[0], 1U);
		if (ret != 0) {
			break;
		}
		sr[1] = GD32_QSPI_SR2_QE;
		ret = gd32_qspi_write_status(dev, SPI_NOR_CMD_WRSR, sr, 2U);
		break;
	case JESD216_DW15_QER_VAL_S2B1v4:
	case JESD216_DW15_QER_VAL_S2B1v5:
		ret = gd32_qspi_cmd_read(dev, SPI_NOR_CMD_RDSR, &sr[0], 1U);
		if (ret == 0) {
			ret = gd32_qspi_cmd_read(dev, SPI_NOR_CMD_RDSR2, &sr[1], 1U);
		}
		if ((ret != 0) || ((sr[1] & GD32_QSPI_SR2_QE) != 0U)) {
			return ret;
		}
		sr[1] |= GD32_QSPI_SR2_QE;
		ret = gd32_qspi_write_status(dev, SPI_NOR_CMD_WRSR, sr, 2U);
		if (ret == 0) {
			ret = gd32_qspi_cmd_read(dev, SPI_NOR_CMD_RDSR2, &sr[1], 1U);
		}
		if ((ret == 0) && ((sr[1] & GD32_QSPI_SR2_QE) == 0U)) {
			ret = -EIO;
		}
		break;
	case JESD216_DW15_QER_VAL_S2B1v6:
		ret = gd32_qspi_cmd_read(dev, SPI_NOR_CMD_RDSR2, &sr[1], 1U);
		if ((ret != 0) || ((sr[1] & GD32_QSPI_SR2_QE) != 0U)) {
			return ret;
		}
		sr[1] |= GD32_QSPI_SR2_QE;
		ret = gd32_qspi_write_status(dev, SPI_NOR_CMD_WRSR2, &sr[1], 1U);
		if (ret == 0) {
			ret = gd32_qspi_cmd_read(dev, SPI_NOR_CMD_RDSR2, &sr[1], 1U);
		}
		if ((ret == 0) && ((sr[1] & GD32_QSPI_SR2_QE) == 0U)) {
			ret = -EIO;
		}
		break;
	default:
		LOG_ERR("unsupported quad-enable-requirements %u", cfg->qer);
		return -ENOTSUP;
	}

	if (ret != 0) {
		LOG_ERR("cannot set QE bit: %d", ret);
	}

	return ret;
}

static int gd32_qspi_read_jedec_id_raw(const struct device *dev, uint8_t *id)
{
	return gd32_qspi_cmd_read(dev, JESD216_CMD_READ_ID, id, JESD216_READ_ID_LEN);
}

static int gd32_qspi_read_sfdp_raw(const struct device *dev, off_t addr, void *buf, size_t len)
{
	uint8_t *dst = buf;
	int ret = 0;

	while ((len > 0U) && (ret == 0)) {
		size_t chunk = MIN(len, (size_t)GD32_QSPI_MAX_CHUNK);
		const struct gd32_qspi_cmd cmd = {
			.opcode = JESD216_CMD_READ_SFDP,
			.addr_lines = 1U,
			.data_lines = 1U,
			.dummy = 8U,
			.addr = (uint32_t)addr,
		};

		ret = gd32_qspi_xfer(dev, &cmd, dst, chunk, true);

		addr += chunk;
		dst += chunk;
		len -= chunk;
	}

	return ret;
}

#if defined(CONFIG_FLASH_GD32_QSPI_MEMORY_MAPPED)
static int gd32_qspi_mmap_enable(const struct device *dev)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;
	struct flash_gd32_qspi_data *data = dev->data;
	int ret;

	if (data->mmap_enabled) {
		return 0;
	}

	ret = gd32_qspi_wait_ready(dev, GD32_QSPI_PP_TIMEOUT_MS, false);
	if (ret != 0) {
		return ret;
	}

	ret = gd32_qspi_wait_idle(cfg);
	if (ret != 0) {
		return ret;
	}

	gd32_qspi_write_reg(cfg, GD32_QSPI_STATC, GD32_QSPI_STATC_ALL);

	if (data->read_cmd.alt_lines != 0U) {
		gd32_qspi_write_reg(cfg, GD32_QSPI_ALTE, data->read_cmd.alt);
	}

	gd32_qspi_write_reg(cfg, GD32_QSPI_TCFG,
			    gd32_qspi_tcfg(&data->read_cmd, QSPI_MEMORY_MAPPED));
	data->mmap_enabled = true;

	return 0;
}
#endif

static int gd32_qspi_mmap_disable(const struct device *dev)
{
#if defined(CONFIG_FLASH_GD32_QSPI_MEMORY_MAPPED)
	const struct flash_gd32_qspi_config *cfg = dev->config;
	struct flash_gd32_qspi_data *data = dev->data;
	int ret;

	if (!data->mmap_enabled) {
		return 0;
	}

	ret = gd32_qspi_abort(cfg);
	/* The window state is unknown after a failed abort, so never trust it again */
	data->mmap_enabled = false;

	return ret;
#else
	ARG_UNUSED(dev);

	return 0;
#endif
}

#if defined(CONFIG_FLASH_GD32_QSPI_MEMORY_MAPPED)
int flash_gd32_qspi_memory_mapped_enable(const struct device *dev)
{
	int ret;

	gd32_qspi_lock(dev);
	ret = gd32_qspi_mmap_enable(dev);
	gd32_qspi_unlock(dev);

	return ret;
}

int flash_gd32_qspi_memory_mapped_disable(const struct device *dev)
{
	int ret;

	gd32_qspi_lock(dev);
	ret = gd32_qspi_mmap_disable(dev);
	gd32_qspi_unlock(dev);

	return ret;
}
#endif

static int flash_gd32_qspi_read(const struct device *dev, off_t addr, void *buf, size_t len)
{
	struct flash_gd32_qspi_data *data = dev->data;
	struct gd32_qspi_cmd cmd = data->read_cmd;
	uint8_t *dst = buf;
	int ret = 0;

	if (len == 0U) {
		return 0;
	}

	if ((buf == NULL) || !gd32_qspi_address_is_valid(dev, addr, len)) {
		return -EINVAL;
	}

	gd32_qspi_lock(dev);

#if defined(CONFIG_FLASH_GD32_QSPI_MEMORY_MAPPED)
	if (data->mmap_enabled) {
		const struct flash_gd32_qspi_config *cfg = dev->config;

		memcpy(buf, (const void *)(cfg->mmap_base + (uint32_t)addr), len);
		gd32_qspi_unlock(dev);
		return 0;
	}
#endif

	/* A failed erase can leave the flash busy; it would ignore the read command */
	ret = gd32_qspi_wait_ready(dev, GD32_QSPI_PP_TIMEOUT_MS, false);

	while ((len > 0U) && (ret == 0)) {
		size_t chunk = MIN(len, (size_t)GD32_QSPI_MAX_CHUNK);

		cmd.addr = (uint32_t)addr;
		ret = gd32_qspi_xfer(dev, &cmd, dst, chunk, true);

		addr += chunk;
		dst += chunk;
		len -= chunk;
	}

	gd32_qspi_unlock(dev);

	return ret;
}

static int flash_gd32_qspi_write(const struct device *dev, off_t addr, const void *buf, size_t len)
{
	struct flash_gd32_qspi_data *data = dev->data;
	struct gd32_qspi_cmd cmd = data->program_cmd;
	const uint8_t *src = buf;
	int ret;

	if (len == 0U) {
		return 0;
	}

	if ((buf == NULL) || !gd32_qspi_address_is_valid(dev, addr, len)) {
		return -EINVAL;
	}

	gd32_qspi_lock(dev);
	ret = gd32_qspi_mmap_disable(dev);

	if (ret == 0) {
		ret = gd32_qspi_wait_ready(dev, GD32_QSPI_PP_TIMEOUT_MS, false);
	}

	while ((len > 0U) && (ret == 0)) {
		size_t chunk =
			MIN((size_t)SPI_NOR_PAGE_SIZE - ((size_t)addr % SPI_NOR_PAGE_SIZE), len);

		ret = gd32_qspi_write_enable(dev);
		if (ret != 0) {
			break;
		}

		cmd.addr = (uint32_t)addr;
		ret = gd32_qspi_xfer(dev, &cmd, (uint8_t *)src, chunk, false);
		if (ret != 0) {
			break;
		}

		ret = gd32_qspi_wait_done(dev, GD32_QSPI_PP_TIMEOUT_MS, false);
		if (ret != 0) {
			break;
		}

		addr += chunk;
		src += chunk;
		len -= chunk;
	}

	gd32_qspi_unlock(dev);

	return ret;
}

static int flash_gd32_qspi_erase(const struct device *dev, off_t addr, size_t len)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;
	int ret;

	if (len == 0U) {
		return 0;
	}

	if (!gd32_qspi_address_is_valid(dev, addr, len) || ((addr % SPI_NOR_SECTOR_SIZE) != 0) ||
	    ((len % SPI_NOR_SECTOR_SIZE) != 0U)) {
		return -EINVAL;
	}

	gd32_qspi_lock(dev);
	ret = gd32_qspi_mmap_disable(dev);

	if (ret == 0) {
		ret = gd32_qspi_wait_ready(dev, GD32_QSPI_PP_TIMEOUT_MS, false);
	}

	if ((ret == 0) && (addr == 0) && (len == cfg->flash_size)) {
		ret = gd32_qspi_write_enable(dev);
		if (ret == 0) {
			ret = gd32_qspi_cmd_simple(dev, SPI_NOR_CMD_CE);
		}
		if (ret == 0) {
			ret = gd32_qspi_wait_done(dev, GD32_QSPI_CE_TIMEOUT_MS, true);
		}
		gd32_qspi_unlock(dev);
		return ret;
	}

	while ((len > 0U) && (ret == 0)) {
		struct gd32_qspi_cmd cmd = {.addr_lines = 1U, .addr = (uint32_t)addr};
		uint32_t timeout_ms;
		size_t erase_size;

		if (((addr % SPI_NOR_BLOCK_SIZE) == 0) && (len >= SPI_NOR_BLOCK_SIZE)) {
			cmd.opcode = SPI_NOR_CMD_BE;
			erase_size = SPI_NOR_BLOCK_SIZE;
			timeout_ms = GD32_QSPI_BE_TIMEOUT_MS;
		} else {
			cmd.opcode = SPI_NOR_CMD_SE;
			erase_size = SPI_NOR_SECTOR_SIZE;
			timeout_ms = GD32_QSPI_SE_TIMEOUT_MS;
		}

		ret = gd32_qspi_write_enable(dev);
		if (ret != 0) {
			break;
		}

		ret = gd32_qspi_xfer(dev, &cmd, NULL, 0U, false);
		if (ret != 0) {
			break;
		}

		ret = gd32_qspi_wait_done(dev, timeout_ms, true);

		addr += erase_size;
		len -= erase_size;
	}

	gd32_qspi_unlock(dev);

	return ret;
}

static const struct flash_parameters flash_gd32_qspi_params = {
	.write_block_size = 1,
	.erase_value = 0xFF,
};

static const struct flash_parameters *flash_gd32_qspi_get_parameters(const struct device *dev)
{
	ARG_UNUSED(dev);

	return &flash_gd32_qspi_params;
}

static int flash_gd32_qspi_get_size(const struct device *dev, uint64_t *size)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;

	*size = cfg->flash_size;

	return 0;
}

#if defined(CONFIG_FLASH_PAGE_LAYOUT)
static void flash_gd32_qspi_pages_layout(const struct device *dev,
					 const struct flash_pages_layout **layout,
					 size_t *layout_size)
{
	struct flash_gd32_qspi_data *data = dev->data;

	*layout = &data->layout;
	*layout_size = 1;
}
#endif

#if defined(CONFIG_FLASH_JESD216_API)
static int flash_gd32_qspi_sfdp_read(const struct device *dev, off_t addr, void *buf, size_t len)
{
	int ret;

	if ((buf == NULL) || (addr < 0)) {
		return -EINVAL;
	}

	if (len == 0U) {
		return 0;
	}

	/* The SFDP address is 24 bits on the wire */
	if ((uint64_t)addr + len > GD32_QSPI_MAX_FLASH_SIZE) {
		return -EINVAL;
	}

	gd32_qspi_lock(dev);
	ret = gd32_qspi_mmap_disable(dev);
	if (ret == 0) {
		/* A failed erase can leave the flash busy; it would ignore the command */
		ret = gd32_qspi_wait_ready(dev, GD32_QSPI_PP_TIMEOUT_MS, false);
	}
	if (ret == 0) {
		ret = gd32_qspi_read_sfdp_raw(dev, addr, buf, len);
	}
	gd32_qspi_unlock(dev);

	return ret;
}

static int flash_gd32_qspi_read_jedec_id(const struct device *dev, uint8_t *id)
{
	int ret;

	if (id == NULL) {
		return -EINVAL;
	}

	gd32_qspi_lock(dev);
	ret = gd32_qspi_mmap_disable(dev);
	if (ret == 0) {
		/* A failed erase can leave the flash busy; it would ignore the command */
		ret = gd32_qspi_wait_ready(dev, GD32_QSPI_PP_TIMEOUT_MS, false);
	}
	if (ret == 0) {
		ret = gd32_qspi_read_jedec_id_raw(dev, id);
	}
	gd32_qspi_unlock(dev);

	return ret;
}
#endif /* CONFIG_FLASH_JESD216_API */

static void gd32_qspi_setup_cmds(const struct device *dev)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;
	struct flash_gd32_qspi_data *data = dev->data;
	uint8_t readoc = cfg->readoc;
	uint8_t writeoc = cfg->writeoc;

	if (readoc == GD32_QSPI_READOC_AUTO) {
		readoc = (cfg->bus_width == 4U) ? GD32_QSPI_READOC_READ_1_4_4
						: GD32_QSPI_READOC_FAST_READ;
	}

	if (writeoc == GD32_QSPI_WRITEOC_AUTO) {
		writeoc =
			(cfg->bus_width == 4U) ? GD32_QSPI_WRITEOC_PP_1_1_4 : GD32_QSPI_WRITEOC_PP;
	}

	memset(&data->read_cmd, 0, sizeof(data->read_cmd));
	data->read_cmd.addr_lines = 1U;
	data->read_cmd.data_lines = 1U;

	switch (readoc) {
	case GD32_QSPI_READOC_READ:
		data->read_cmd.opcode = SPI_NOR_CMD_READ;
		break;
	case GD32_QSPI_READOC_READ_1_1_4:
		data->read_cmd.opcode = SPI_NOR_CMD_QREAD;
		data->read_cmd.data_lines = 4U;
		data->read_cmd.dummy = SPI_NOR_DUMMY_RD;
		break;
	case GD32_QSPI_READOC_READ_1_4_4:
		data->read_cmd.opcode = SPI_NOR_CMD_4READ;
		data->read_cmd.addr_lines = 4U;
		data->read_cmd.alt_lines = 4U;
		data->read_cmd.alt = GD32_QSPI_4READ_MODE_BITS;
		data->read_cmd.data_lines = 4U;
		data->read_cmd.dummy = GD32_QSPI_4READ_DUMMY;
		break;
	default:
		data->read_cmd.opcode = SPI_NOR_CMD_READ_FAST;
		data->read_cmd.dummy = SPI_NOR_DUMMY_RD;
		break;
	}

	memset(&data->program_cmd, 0, sizeof(data->program_cmd));
	data->program_cmd.addr_lines = 1U;

	if (writeoc == GD32_QSPI_WRITEOC_PP_1_1_4) {
		data->program_cmd.opcode = SPI_NOR_CMD_PP_1_1_4;
		data->program_cmd.data_lines = 4U;
	} else {
		data->program_cmd.opcode = SPI_NOR_CMD_PP;
		data->program_cmd.data_lines = 1U;
	}
}

static int flash_gd32_qspi_hw_init(const struct device *dev)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;
	struct flash_gd32_qspi_data *data = dev->data;
	uint32_t bus_freq;
	uint32_t divider;
	int ret;

	if (!device_is_ready(cfg->clock) || !device_is_ready(cfg->reset.dev)) {
		LOG_ERR("clock or reset device not ready");
		return -ENODEV;
	}

	ret = clock_control_on(cfg->clock, (clock_control_subsys_t)&cfg->clkid);
	if (ret != 0) {
		LOG_ERR("cannot enable qspi clock: %d", ret);
		return ret;
	}

	ret = reset_line_toggle_dt(&cfg->reset);
	if (ret != 0) {
		LOG_ERR("cannot reset qspi: %d", ret);
		return ret;
	}

	ret = pinctrl_apply_state(cfg->pcfg, PINCTRL_STATE_DEFAULT);
	if (ret != 0) {
		LOG_ERR("cannot apply qspi pinctrl: %d", ret);
		return ret;
	}

	ret = clock_control_get_rate(cfg->clock, (clock_control_subsys_t)&cfg->clkid, &bus_freq);
	if (ret != 0) {
		LOG_ERR("cannot get qspi clock rate: %d", ret);
		return ret;
	}

	divider = MAX(DIV_ROUND_UP(bus_freq, cfg->max_frequency), 1U);
	if (divider > 256U) {
		LOG_ERR("qspi-max-frequency %u too low for %u Hz bus", cfg->max_frequency,
			bus_freq);
		return -EINVAL;
	}

	data->sck_hz = bus_freq / divider;

	/* FIFO threshold of one byte so FT tracks every byte for PIO and DMA */
	gd32_qspi_write_reg(cfg, GD32_QSPI_CTL,
			    ((divider - 1U) << 24) | CTL_FTL(0U) | QSPI_SAMPLE_SHIFTING_NONE);
	gd32_qspi_write_reg(cfg, GD32_QSPI_DCFG,
			    (((uint32_t)find_msb_set(cfg->flash_size) - 2U) << 16) |
				    QSPI_CS_HIGH_TIME_2_CYCLE | QSPI_CLOCK_SCK_LOW);
	gd32_qspi_write_reg(cfg, GD32_QSPI_CTL,
			    gd32_qspi_read_reg(cfg, GD32_QSPI_CTL) | QSPI_CTL_QSPIEN);

	LOG_DBG("bus %u Hz, sck %u Hz", bus_freq, bus_freq / divider);

	return 0;
}

static int gd32_qspi_check_id(const struct device *dev)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;
	uint8_t id[JESD216_READ_ID_LEN];
	uint8_t sfdp[JESD216_SFDP_SIZE(1)];
	int ret;

	ret = gd32_qspi_read_jedec_id_raw(dev, id);
	if (ret != 0) {
		return ret;
	}

	if (cfg->has_jedec_id && (memcmp(id, cfg->jedec_id, sizeof(id)) != 0)) {
		LOG_ERR("JEDEC ID %02x %02x %02x, expected %02x %02x %02x", id[0], id[1], id[2],
			cfg->jedec_id[0], cfg->jedec_id[1], cfg->jedec_id[2]);
		return -ENODEV;
	}

	ret = gd32_qspi_read_sfdp_raw(dev, 0, sfdp, sizeof(sfdp));
	if (ret != 0) {
		return ret;
	}

	if (jesd216_sfdp_magic((const struct jesd216_sfdp_header *)sfdp) != JESD216_SFDP_MAGIC) {
		LOG_WRN("SFDP header not found");
	} else {
		LOG_DBG("SFDP rev %u.%u", sfdp[5], sfdp[4]);
	}

	return 0;
}

static int flash_gd32_qspi_init(const struct device *dev)
{
	const struct flash_gd32_qspi_config *cfg = dev->config;
	struct flash_gd32_qspi_data *data = dev->data;
	int ret;

	if ((cfg->flash_size == 0U) || !IS_POWER_OF_TWO(cfg->flash_size) ||
	    (cfg->flash_size > GD32_QSPI_MAX_FLASH_SIZE) ||
	    (cfg->flash_size > DT_REG_SIZE_BY_IDX(GD32_QSPI_CTRL_NODE, 1))) {
		LOG_ERR("unsupported flash size %u", cfg->flash_size);
		return -EINVAL;
	}

	if (cfg->max_frequency == 0U) {
		LOG_ERR("qspi-max-frequency must not be zero");
		return -EINVAL;
	}

	if ((cfg->bus_width != 4U) && ((cfg->readoc == GD32_QSPI_READOC_READ_1_1_4) ||
				       (cfg->readoc == GD32_QSPI_READOC_READ_1_4_4) ||
				       (cfg->writeoc == GD32_QSPI_WRITEOC_PP_1_1_4))) {
		LOG_ERR("quad readoc/writeoc needs spi-bus-width = <4>");
		return -EINVAL;
	}

	k_sem_init(&data->lock, 1, 1);
	data->mmap_enabled = false;

#if GD32_QSPI_USE_DMA
	k_sem_init(&data->dma_sync, 0, 1);
	if (!device_is_ready(cfg->dma_dev)) {
		LOG_ERR("DMA device not ready");
		return -ENODEV;
	}
#endif

	gd32_qspi_setup_cmds(dev);

	ret = flash_gd32_qspi_hw_init(dev);
	if (ret != 0) {
		return ret;
	}

	ret = gd32_qspi_cmd_simple(dev, SPI_NOR_CMD_RESET_EN);
	if (ret == 0) {
		ret = gd32_qspi_cmd_simple(dev, SPI_NOR_CMD_RESET_MEM);
	}
	if (ret != 0) {
		return ret;
	}

	k_msleep(GD32_QSPI_RESET_WAIT_MS);

	ret = gd32_qspi_check_id(dev);
	if (ret != 0) {
		return ret;
	}

	if ((data->read_cmd.data_lines == 4U) || (data->program_cmd.data_lines == 4U)) {
		ret = gd32_qspi_quad_enable(dev);
		if (ret != 0) {
			return ret;
		}
	}

	ret = gd32_qspi_wait_ready(dev, GD32_QSPI_WRSR_TIMEOUT_MS, false);
	if (ret != 0) {
		return ret;
	}

#if defined(CONFIG_FLASH_PAGE_LAYOUT)
	data->layout.pages_size = SPI_NOR_SECTOR_SIZE;
	data->layout.pages_count = cfg->flash_size / SPI_NOR_SECTOR_SIZE;
#endif

	LOG_INF("read 0x%02x, program 0x%02x, %u KiB", data->read_cmd.opcode,
		data->program_cmd.opcode, cfg->flash_size / 1024U);

	return 0;
}

static DEVICE_API(flash, flash_gd32_qspi_driver_api) = {
	.read = flash_gd32_qspi_read,
	.write = flash_gd32_qspi_write,
	.erase = flash_gd32_qspi_erase,
	.get_parameters = flash_gd32_qspi_get_parameters,
	.get_size = flash_gd32_qspi_get_size,
#if defined(CONFIG_FLASH_PAGE_LAYOUT)
	.page_layout = flash_gd32_qspi_pages_layout,
#endif
#if defined(CONFIG_FLASH_JESD216_API)
	.sfdp_read = flash_gd32_qspi_sfdp_read,
	.read_jedec_id = flash_gd32_qspi_read_jedec_id,
#endif
};

PINCTRL_DT_DEFINE(GD32_QSPI_CTRL_NODE);

static struct flash_gd32_qspi_data flash_gd32_qspi_data_0;

static const struct flash_gd32_qspi_config flash_gd32_qspi_cfg_0 = {
	.reg = DT_REG_ADDR_BY_IDX(GD32_QSPI_CTRL_NODE, 0),
	.mmap_base = DT_REG_ADDR_BY_IDX(GD32_QSPI_CTRL_NODE, 1),
	.flash_size = DT_INST_PROP(0, size) / 8U,
	.max_frequency = DT_INST_PROP(0, qspi_max_frequency),
	.bus_width = DT_INST_PROP(0, spi_bus_width),
	.readoc = GD32_QSPI_READOC_FROM_DT(0),
	.writeoc = GD32_QSPI_WRITEOC_FROM_DT(0),
	.qer = GD32_QSPI_QER_FROM_DT(0),
	.has_jedec_id = DT_INST_NODE_HAS_PROP(0, jedec_id),
	.jedec_id = DT_INST_PROP_OR(0, jedec_id, {0}),
	.clkid = DT_CLOCKS_CELL(GD32_QSPI_CTRL_NODE, id),
	.clock = DEVICE_DT_GET(DT_CLOCKS_CTLR(GD32_QSPI_CTRL_NODE)),
	.reset = RESET_DT_SPEC_GET(GD32_QSPI_CTRL_NODE),
	.pcfg = PINCTRL_DT_DEV_CONFIG_GET(GD32_QSPI_CTRL_NODE),
#if GD32_QSPI_USE_DMA
	.dma_dev = DEVICE_DT_GET(DT_DMAS_CTLR_BY_IDX(GD32_QSPI_CTRL_NODE, 0)),
	.dma_channel = DT_DMAS_CELL_BY_IDX(GD32_QSPI_CTRL_NODE, 0, channel),
	.dma_slot = DT_DMAS_CELL_BY_IDX(GD32_QSPI_CTRL_NODE, 0, slot),
	.dma_priority = GD32_QSPI_DMA_PRIO(DT_DMAS_CELL_BY_IDX(GD32_QSPI_CTRL_NODE, 0, config)),
#endif
};

DEVICE_DT_INST_DEFINE(0, flash_gd32_qspi_init, NULL, &flash_gd32_qspi_data_0,
		      &flash_gd32_qspi_cfg_0, POST_KERNEL, CONFIG_FLASH_INIT_PRIORITY,
		      &flash_gd32_qspi_driver_api);
