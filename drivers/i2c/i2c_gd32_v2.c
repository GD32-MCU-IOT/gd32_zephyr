/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * GD32 I2C controller with the TIMING/STAT/STATC/RDATA/TDATA register layout
 * (GD32VW55x). Controller mode only, interrupt driven, AUTOEND never used so
 * STOP/RESTART placement is fully under software control.
 */

#define DT_DRV_COMPAT gd_gd32_i2c_v2

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/gd32.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/drivers/reset.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <gd32_i2c.h>

LOG_MODULE_REGISTER(i2c_gd32_v2, CONFIG_I2C_LOG_LEVEL);

#include "i2c-priv.h"

#define I2C_GD32_V2_MAX_CHUNK 255U

#define I2C_GD32_V2_ERR_MASK                                                                       \
	(I2C_STAT_BERR | I2C_STAT_LOSTARB | I2C_STAT_OUERR | I2C_STAT_PECERR | I2C_STAT_TIMEOUT |  \
	 I2C_STAT_SMBALT)

#define I2C_GD32_V2_INT_MASK                                                                       \
	(I2C_CTL0_TIE | I2C_CTL0_RBNEIE | I2C_CTL0_NACKIE | I2C_CTL0_STPDETIE | I2C_CTL0_TCIE |    \
	 I2C_CTL0_ERRIE)

struct i2c_gd32_v2_config {
	uint32_t reg;
	uint32_t bitrate;
	uint16_t clkid;
	struct reset_dt_spec reset;
	const struct pinctrl_dev_config *pcfg;
	void (*irq_cfg_func)(void);
};

struct i2c_gd32_v2_data {
	struct k_sem bus_mutex;
	struct k_sem sync_sem;
	uint32_t dev_config;
	uint8_t *buf;
	uint32_t len;
	/* Message continues into the next one without a repeated START. */
	bool reload_at_end;
	bool stop;
	bool nack;
	uint32_t errs;
};

struct i2c_gd32_v2_timing_spec {
	uint32_t rate;
	uint16_t scldel_ns;
	uint16_t sdadel_ns;
	uint8_t low_parts;
	uint8_t high_parts;
};

static uint32_t i2c_gd32_v2_chunk_ctl1(const struct i2c_gd32_v2_data *data, uint32_t ctl1)
{
	uint32_t chunk = MIN(data->len, I2C_GD32_V2_MAX_CHUNK);

	ctl1 &= ~(I2C_CTL1_BYTENUM | I2C_CTL1_RELOAD);
	ctl1 |= (chunk << 16U) & I2C_CTL1_BYTENUM;

	if ((data->len > chunk) || data->reload_at_end) {
		ctl1 |= I2C_CTL1_RELOAD;
	}

	return ctl1;
}

static void i2c_gd32_v2_complete(const struct device *dev)
{
	const struct i2c_gd32_v2_config *cfg = dev->config;
	struct i2c_gd32_v2_data *data = dev->data;

	I2C_CTL0(cfg->reg) &= ~I2C_GD32_V2_INT_MASK;
	k_sem_give(&data->sync_sem);
}

static void i2c_gd32_v2_isr(const struct device *dev)
{
	const struct i2c_gd32_v2_config *cfg = dev->config;
	struct i2c_gd32_v2_data *data = dev->data;
	uint32_t stat = I2C_STAT(cfg->reg);

	if ((stat & I2C_GD32_V2_ERR_MASK) != 0U) {
		data->errs |= stat & I2C_GD32_V2_ERR_MASK;
		/* STATC clear bits share bit positions with the STAT error flags. */
		I2C_STATC(cfg->reg) = stat & I2C_GD32_V2_ERR_MASK;
		i2c_gd32_v2_complete(dev);
		return;
	}

	if ((stat & I2C_STAT_NACK) != 0U) {
		I2C_STATC(cfg->reg) = I2C_STATC_NACKC;
		data->nack = true;
		I2C_CTL1(cfg->reg) |= I2C_CTL1_STOP;
		return;
	}

	if ((stat & I2C_STAT_STPDET) != 0U) {
		I2C_STATC(cfg->reg) = I2C_STATC_STPDETC;
		i2c_gd32_v2_complete(dev);
		return;
	}

	if (((stat & I2C_STAT_RBNE) != 0U) && (data->len > 0U)) {
		*data->buf++ = (uint8_t)I2C_RDATA(cfg->reg);
		data->len--;
	}

	if (((stat & I2C_STAT_TI) != 0U) && (data->len > 0U)) {
		I2C_TDATA(cfg->reg) = *data->buf++;
		data->len--;
	}

	if ((stat & I2C_STAT_TCR) != 0U) {
		if (data->len > 0U) {
			/* Writing BYTENUM releases the stretched SCL and clears TCR. */
			I2C_CTL1(cfg->reg) = i2c_gd32_v2_chunk_ctl1(
				data, I2C_CTL1(cfg->reg) & ~(I2C_CTL1_START | I2C_CTL1_STOP));
		} else {
			/* SCL stays stretched until the next message reloads BYTENUM. */
			i2c_gd32_v2_complete(dev);
		}
		return;
	}

	if ((stat & I2C_STAT_TC) != 0U) {
		if (data->stop) {
			I2C_CTL1(cfg->reg) |= I2C_CTL1_STOP;
		} else {
			i2c_gd32_v2_complete(dev);
		}
	}
}

