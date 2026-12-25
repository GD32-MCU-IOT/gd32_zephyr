/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Register-level, polled driver for the GD32VW55X HAU (SHA-224/SHA-256).
 * Register sequences follow the vendor MSDK gd32vw55x_hau_sha_md5.c.
 */

#define DT_DRV_COMPAT gd_gd32vw55x_hau

#include <string.h>
#include <zephyr/crypto/crypto.h>
#include <zephyr/device.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/gd32.h>
#include <zephyr/drivers/reset.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(crypto_gd32vw55x_hau, CONFIG_CRYPTO_LOG_LEVEL);

/* HAU registers (see MSDK plf/.../Include/gd32vw55x_hau.h) */
#define HAU_CTL   0x00U
#define HAU_DI    0x04U
#define HAU_CFG   0x08U
#define HAU_DO(n) (((n) < 5U) ? (0x0CU + 4U * (n)) : (0x310U + 4U * (n)))
#define HAU_STAT  0x24U

#define CTL_START      BIT(2)
#define CTL_DATAM_8BIT (2U << 4)
#define CTL_ALGM_0     BIT(7)
#define CTL_ALGM_1     BIT(18)

#define CFG_VBL(n) ((n) & 0x1FU)
#define CFG_CALEN  BIT(8)

#define STAT_CCF BIT(1)

/* Same spin budget as the vendor SHAMD5_BSY_TIMEOUT. */
#define POLL_LIMIT 0x10000U

#define HAU_CAPS (CAP_SYNC_OPS | CAP_SEPARATE_IO_BUFS)

struct gd32_hau_session {
	uint32_t algo_ctl;
	uint8_t digest_len;
	uint8_t tail[4];
	uint8_t tail_len;
	bool started;
	bool in_use;
};

struct gd32_hau_config {
	uint32_t base;
	uint16_t clkid;
	struct reset_dt_spec reset;
};

struct gd32_hau_data {
	struct k_mutex lock;
	/* Held from the first chunk of a message until its digest is read. */
	struct k_sem engine;
	struct gd32_hau_session sessions[CONFIG_CRYPTO_GD32VW55X_HAU_MAX_SESSION];
};

static void gd32_hau_start(const struct device *dev, struct gd32_hau_session *s)
{
	const struct gd32_hau_config *cfg = dev->config;
	struct gd32_hau_data *data = dev->data;

	k_sem_take(&data->engine, K_FOREVER);
	/* Re-assert the gate: WiFi bring-up rewrites RCU_AHB2EN. */
	(void)clock_control_on(GD32_CLOCK_CONTROLLER, (clock_control_subsys_t)&cfg->clkid);

	sys_write32(0U, cfg->base + HAU_CFG);
	sys_write32(s->algo_ctl, cfg->base + HAU_CTL);
	sys_write32(s->algo_ctl | CTL_START, cfg->base + HAU_CTL);

	s->tail_len = 0U;
	s->started = true;
}

static void gd32_hau_stop(const struct device *dev, struct gd32_hau_session *s)
{
	struct gd32_hau_data *data = dev->data;

	s->started = false;
	k_sem_give(&data->engine);
}

/* Push whole words; carry a partial trailing word over to the next chunk. */
static void gd32_hau_feed(uint32_t base, struct gd32_hau_session *s, const uint8_t *in, size_t len)
{
	if (len == 0U) {
		return;
	}

	if (s->tail_len != 0U) {
		size_t n = MIN(sizeof(s->tail) - s->tail_len, len);

		memcpy(&s->tail[s->tail_len], in, n);
		s->tail_len += n;
		in += n;
		len -= n;

		if (s->tail_len < sizeof(s->tail)) {
			return;
		}

		sys_write32(sys_get_le32(s->tail), base + HAU_DI);
		s->tail_len = 0U;
	}

	for (; len >= 4U; in += 4U, len -= 4U) {
		sys_write32(sys_get_le32(in), base + HAU_DI);
	}

	memcpy(s->tail, in, len);
	s->tail_len = len;
}

static int gd32_hau_finish(uint32_t base, struct gd32_hau_session *s, uint8_t *out)
{
	uint32_t vbl = 8U * s->tail_len;
	uint32_t i;

	sys_write32(CFG_VBL(vbl), base + HAU_CFG);

	if (s->tail_len != 0U) {
		uint8_t last[4] = {0};

		memcpy(last, s->tail, s->tail_len);
		sys_write32(sys_get_le32(last), base + HAU_DI);
	}

	sys_write32(~STAT_CCF, base + HAU_STAT);
	sys_write32(CFG_VBL(vbl) | CFG_CALEN, base + HAU_CFG);

	for (i = 0; i < POLL_LIMIT; i++) {
		if ((sys_read32(base + HAU_STAT) & STAT_CCF) != 0U) {
			break;
		}
	}

	if (i == POLL_LIMIT) {
		LOG_ERR("digest timeout");
		return -ETIMEDOUT;
	}

	for (i = 0; i < s->digest_len / 4U; i++) {
		sys_put_be32(sys_read32(base + HAU_DO(i)), &out[i * 4U]);
	}

	return 0;
}

