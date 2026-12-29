/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Register-level driver for the GD32VW55X TRNG. The vendor standard-peripheral
 * gd32vw55x_trng.c is a thin wrapper around these three registers; and note the
 * vendor SDK's random_get() is actually a libc PRNG seeded once from the TRNG
 * (plf/src/trng/trng.c, the #if 0 branch is the hardware path) -- here every
 * word comes straight from hardware instead.
 */

#define DT_DRV_COMPAT gd_gd32vw55x_trng

#include <zephyr/device.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/gd32.h>
#include <zephyr/drivers/entropy.h>
#include <zephyr/drivers/reset.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/util.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(entropy_gd32vw55x, CONFIG_ENTROPY_LOG_LEVEL);

/* TRNG registers (see MSDK plf/.../Include/gd32vw55x_trng.h) */
#define TRNG_CTL  0x00u
#define TRNG_STAT 0x04u
#define TRNG_DATA 0x08u

#define TRNG_CTL_EN BIT(2) /* TRNG enable */

#define TRNG_STAT_DRDY BIT(0) /* random data ready */
#define TRNG_STAT_CECS BIT(1) /* clock error */
#define TRNG_STAT_SECS BIT(2) /* seed error */

/* The vendor SDK uses a 0xFFFF spin budget on DRDY. */
#define DRDY_POLL_LIMIT 0x10000u

struct entropy_gd32vw55x_config {
	uint32_t base;
	uint16_t clkid;
};

static int entropy_gd32vw55x_wait_drdy(uint32_t base)
{
	for (uint32_t i = 0; i < DRDY_POLL_LIMIT; i++) {
		uint32_t stat = sys_read32(base + TRNG_STAT);

		if ((stat & TRNG_STAT_DRDY) != 0) {
			return 0;
		}
		if ((stat & (TRNG_STAT_CECS | TRNG_STAT_SECS)) != 0) {
			LOG_ERR("TRNG error, STAT=0x%08x", stat);
			return -EIO;
		}
	}

	LOG_ERR("TRNG data-ready timeout");
	return -ETIMEDOUT;
}

static const struct reset_dt_spec entropy_gd32vw55x_rst = RESET_DT_SPEC_INST_GET(0);

/* Bring the block up: clock on -> reset pulse -> enable -> wait DRDY.
 * Mirrors the vendor SDK's lazy trng_configuration() (plf/src/trng/trng.c).
 */
static int entropy_gd32vw55x_hw_enable(const struct entropy_gd32vw55x_config *cfg)
{
	int ret;

	ret = clock_control_on(GD32_CLOCK_CONTROLLER, (clock_control_subsys_t)&cfg->clkid);
	if (ret != 0) {
		return ret;
	}

	ret = reset_line_toggle_dt(&entropy_gd32vw55x_rst);
	if (ret != 0) {
		return ret;
	}

	sys_write32(TRNG_CTL_EN, cfg->base + TRNG_CTL);

	return entropy_gd32vw55x_wait_drdy(cfg->base);
}

static int entropy_gd32vw55x_fetch(const struct device *dev, uint8_t *dst, uint16_t len)
{
	const struct entropy_gd32vw55x_config *cfg = dev->config;

	/* The vendor clock-tree re-init (SystemInit -> rcu_deinit) rewrites
	 * RCU_AHB2EN wholesale during WiFi bring-up, which can clobber our gate
	 * (and at PRE_KERNEL_1 time PLLDIG -- the TRNG's clock source -- is not
	 * even running yet). Whenever the block looks dead (enable bit reads 0),
	 * redo the bring-up here, mirroring the vendor's lazy init.
	 */
	if ((sys_read32(cfg->base + TRNG_CTL) & TRNG_CTL_EN) == 0) {
		int ret = entropy_gd32vw55x_hw_enable(cfg);

		if (ret != 0) {
			return ret;
		}
	}

	while (len != 0) {
		int ret = entropy_gd32vw55x_wait_drdy(cfg->base);

		if (ret != 0) {
			return ret;
		}

		uint32_t word = sys_read32(cfg->base + TRNG_DATA);
		uint16_t n = MIN(len, (uint16_t)sizeof(word));

		memcpy(dst, &word, n);
		dst += n;
		len -= n;
	}

	return 0;
}

static int entropy_gd32vw55x_get_entropy(const struct device *dev, uint8_t *buffer, uint16_t length)
{
	return entropy_gd32vw55x_fetch(dev, buffer, length);
}

static int entropy_gd32vw55x_get_entropy_isr(const struct device *dev, uint8_t *buffer,
					     uint16_t length, uint32_t flags)
{
	/* A fresh word takes ~25 cycles at 160 MHz, so busy-waiting is fine even
	 * in ISR context; the flags only matter for drivers that would block
	 * longer (see entropy_gd32.c).
	 */
	ARG_UNUSED(flags);
	return entropy_gd32vw55x_fetch(dev, buffer, length);
}

static DEVICE_API(entropy, entropy_gd32vw55x_api) = {
	.get_entropy = entropy_gd32vw55x_get_entropy,
	.get_entropy_isr = entropy_gd32vw55x_get_entropy_isr,
};

static int entropy_gd32vw55x_init(const struct device *dev)
{
	const struct entropy_gd32vw55x_config *cfg = dev->config;
	int ret = entropy_gd32vw55x_hw_enable(cfg);

	/* Not fatal: this runs at PRE_KERNEL_1, before the vendor clock tree is
	 * up (PLLDIG, the TRNG clock source, is still off and SystemInit would
	 * clobber the gate anyway). The fetch path re-brings-up lazily.
	 */
	if (ret != 0) {
		LOG_WRN("early TRNG bring-up failed (%d), will retry on first use", ret);
	}

	return 0;
}

static const struct entropy_gd32vw55x_config entropy_gd32vw55x_cfg = {
	.base = DT_INST_REG_ADDR(0),
	.clkid = DT_INST_CLOCKS_CELL(0, id),
};

DEVICE_DT_INST_DEFINE(0, entropy_gd32vw55x_init, NULL, NULL, &entropy_gd32vw55x_cfg, PRE_KERNEL_1,
		      CONFIG_ENTROPY_INIT_PRIORITY, &entropy_gd32vw55x_api);