static int i2c_gd32_v2_msg(const struct device *dev, struct i2c_msg *msg, bool start, bool stop,
			   bool reload_at_end, uint16_t addr)
{
	const struct i2c_gd32_v2_config *cfg = dev->config;
	struct i2c_gd32_v2_data *data = dev->data;
	bool read = (msg->flags & I2C_MSG_RW_MASK) == I2C_MSG_READ;
	uint32_t ctl1;
	uint32_t int_mask;

	data->buf = msg->buf;
	data->len = msg->len;
	data->stop = stop;
	data->reload_at_end = reload_at_end;
	data->nack = false;
	data->errs = 0U;
	k_sem_reset(&data->sync_sem);

	ctl1 = I2C_CTL1(cfg->reg) & ~(I2C_CTL1_START | I2C_CTL1_STOP);

	if (start) {
		ctl1 &= ~(I2C_CTL1_SADDRESS | I2C_CTL1_TRDIR | I2C_CTL1_ADD10EN | I2C_CTL1_HEAD10R |
			  I2C_CTL1_AUTOEND);

		if (((msg->flags & I2C_MSG_ADDR_10_BITS) != 0U) ||
		    ((data->dev_config & I2C_ADDR_10_BITS) != 0U)) {
			ctl1 |= I2C_CTL1_ADD10EN | (addr & I2C_CTL1_SADDRESS);
		} else {
			ctl1 |= ((uint32_t)addr & 0x7FU) << 1U;
		}

		if (read) {
			ctl1 |= I2C_CTL1_TRDIR;
		}

		ctl1 |= I2C_CTL1_START;
	}

	ctl1 = i2c_gd32_v2_chunk_ctl1(data, ctl1);

	int_mask = I2C_CTL0_TCIE | I2C_CTL0_NACKIE | I2C_CTL0_STPDETIE | I2C_CTL0_ERRIE |
		   (read ? I2C_CTL0_RBNEIE : I2C_CTL0_TIE);

	I2C_CTL1(cfg->reg) = ctl1;
	I2C_CTL0(cfg->reg) |= int_mask;

	if (k_sem_take(&data->sync_sem, K_MSEC(100U + msg->len)) != 0) {
		I2C_CTL0(cfg->reg) &= ~I2C_GD32_V2_INT_MASK;
		LOG_ERR("transfer timeout (addr 0x%x)", addr);
		return -EIO;
	}

	if (data->errs != 0U) {
		LOG_ERR("bus error 0x%x (addr 0x%x)", data->errs, addr);
		return -EIO;
	}

	if (data->nack) {
		LOG_DBG("NACK (addr 0x%x)", addr);
		return -EIO;
	}

	return 0;
}

