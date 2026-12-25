/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * GD32VW55X PKCAU acceleration for the TF-PSA-Crypto p256-m driver (P-256).
 *
 * The build links with -Wl,--wrap=p256_<fn>, so p256-m's driver entry points
 * call the __wrap_p256_<fn>() below. Whenever the engine cannot be used the
 * call falls back to the original p256-m software through __real_p256_<fn>().
 * PKCAU RAM layout follows the vendor MSDK gd32vw55x_pkcau.c.
 */

#define DT_DRV_COMPAT gd_gd32vw55x_pkcau

#include <errno.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/gd32.h>
#include <zephyr/drivers/reset.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/util.h>
#include <mbedtls/platform_util.h>
#include <p256-m.h>

LOG_MODULE_REGISTER(crypto_gd32vw55x_pkcau, CONFIG_CRYPTO_LOG_LEVEL);

#define PKCAU_CTL   0x00U
#define PKCAU_STAT  0x04U
#define PKCAU_STATC 0x08U

#define CTL_PKCAUEN BIT(0)
#define CTL_START   BIT(1)
#define CTL_MODESEL GENMASK(13, 8)

#define STAT_BUSY BIT(16)
#define STAT_ENDF BIT(17)
#define STAT_ERRS (BIT(19) | BIT(20))

#define MODE_ECC_MUL      32U
#define MODE_ECDSA_SIGN   36U
#define MODE_ECDSA_VERIFY 38U

/* Scalar multiplication and ECDSA sign share the curve area */
#define OFF_LEN_BITS 0x400U /* k (mul) or n (sign) length in bits */
#define OFF_P_BITS   0x404U
#define OFF_A_SIGN   0x408U
#define OFF_A        0x40CU
#define OFF_P        0x460U
#define OFF_K        0x508U
#define OFF_X        0x55CU /* mul: in P.x / out R.x; sign: G.x */
#define OFF_Y        0x5B0U
#define SIGN_HASH    0xDE8U
#define SIGN_D       0xE3CU
#define SIGN_N       0xE94U
#define SIGN_R       0x700U
#define SIGN_S       0x754U
#define SIGN_STATUS  0xEE8U

#define VER_N_BITS 0x404U
#define VER_P_BITS 0x4B4U
#define VER_A_SIGN 0x45CU
#define VER_A      0x460U
#define VER_P      0x4B8U
#define VER_GX     0x5E8U
#define VER_GY     0x63CU
#define VER_QX     0xF40U
#define VER_QY     0xF94U
#define VER_R      0x1098U
#define VER_S      0xA44U
#define VER_HASH   0xFE8U
#define VER_N      0xD5CU
#define VER_RESULT 0x5B0U

/* 0 on A-cut silicon, where the vendor SDK does not use the ECDSA modes */
#define RCU_CHIP_CUT 0x138U

#define P256_BITS     256U
#define OP_TIMEOUT_US 1000000U
#define KEYGEN_TRIES  4

int __real_p256_gen_keypair(uint8_t priv[32], uint8_t pub[64]);
int __real_p256_public_from_private(uint8_t pub[64], const uint8_t priv[32]);
int __real_p256_ecdsa_sign(uint8_t sig[64], const uint8_t priv[32], const uint8_t *hash,
			   size_t hlen);
int __real_p256_ecdsa_verify(const uint8_t sig[64], const uint8_t pub[64], const uint8_t *hash,
			     size_t hlen);

struct gd32_pkcau_config {
	uintptr_t base;
	uintptr_t rcu;
	uint16_t clkid;
	struct reset_dt_spec reset;
};

static const struct gd32_pkcau_config cfg = {
	.base = DT_INST_REG_ADDR(0),
	.rcu = DT_REG_ADDR(DT_PARENT(DT_INST_CLOCKS_CTLR(0))),
	.clkid = DT_INST_CLOCKS_CELL(0, id),
	.reset = RESET_DT_SPEC_INST_GET(0),
};

static K_MUTEX_DEFINE(pkcau_lock);
static bool hw_ecdsa;

/* secp256r1 domain parameters, big-endian */
static const uint8_t p256_p[32] = {
	0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF,
	0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};
