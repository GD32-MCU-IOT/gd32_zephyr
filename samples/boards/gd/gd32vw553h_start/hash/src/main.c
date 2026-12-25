/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * SHA-224/SHA-256 on the GD32VW55X HAU through the Zephyr crypto hash API:
 * one-shot hashing, reusing a session, and multipart (streamed) hashing.
 */

#include <string.h>
#include <zephyr/crypto/crypto.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#define SHA256_LEN 32
#define SHA224_LEN 28

/* FIPS 180-4 example vectors */
static const char msg_abc[] = "abc";
static const char msg_448[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";

static const char sha256_abc[] = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
static const char sha256_empty[] =
	"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
static const char sha256_448[] = "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
static const char sha224_abc[] = "23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7";

static int passed;
static int failed;

static void check(const char *name, const uint8_t *digest, size_t len, const char *expected_hex)
{
	uint8_t expected[SHA256_LEN];
	char hex[2 * SHA256_LEN + 1];

	hex2bin(expected_hex, strlen(expected_hex), expected, sizeof(expected));
	bin2hex(digest, len, hex, sizeof(hex));

	if (memcmp(digest, expected, len) == 0) {
		passed++;
		printk("[PASS] %-28s %s\n", name, hex);
	} else {
		failed++;
		printk("[FAIL] %-28s %s\n       expected %s\n", name, hex, expected_hex);
	}
}

/* One-shot: begin session, hash a whole buffer, free session. */
static int sha256_oneshot(const struct device *dev, const uint8_t *data, size_t len,
			  uint8_t digest[SHA256_LEN])
{
	struct hash_ctx ctx = {.flags = CAP_SYNC_OPS | CAP_SEPARATE_IO_BUFS};
	struct hash_pkt pkt = {.in_buf = data, .in_len = len, .out_buf = digest};
	int rc;

	rc = hash_begin_session(dev, &ctx, CRYPTO_HASH_ALGO_SHA256);
	if (rc != 0) {
		return rc;
	}

	rc = hash_compute(&ctx, &pkt);
	hash_free_session(dev, &ctx);

	return rc;
}

/* Multipart: feed the message in slices, then finish with hash_compute(). */
static int sha256_multipart(const struct device *dev, const uint8_t *data, size_t len, size_t slice,
			    uint8_t digest[SHA256_LEN])
{
	struct hash_ctx ctx = {.flags = CAP_SYNC_OPS | CAP_SEPARATE_IO_BUFS};
	struct hash_pkt last = {.in_buf = NULL, .in_len = 0, .out_buf = digest};
	int rc;

	rc = hash_begin_session(dev, &ctx, CRYPTO_HASH_ALGO_SHA256);
	if (rc != 0) {
		return rc;
	}

	for (size_t off = 0; off < len; off += slice) {
		struct hash_pkt pkt = {.in_buf = &data[off], .in_len = MIN(slice, len - off)};

		rc = hash_update(&ctx, &pkt);
		if (rc != 0) {
			goto out;
		}
	}

	rc = hash_compute(&ctx, &last);

out:
	/* Always free: an unfinished multipart message keeps the HAU locked. */
	hash_free_session(dev, &ctx);
	return rc;
}

int main(void)
{
	const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(hau));
	uint8_t digest[SHA256_LEN];
	int rc;

	printk("GD32VW55X HAU SHA-256 sample\n");

	if (!device_is_ready(dev)) {
		printk("HAU device not ready\n");
		return 0;
	}

	/* 1. One-shot hashing */
	rc = sha256_oneshot(dev, (const uint8_t *)msg_abc, strlen(msg_abc), digest);
	if (rc == 0) {
		check("SHA-256(\"abc\")", digest, SHA256_LEN, sha256_abc);
	} else {
		printk("[FAIL] one-shot rc=%d\n", rc);
		failed++;
	}

	rc = sha256_oneshot(dev, NULL, 0, digest);
	if (rc == 0) {
		check("SHA-256(\"\")", digest, SHA256_LEN, sha256_empty);
	} else {
		printk("[FAIL] empty rc=%d\n", rc);
		failed++;
	}

	/* 2. One session, several independent messages (SHA-224 here) */
	struct hash_ctx ctx = {.flags = CAP_SYNC_OPS | CAP_SEPARATE_IO_BUFS};

	rc = hash_begin_session(dev, &ctx, CRYPTO_HASH_ALGO_SHA224);
	if (rc == 0) {
		for (int i = 0; i < 2; i++) {
			struct hash_pkt pkt = {
				.in_buf = (const uint8_t *)msg_abc,
				.in_len = strlen(msg_abc),
				.out_buf = digest,
			};

			rc = hash_compute(&ctx, &pkt);
			if (rc != 0) {
				printk("[FAIL] SHA-224 rc=%d\n", rc);
				failed++;
				break;
			}
			check(i == 0 ? "SHA-224(\"abc\") #1" : "SHA-224(\"abc\") #2", digest,
			      SHA224_LEN, sha224_abc);
		}
		hash_free_session(dev, &ctx);
	} else {
		printk("[FAIL] SHA-224 session rc=%d\n", rc);
		failed++;
	}

	/* 3. Multipart hashing with uneven slice sizes */
	rc = sha256_multipart(dev, (const uint8_t *)msg_448, strlen(msg_448), 7, digest);
	if (rc == 0) {
		check("SHA-256(448-bit) multipart", digest, SHA256_LEN, sha256_448);
	} else {
		printk("[FAIL] multipart rc=%d\n", rc);
		failed++;
	}

	if (failed == 0) {
		printk("All %d checks passed\n", passed);
	} else {
		printk("%d of %d checks FAILED\n", failed, passed + failed);
	}

	return 0;
}