static int i2c_gd32_v2_transfer(const struct device *dev, struct i2c_msg *msgs, uint8_t num_msgs,
				uint16_t addr)
{
	const struct i2c_gd32_v2_config *cfg = dev->config;
	struct i2c_gd32_v2_data *data = dev->data;
	bool prev_stop = true;
	int err = 0;

	if (num_msgs == 0U) {
		return 0;
	}

	for (uint8_t i = 0U; i < num_msgs; i++) {
		/* Only a single zero-length write (address probe) is supported. */
		if ((msgs[i].len == 0U) &&
		    ((num_msgs > 1U) || ((msgs[i].flags & I2C_MSG_RW_MASK) == I2C_MSG_READ))) {
			return -EINVAL;
		}
	}

	k_sem_take(&data->bus_mutex, K_FOREVER);

	I2C_CTL0(cfg->reg) |= I2C_CTL0_I2CEN;

	if ((I2C_STAT(cfg->reg) & I2C_STAT_I2CBSY) != 0U) {
		err = -EBUSY;
		goto out;
	}

	for (uint8_t i = 0U; i < num_msgs; i++) {
		struct i2c_msg *msg = &msgs[i];
		struct i2c_msg *next = (i + 1U < num_msgs) ? &msgs[i + 1U] : NULL;
		uint8_t dir = msg->flags & I2C_MSG_RW_MASK;
		bool start = prev_stop || ((msg->flags & I2C_MSG_RESTART) != 0U) ||
			     (dir != (msgs[i - 1U].flags & I2C_MSG_RW_MASK));
		bool stop = ((msg->flags & I2C_MSG_STOP) != 0U) || (next == NULL);
		bool reload_at_end = !stop && ((next->flags & I2C_MSG_RESTART) == 0U) &&
				     ((next->flags & I2C_MSG_RW_MASK) == dir);

		err = i2c_gd32_v2_msg(dev, msg, start, stop, reload_at_end, addr);
		if (err < 0) {
			break;
		}

		prev_stop = stop;
	}

out:
	/* Clearing I2CEN also resets the state machine after an error. */
	I2C_CTL0(cfg->reg) &= ~I2C_CTL0_I2CEN;

	k_sem_give(&data->bus_mutex);

	return err;
}

static int i2c_gd32_v2_calc_timing(uint32_t clk, const struct i2c_gd32_v2_timing_spec *spec,
				   uint32_t *timing)
{
	for (uint32_t psc = 0U; psc <= 15U; psc++) {
		uint32_t tick_hz = clk / (psc + 1U);
		uint32_t period = DIV_ROUND_UP(tick_hz, spec->rate);
		uint32_t low =
			DIV_ROUND_UP(period * spec->low_parts, spec->low_parts + spec->high_parts);
		uint32_t high = period - low;
		uint32_t scldel = DIV_ROUND_UP((uint64_t)spec->scldel_ns * tick_hz, NSEC_PER_SEC);
		uint32_t sdadel = DIV_ROUND_UP((uint64_t)spec->sdadel_ns * tick_hz, NSEC_PER_SEC);

		if ((low > 256U) || (high > 256U) || (scldel > 16U) || (sdadel > 15U)) {
			continue;
		}

		if ((low < 2U) || (high < 1U)) {
			return -ENOTSUP;
		}

		scldel = MAX(scldel, 1U);

		*timing = (psc << 28U) | ((scldel - 1U) << 20U) | (sdadel << 16U) |
			  ((high - 1U) << 8U) | (low - 1U);
		return 0;
	}

	return -ENOTSUP;
}

static int i2c_gd32_v2_configure(const struct device *dev, uint32_t dev_config)
{
	const struct i2c_gd32_v2_config *cfg = dev->config;
	struct i2c_gd32_v2_data *data = dev->data;
	struct i2c_gd32_v2_timing_spec spec;
	uint32_t clk;
	uint32_t timing;
	int err;

	if ((dev_config & I2C_MODE_CONTROLLER) == 0U) {
		return -ENOTSUP;
	}

	/* Setup/hold times and low:high ratio per I2C spec tLOW/tHIGH/tSU;DAT minimums. */
	switch (I2C_SPEED_GET(dev_config)) {
	case I2C_SPEED_STANDARD:
		spec = (struct i2c_gd32_v2_timing_spec){I2C_BITRATE_STANDARD, 1000U, 500U, 1U, 1U};
		break;
	case I2C_SPEED_FAST:
		spec = (struct i2c_gd32_v2_timing_spec){I2C_BITRATE_FAST, 500U, 250U, 2U, 1U};
		break;
	case I2C_SPEED_FAST_PLUS:
		spec = (struct i2c_gd32_v2_timing_spec){I2C_BITRATE_FAST_PLUS, 200U, 0U, 2U, 1U};
		break;
	default:
		return -ENOTSUP;
	}

	err = clock_control_get_rate(GD32_CLOCK_CONTROLLER, (clock_control_subsys_t)&cfg->clkid,
				     &clk);
	if (err < 0) {
		return err;
	}

	err = i2c_gd32_v2_calc_timing(clk, &spec, &timing);
	if (err < 0) {
		LOG_ERR("no TIMING for %u Hz from %u Hz clock", spec.rate, clk);
		return err;
	}

	k_sem_take(&data->bus_mutex, K_FOREVER);

	I2C_CTL0(cfg->reg) &= ~I2C_CTL0_I2CEN;
	I2C_TIMING(cfg->reg) = timing;
	data->dev_config = dev_config;

	k_sem_give(&data->bus_mutex);

	LOG_DBG("clk %u Hz, rate %u Hz, TIMING 0x%08x", clk, spec.rate, timing);

	return 0;
}