static const uint8_t p256_n[32] = {
	0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF,
	0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xBC, 0xE6, 0xFA, 0xAD, 0xA7, 0x17,
	0x9E, 0x84, 0xF3, 0xB9, 0xCA, 0xC2, 0xFC, 0x63, 0x25, 0x51,
};
static const uint8_t p256_gx[32] = {
	0x6B, 0x17, 0xD1, 0xF2, 0xE1, 0x2C, 0x42, 0x47, 0xF8, 0xBC, 0xE6,
	0xE5, 0x63, 0xA4, 0x40, 0xF2, 0x77, 0x03, 0x7D, 0x81, 0x2D, 0xEB,
	0x33, 0xA0, 0xF4, 0xA1, 0x39, 0x45, 0xD8, 0x98, 0xC2, 0x96,
};
static const uint8_t p256_gy[32] = {
	0x4F, 0xE3, 0x42, 0xE2, 0xFE, 0x1A, 0x7F, 0x9B, 0x8E, 0xE7, 0xEB,
	0x4A, 0x7C, 0x0F, 0x9E, 0x16, 0x2B, 0xCE, 0x33, 0x57, 0x6B, 0x31,
	0x5E, 0xCE, 0xCB, 0xB6, 0x40, 0x68, 0x37, 0xBF, 0x51, 0xF5,
};
/* |a| for a = -3; the sign goes into the A_SIGN word */
static const uint8_t p256_a_abs[32] = {[31] = 3};

static void ram_put_word(uint32_t off, uint32_t val)
{
	sys_write32(val, cfg.base + off);
}

/* PKCAU RAM holds operands least-significant word first, terminated by a zero word. */
static void ram_put(uint32_t off, const uint8_t be[32])
{
	for (unsigned int i = 0U; i < 8U; i++) {
		sys_write32(sys_get_be32(&be[28U - 4U * i]), cfg.base + off + 4U * i);
	}
	sys_write32(0U, cfg.base + off + 32U);
}

static void ram_get(uint32_t off, uint8_t be[32])
{
	for (unsigned int i = 0U; i < 8U; i++) {
		sys_put_be32(sys_read32(cfg.base + off + 4U * i), &be[28U - 4U * i]);
	}
}

static void ram_wipe(uint32_t off)
{
	for (unsigned int i = 0U; i < 9U; i++) {
		sys_write32(0U, cfg.base + off + 4U * i);
	}
}

static void pkcau_release(void)
{
	sys_write32(STAT_ENDF | STAT_ERRS, cfg.base + PKCAU_STATC);
	sys_write32(0U, cfg.base + PKCAU_CTL);
	k_mutex_unlock(&pkcau_lock);
}

static int pkcau_acquire(void)
{
	int ret;

	if (k_is_in_isr() || !device_is_ready(DEVICE_DT_INST_GET(0))) {
		return -ENODEV;
	}

	k_mutex_lock(&pkcau_lock, K_FOREVER);

	/* The vendor WiFi crypto (gd_mbedtls) drives the PKCAU without this lock. */
	if ((sys_read32(cfg.base + PKCAU_CTL) & CTL_PKCAUEN) != 0U) {
		k_mutex_unlock(&pkcau_lock);
		return -EBUSY;
	}

	/* Re-assert the gate: WiFi bring-up rewrites RCU_AHB2EN. */
	(void)clock_control_on(GD32_CLOCK_CONTROLLER, (clock_control_subsys_t)&cfg.clkid);

	ret = reset_line_toggle_dt(&cfg.reset);
	if (ret != 0) {
		k_mutex_unlock(&pkcau_lock);
		return ret;
	}

	sys_write32(CTL_PKCAUEN, cfg.base + PKCAU_CTL);
	if (!WAIT_FOR((sys_read32(cfg.base + PKCAU_STAT) & STAT_BUSY) == 0U, OP_TIMEOUT_US,
		      k_yield())) {
		pkcau_release();
		return -ETIMEDOUT;
	}
	sys_write32(STAT_ENDF | STAT_ERRS, cfg.base + PKCAU_STATC);

	return 0;
}

static int pkcau_run(uint32_t mode)
{
	uint32_t ctl = CTL_PKCAUEN | FIELD_PREP(CTL_MODESEL, mode);

	sys_write32(ctl, cfg.base + PKCAU_CTL);
	sys_write32(ctl | CTL_START, cfg.base + PKCAU_CTL);

	if (!WAIT_FOR((sys_read32(cfg.base + PKCAU_STAT) & (STAT_ENDF | STAT_ERRS)) != 0U,
		      OP_TIMEOUT_US, k_yield())) {
		return -ETIMEDOUT;
	}

	return ((sys_read32(cfg.base + PKCAU_STAT) & STAT_ERRS) != 0U) ? -EIO : 0;
}

