/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * ECDSA P-256 sign/verify on the GD32VW55X PKCAU through the PSA Crypto API.
 * With CONFIG_CRYPTO_GD32VW55X_PKCAU_P256 the PSA P-256 operations run on the
 * PKCAU; the application only uses standard psa_* calls.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <psa/crypto.h>

#define ALG PSA_ALG_ECDSA(PSA_ALG_SHA_256)

/* RFC 6979 A.2.5: P-256, SHA-256, message "sample" */
static const char msg[] = "sample";
static const char rfc_priv[] = "C9AFA9D845BA75166B5C215767B1D6934E50C3DB36E89B127B8A622B120F6721";
static const uint8_t rfc_pub[] = {
	0x04, 0x60, 0xFE, 0xD4, 0xBA, 0x25, 0x5A, 0x9D, 0x31, 0xC9, 0x61, 0xEB, 0x74,
	0xC6, 0x35, 0x6D, 0x68, 0xC0, 0x49, 0xB8, 0x92, 0x3B, 0x61, 0xFA, 0x6C, 0xE6,
	0x69, 0x62, 0x2E, 0x60, 0xF2, 0x9F, 0xB6, 0x79, 0x03, 0xFE, 0x10, 0x08, 0xB8,
	0xBC, 0x99, 0xA4, 0x1A, 0xE9, 0xE9, 0x56, 0x28, 0xBC, 0x64, 0xF2, 0xF1, 0xB2,
	0x0C, 0x2D, 0x7E, 0x9F, 0x51, 0x77, 0xA3, 0xC2, 0x94, 0xD4, 0x46, 0x22, 0x99,
};
static const uint8_t rfc_sig[] = {
	0xEF, 0xD4, 0x8B, 0x2A, 0xAC, 0xB6, 0xA8, 0xFD, 0x11, 0x40, 0xDD, 0x9C, 0xD4,
	0x5E, 0x81, 0xD6, 0x9D, 0x2C, 0x87, 0x7B, 0x56, 0xAA, 0xF9, 0x91, 0xC3, 0x4D,
	0x0E, 0xA8, 0x4E, 0xAF, 0x37, 0x16, 0xF7, 0xCB, 0x1C, 0x94, 0x2D, 0x65, 0x7C,
	0x41, 0xD4, 0x36, 0xC7, 0xA1, 0xB6, 0xE2, 0x9F, 0x65, 0xF3, 0xE9, 0x00, 0xDB,
	0xB9, 0xAF, 0xF4, 0x06, 0x4D, 0xC4, 0xAB, 0x2F, 0x84, 0x3A, 0xCD, 0xA8,
};

static int passed;
static int failed;

static void check(const char *name, bool ok)
{
	if (ok) {
		passed++;
		printk("[PASS] %s\n", name);
	} else {
		failed++;
		printk("[FAIL] %s\n", name);
	}
}

static void print_hex(const char *label, const uint8_t *data, size_t len)
{
	char hex[2 * 65 + 1];

	bin2hex(data, len, hex, sizeof(hex));
	printk("  %-10s %s\n", label, hex);
}

/* priv == NULL generates a new random key pair */
static psa_key_id_t make_key(const uint8_t *priv)
{
	psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
	psa_key_id_t key = PSA_KEY_ID_NULL;
	psa_status_t st;

	psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
	psa_set_key_bits(&attr, 256);
	psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_VERIFY_HASH);
	psa_set_key_algorithm(&attr, ALG);

	st = (priv != NULL) ? psa_import_key(&attr, priv, 32, &key) : psa_generate_key(&attr, &key);
	if (st != PSA_SUCCESS) {
		printk("key %s failed: %d\n", priv != NULL ? "import" : "generate", st);
	}

	return key;
}

/* Verify-only key, e.g. a public key received from a server */
static psa_key_id_t make_public_key(const uint8_t *pub, size_t len)
{
	psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
	psa_key_id_t key = PSA_KEY_ID_NULL;

	psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
	psa_set_key_bits(&attr, 256);
	psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_VERIFY_HASH);
	psa_set_key_algorithm(&attr, ALG);

	if (psa_import_key(&attr, pub, len, &key) != PSA_SUCCESS) {
		printk("public key import failed\n");
	}

	return key;
}

int main(void)
{
	uint8_t priv[32], sig[64], hash[32], buf[65];
	psa_key_id_t key;
	size_t len;
	psa_status_t st;

	printk("GD32VW55X PKCAU ECDSA P-256 sample\n");

	st = psa_crypto_init();
	if (st != PSA_SUCCESS) {
		printk("psa_crypto_init failed: %d\n", st);
		return 0;
	}

	hex2bin(rfc_priv, strlen(rfc_priv), priv, sizeof(priv));
	psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)msg, strlen(msg), hash, sizeof(hash),
			 &len);
	print_hex("SHA-256", hash, sizeof(hash));

	/* 1. Verify a known signature with a public key */
	key = make_public_key(rfc_pub, sizeof(rfc_pub));
	st = psa_verify_hash(key, ALG, hash, sizeof(hash), rfc_sig, sizeof(rfc_sig));
	check("verify RFC 6979 signature", st == PSA_SUCCESS);

	memcpy(sig, rfc_sig, sizeof(sig));
	sig[63] ^= 0x01;
	st = psa_verify_hash(key, ALG, hash, sizeof(hash), sig, sizeof(sig));
	check("reject tampered signature", st == PSA_ERROR_INVALID_SIGNATURE);
	psa_destroy_key(key);

	/* 2. Public key derivation from a known private key */
	key = make_key(priv);
	st = psa_export_public_key(key, buf, sizeof(buf), &len);
	check("public key from private key",
	      st == PSA_SUCCESS && len == sizeof(rfc_pub) && memcmp(buf, rfc_pub, len) == 0);
	psa_destroy_key(key);

	/* 3. Generate a key pair, sign and verify */
	key = make_key(NULL);
	st = psa_export_public_key(key, buf, sizeof(buf), &len);
	check("generate key pair", st == PSA_SUCCESS);
	print_hex("public key", buf, len);

	st = psa_sign_hash(key, ALG, hash, sizeof(hash), sig, sizeof(sig), &len);
	check("sign", st == PSA_SUCCESS && len == sizeof(sig));
	print_hex("signature", sig, sizeof(sig));

	st = psa_verify_hash(key, ALG, hash, sizeof(hash), sig, sizeof(sig));
	check("verify own signature", st == PSA_SUCCESS);
	psa_destroy_key(key);

	if (failed == 0) {
		printk("All %d checks passed\n", passed);
	} else {
		printk("%d of %d checks FAILED\n", failed, passed + failed);
	}

	return 0;
}
