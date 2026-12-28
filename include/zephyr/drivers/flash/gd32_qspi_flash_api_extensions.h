/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Header file for GD32 QSPI flash extended operations.
 */

#ifndef ZEPHYR_INCLUDE_DRIVERS_FLASH_GD32_QSPI_FLASH_API_EXTENSIONS_H_
#define ZEPHYR_INCLUDE_DRIVERS_FLASH_GD32_QSPI_FLASH_API_EXTENSIONS_H_

#include <zephyr/device.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Both functions exist only when CONFIG_FLASH_GD32_QSPI_MEMORY_MAPPED=y */
#if defined(CONFIG_FLASH_GD32_QSPI_MEMORY_MAPPED) || defined(__DOXYGEN__)

/**
 * @brief Switch a GD32 QSPI NOR flash device into memory-mapped mode.
 *
 * Requires CONFIG_FLASH_GD32_QSPI_MEMORY_MAPPED=y.
 *
 * After this call flash_read() copies from the controller memory window and
 * the flash content can be accessed directly at the window address.
 *
 * Any flash_write(), flash_erase(), flash_sfdp_read() or flash_read_jedec_id()
 * call with a valid, non-zero length disables the window and does not restore
 * it, even if the call fails. The window must not be accessed while one of
 * these calls is in progress or after it has returned, until this function is
 * called again. The caller must serialize direct window accesses with those
 * calls. Calls rejected for invalid arguments or with zero length leave the
 * mode unchanged.
 *
 * @param dev Flash device.
 *
 * @return 0 on success, negative errno code on failure.
 */
int flash_gd32_qspi_memory_mapped_enable(const struct device *dev);

/**
 * @brief Return a GD32 QSPI NOR flash device to indirect mode.
 *
 * Requires CONFIG_FLASH_GD32_QSPI_MEMORY_MAPPED=y.
 *
 * If the controller cannot be aborted the driver stops using the memory
 * window and flash_read() falls back to indirect mode, which then reports the
 * error.
 *
 * @param dev Flash device.
 *
 * @return 0 on success, negative errno code on failure.
 */
int flash_gd32_qspi_memory_mapped_disable(const struct device *dev);

#endif /* CONFIG_FLASH_GD32_QSPI_MEMORY_MAPPED */

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_INCLUDE_DRIVERS_FLASH_GD32_QSPI_FLASH_API_EXTENSIONS_H_ */