static void put_curve(void)
{
	ram_put_word(OFF_LEN_BITS, P256_BITS);
	ram_put_word(OFF_P_BITS, P256_BITS);
	ram_put_word(OFF_A_SIGN, 1U);
	ram_put(OFF_A, p256_a_abs);
	ram_put(OFF_P, p256_p);
}

/* pub = k * G */
static int hw_mul_g(const uint8_t k[32], uint8_t pub[64])
{
	int ret = pkcau_acquire();

	if (ret != 0) {
		return ret;
	}

	put_curve();
	ram_put(OFF_K, k);
	ram_put(OFF_X, p256_gx);
	ram_put(OFF_Y, p256_gy);

	ret = pkcau_run(MODE_ECC_MUL);
	if (ret == 0) {
		ram_get(OFF_X, pub);
		ram_get(OFF_Y, &pub[32]);
	}

	ram_wipe(OFF_K);
	pkcau_release();
	return ret;
}

static int hw_sign(uint8_t sig[64], const uint8_t d[32], const uint8_t k[32], const uint8_t e[32])
{
	int ret = pkcau_acquire();

	if (ret != 0) {
		return ret;
	}

	put_curve();
	ram_put(OFF_K, k);
	ram_put(OFF_X, p256_gx);
	ram_put(OFF_Y, p256_gy);
	ram_put(SIGN_HASH, e);
	ram_put(SIGN_D, d);
	ram_put(SIGN_N, p256_n);

	ret = pkcau_run(MODE_ECDSA_SIGN);
	if (ret == 0) {
		/* Non-zero status: r or s came out as 0 */
		if ((sys_read32(cfg.base + SIGN_STATUS) & 0xFFU) != 0U) {
			ret = -EAGAIN;
		} else {
			ram_get(SIGN_R, sig);
			ram_get(SIGN_S, &sig[32]);
		}
	}

	ram_wipe(OFF_K);
	ram_wipe(SIGN_D);
	pkcau_release();
	return ret;
}

/* Returns 0 if valid, -EBADMSG if the signature does not match. */
static int hw_verify(const uint8_t sig[64], const uint8_t pub[64], const uint8_t e[32])
{
	int ret = pkcau_acquire();

	if (ret != 0) {
		return ret;
	}

	ram_put_word(VER_N_BITS, P256_BITS);
	ram_put_word(VER_P_BITS, P256_BITS);
	ram_put_word(VER_A_SIGN, 1U);
	ram_put(VER_A, p256_a_abs);
	ram_put(VER_P, p256_p);
	ram_put(VER_GX, p256_gx);
	ram_put(VER_GY, p256_gy);
	ram_put(VER_QX, pub);
	ram_put(VER_QY, &pub[32]);
	ram_put(VER_R, sig);
	ram_put(VER_S, &sig[32]);
	ram_put(VER_HASH, e);
	ram_put(VER_N, p256_n);

	ret = pkcau_run(MODE_ECDSA_VERIFY);
	if (ret == 0 && (sys_read32(cfg.base + VER_RESULT) & 0xFFU) != 0U) {
		ret = -EBADMSG;
	}

	pkcau_release();
	return ret;
}

/* Same as p256-m: leftmost 256 bits of the hash, reduced mod n. */
static void hash_to_e(uint8_t e[32], const uint8_t *hash, size_t hlen)
{
	size_t len = MIN(hlen, 32U);

	memset(e, 0, 32U - len);
	if (len != 0U) {
		memcpy(&e[32U - len], hash, len);
	}

	/* e < 2^256 < 2n, so one subtraction is enough */
	if (memcmp(e, p256_n, 32U) >= 0) {
		unsigned int borrow = 0U;

		for (int i = 31; i >= 0; i--) {
			unsigned int diff = (unsigned int)e[i] - p256_n[i] - borrow;

			e[i] = (uint8_t)diff;
			borrow = (diff >> 8) & 1U;
		}
	}
}

