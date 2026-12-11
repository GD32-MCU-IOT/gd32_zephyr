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

/**
 * @brief Switch a GD32 QSPI NOR flash device into memory-mapped mode.
 *
 * After this call flash_read() copies from the controller memory window and
 * the flash content can be accessed directly at the window address. The next
 * flash_write() or flash_erase() call returns the controller to indirect mode.
 *
 * @param dev Flash device.
 *
 * @return 0 on success, negative errno code on failure.
 */
int flash_gd32_qspi_memory_mapped_enable(const struct device *dev);

/**
 * @brief Return a GD32 QSPI NOR flash device to indirect mode.
 *
 * @param dev Flash device.
 *
 * @return 0 on success, negative errno code on failure.
 */
int flash_gd32_qspi_memory_mapped_disable(const struct device *dev);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_INCLUDE_DRIVERS_FLASH_GD32_QSPI_FLASH_API_EXTENSIONS_H_ */