static int i2c_gd32_v2_get_config(const struct device *dev, uint32_t *dev_config)
{
	struct i2c_gd32_v2_data *data = dev->data;

	*dev_config = data->dev_config;

	return 0;
}

static DEVICE_API(i2c, i2c_gd32_v2_driver_api) = {
	.configure = i2c_gd32_v2_configure,
	.get_config = i2c_gd32_v2_get_config,
	.transfer = i2c_gd32_v2_transfer,
#ifdef CONFIG_I2C_RTIO
	.iodev_submit = i2c_iodev_submit_fallback,
#endif
};

static int i2c_gd32_v2_init(const struct device *dev)
{
	const struct i2c_gd32_v2_config *cfg = dev->config;
	struct i2c_gd32_v2_data *data = dev->data;
	int err;

	err = pinctrl_apply_state(cfg->pcfg, PINCTRL_STATE_DEFAULT);
	if (err < 0) {
		return err;
	}

	k_sem_init(&data->bus_mutex, 1, 1);
	k_sem_init(&data->sync_sem, 0, 1);

	(void)clock_control_on(GD32_CLOCK_CONTROLLER, (clock_control_subsys_t)&cfg->clkid);

	(void)reset_line_toggle_dt(&cfg->reset);

	cfg->irq_cfg_func();

	return i2c_gd32_v2_configure(dev, I2C_MODE_CONTROLLER | i2c_map_dt_bitrate(cfg->bitrate));
}

#define I2C_GD32_V2_INIT(inst)                                                                     \
	PINCTRL_DT_INST_DEFINE(inst);                                                              \
	static void i2c_gd32_v2_irq_cfg_func_##inst(void)                                          \
	{                                                                                          \
		IRQ_CONNECT(DT_INST_IRQ_BY_NAME(inst, event, irq),                                 \
			    DT_INST_IRQ_BY_NAME(inst, event, priority), i2c_gd32_v2_isr,           \
			    DEVICE_DT_INST_GET(inst), 0);                                          \
		irq_enable(DT_INST_IRQ_BY_NAME(inst, event, irq));                                 \
                                                                                                   \
		IRQ_CONNECT(DT_INST_IRQ_BY_NAME(inst, error, irq),                                 \
			    DT_INST_IRQ_BY_NAME(inst, error, priority), i2c_gd32_v2_isr,           \
			    DEVICE_DT_INST_GET(inst), 0);                                          \
		irq_enable(DT_INST_IRQ_BY_NAME(inst, error, irq));                                 \
	}                                                                                          \
	static struct i2c_gd32_v2_data i2c_gd32_v2_data_##inst;                                    \
	static const struct i2c_gd32_v2_config i2c_gd32_v2_cfg_##inst = {                          \
		.reg = DT_INST_REG_ADDR(inst),                                                     \
		.bitrate = DT_INST_PROP(inst, clock_frequency),                                    \
		.clkid = DT_INST_CLOCKS_CELL(inst, id),                                            \
		.reset = RESET_DT_SPEC_INST_GET(inst),                                             \
		.pcfg = PINCTRL_DT_INST_DEV_CONFIG_GET(inst),                                      \
		.irq_cfg_func = i2c_gd32_v2_irq_cfg_func_##inst,                                   \
	};                                                                                         \
	I2C_DEVICE_DT_INST_DEFINE(inst, i2c_gd32_v2_init, NULL, &i2c_gd32_v2_data_##inst,          \
				  &i2c_gd32_v2_cfg_##inst, POST_KERNEL, CONFIG_I2C_INIT_PRIORITY,  \
				  &i2c_gd32_v2_driver_api);

DT_INST_FOREACH_STATUS_OKAY(I2C_GD32_V2_INIT)