/* Random scalar in [1, n-1], drawn like p256-m does. */
static int gen_scalar(uint8_t s[32])
{
	for (int i = 0; i < KEYGEN_TRIES; i++) {
		if (p256_generate_random(s, 32U) != 0) {
			return P256_RANDOM_FAILED;
		}
		if (p256_validate_privkey(s) == P256_SUCCESS) {
			return P256_SUCCESS;
		}
	}

	return P256_RANDOM_FAILED;
}

static void log_fallback(const char *op, int err)
{
	if (err == -ETIMEDOUT || err == -EIO) {
		LOG_WRN("%s: PKCAU error %d, using software", op, err);
	} else {
		LOG_DBG("%s: PKCAU unavailable (%d), using software", op, err);
	}
}

int __wrap_p256_gen_keypair(uint8_t priv[32], uint8_t pub[64])
{
	int ret;

	if (gen_scalar(priv) != P256_SUCCESS) {
		return P256_RANDOM_FAILED;
	}

	ret = hw_mul_g(priv, pub);
	if (ret == 0) {
		return P256_SUCCESS;
	}

	log_fallback("keygen", ret);
	return __real_p256_public_from_private(pub, priv);
}

int __wrap_p256_public_from_private(uint8_t pub[64], const uint8_t priv[32])
{
	int ret;

	if (p256_validate_privkey(priv) != P256_SUCCESS) {
		return P256_INVALID_PRIVKEY;
	}

	ret = hw_mul_g(priv, pub);
	if (ret == 0) {
		return P256_SUCCESS;
	}

	log_fallback("pubkey", ret);
	return __real_p256_public_from_private(pub, priv);
}

int __wrap_p256_ecdsa_sign(uint8_t sig[64], const uint8_t priv[32], const uint8_t *hash,
			   size_t hlen)
{
	uint8_t k[32];
	uint8_t e[32];
	int ret;

	if (!hw_ecdsa) {
		return __real_p256_ecdsa_sign(sig, priv, hash, hlen);
	}

	if (p256_validate_privkey(priv) != P256_SUCCESS) {
		return P256_INVALID_PRIVKEY;
	}

	if (gen_scalar(k) != P256_SUCCESS) {
		return P256_RANDOM_FAILED;
	}

	hash_to_e(e, hash, hlen);
	ret = hw_sign(sig, priv, k, e);
	mbedtls_platform_zeroize(k, sizeof(k));
	if (ret == 0) {
		return P256_SUCCESS;
	}

	log_fallback("sign", ret);
	return __real_p256_ecdsa_sign(sig, priv, hash, hlen);
}

int __wrap_p256_ecdsa_verify(const uint8_t sig[64], const uint8_t pub[64], const uint8_t *hash,
			     size_t hlen)
{
	uint8_t e[32];
	int ret;

	if (!hw_ecdsa) {
		return __real_p256_ecdsa_verify(sig, pub, hash, hlen);
	}

	/* r and s must lie in [1, n-1], the same range as a private key */
	if (p256_validate_privkey(sig) != P256_SUCCESS ||
	    p256_validate_privkey(&sig[32]) != P256_SUCCESS) {
		return P256_INVALID_SIGNATURE;
	}
	if (p256_validate_pubkey(pub) != P256_SUCCESS) {
		return P256_INVALID_PUBKEY;
	}

	hash_to_e(e, hash, hlen);
	ret = hw_verify(sig, pub, e);
	if (ret == 0) {
		return P256_SUCCESS;
	}
	if (ret == -EBADMSG) {
		return P256_INVALID_SIGNATURE;
	}

	log_fallback("verify", ret);
	return __real_p256_ecdsa_verify(sig, pub, hash, hlen);
}

static int gd32_pkcau_init(const struct device *dev)
{
	ARG_UNUSED(dev);

	int ret = clock_control_on(GD32_CLOCK_CONTROLLER, (clock_control_subsys_t)&cfg.clkid);

	if (ret != 0) {
		return ret;
	}

	hw_ecdsa = sys_read32(cfg.rcu + RCU_CHIP_CUT) != 0U;
	LOG_INF("PKCAU ready, ECDSA on %s", hw_ecdsa ? "hardware" : "software (A-cut)");

	return 0;
}

DEVICE_DT_INST_DEFINE(0, gd32_pkcau_init, NULL, NULL, NULL, POST_KERNEL,
		      CONFIG_CRYPTO_INIT_PRIORITY, NULL);