static int gd32_hau_handler(struct hash_ctx *ctx, struct hash_pkt *pkt, bool finish)
{
	const struct device *dev = ctx->device;
	const struct gd32_hau_config *cfg = dev->config;
	struct gd32_hau_session *s = ctx->drv_sessn_state;
	int ret = 0;

	if ((pkt->in_len != 0U && pkt->in_buf == NULL) || (finish && pkt->out_buf == NULL)) {
		return -EINVAL;
	}

	if (!s->started) {
		gd32_hau_start(dev, s);
	}

	gd32_hau_feed(cfg->base, s, pkt->in_buf, pkt->in_len);

	if (finish) {
		ret = gd32_hau_finish(cfg->base, s, pkt->out_buf);
		gd32_hau_stop(dev, s);
	}

	return ret;
}

static int gd32_hau_begin_session(const struct device *dev, struct hash_ctx *ctx,
				  enum hash_algo algo)
{
	struct gd32_hau_data *data = dev->data;
	struct gd32_hau_session *s = NULL;
	uint32_t algo_ctl;
	uint8_t digest_len;

	if ((ctx->flags & ~HAU_CAPS) != 0U) {
		return -ENOTSUP;
	}

	switch (algo) {
	case CRYPTO_HASH_ALGO_SHA224:
		algo_ctl = CTL_ALGM_1;
		digest_len = 28U;
		break;
	case CRYPTO_HASH_ALGO_SHA256:
		algo_ctl = CTL_ALGM_1 | CTL_ALGM_0;
		digest_len = 32U;
		break;
	default:
		return -ENOTSUP;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	for (size_t i = 0; i < ARRAY_SIZE(data->sessions); i++) {
		if (!data->sessions[i].in_use) {
			s = &data->sessions[i];
			s->in_use = true;
			break;
		}
	}
	k_mutex_unlock(&data->lock);

	if (s == NULL) {
		LOG_ERR("no free session");
		return -ENOSPC;
	}

	s->algo_ctl = algo_ctl | CTL_DATAM_8BIT;
	s->digest_len = digest_len;
	s->tail_len = 0U;
	s->started = false;

	ctx->drv_sessn_state = s;
	ctx->hash_hndlr = gd32_hau_handler;
	ctx->started = false;

	return 0;
}

static int gd32_hau_free_session(const struct device *dev, struct hash_ctx *ctx)
{
	struct gd32_hau_data *data = dev->data;
	struct gd32_hau_session *s = ctx->drv_sessn_state;

	if (s == NULL) {
		return -EINVAL;
	}

	if (s->started) {
		gd32_hau_stop(dev, s);
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	memset(s, 0, sizeof(*s));
	k_mutex_unlock(&data->lock);

	ctx->drv_sessn_state = NULL;

	return 0;
}

static int gd32_hau_query_caps(const struct device *dev)
{
	ARG_UNUSED(dev);

	return HAU_CAPS;
}

static int gd32_hau_init(const struct device *dev)
{
	const struct gd32_hau_config *cfg = dev->config;
	struct gd32_hau_data *data = dev->data;
	int ret;

	k_mutex_init(&data->lock);
	k_sem_init(&data->engine, 1, 1);

	ret = clock_control_on(GD32_CLOCK_CONTROLLER, (clock_control_subsys_t)&cfg->clkid);
	if (ret != 0) {
		return ret;
	}

	return reset_line_toggle_dt(&cfg->reset);
}

static DEVICE_API(crypto, gd32_hau_api) = {
	.hash_begin_session = gd32_hau_begin_session,
	.hash_free_session = gd32_hau_free_session,
	.query_hw_caps = gd32_hau_query_caps,
};

static struct gd32_hau_data gd32_hau_data_0;

static const struct gd32_hau_config gd32_hau_config_0 = {
	.base = DT_INST_REG_ADDR(0),
	.clkid = DT_INST_CLOCKS_CELL(0, id),
	.reset = RESET_DT_SPEC_INST_GET(0),
};

DEVICE_DT_INST_DEFINE(0, gd32_hau_init, NULL, &gd32_hau_data_0, &gd32_hau_config_0, POST_KERNEL,
		      CONFIG_CRYPTO_INIT_PRIORITY, &gd32_hau_api);
