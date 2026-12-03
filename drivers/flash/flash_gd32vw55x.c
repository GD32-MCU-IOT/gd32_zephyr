/*
 * Copyright (c) 2026, GigaDevice Semiconductor Inc.
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT gd_gd32vw55x_nv_flash

#include <stddef.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/logging/log.h>

/*
 * Vendor SDK raw-flash API: thin wrappers around the mask-ROM flash routines
 * (p_rom_api->flash_*). Direct FMC register programming from Zephyr is unsafe
 * here because the CPU executes from this very flash (XIP): while the flash
 * is stalled for program/erase the instruction fetch would read garbage. The
 * ROM routines run from mask ROM, and raw_flash_erase() additionally masks
 * interrupts around the erase call (raw_flash_write() needs no wrapping per
 * the vendor SDK's own usage).
 */
#include <raw_flash_api.h>

LOG_MODULE_REGISTER(flash_gd32vw55x, CONFIG_FLASH_LOG_LEVEL);

#define GD32VW55X_FLASH_BASE DT_INST_REG_ADDR(0)
#define GD32VW55X_FLASH_SIZE DT_INST_REG_SIZE(0)

/* Erase granularity of the ROM erase routine (4 KiB, from raw_flash_api.h). */
#define GD32VW55X_ERASE_PAGE_SIZE FLASH_PAGE_SIZE

static inline bool flash_gd32vw55x_range_valid(off_t offset, size_t len)
{
	return (offset >= 0) && (len <= GD32VW55X_FLASH_SIZE) &&
	       ((size_t)offset <= (GD32VW55X_FLASH_SIZE - len));
}

static int flash_gd32vw55x_read(const struct device *dev, off_t offset, void *data, size_t len)
{
	ARG_UNUSED(dev);

	if (len == 0U) {
		return 0;
	}
	if (!flash_gd32vw55x_range_valid(offset, len)) {
		return -EINVAL;
	}

	memcpy(data, (const void *)(GD32VW55X_FLASH_BASE + (uint32_t)offset), len);

	return 0;
}

static int flash_gd32vw55x_write(const struct device *dev, off_t offset, const void *data,
				 size_t len)
{
	ARG_UNUSED(dev);

	if (len == 0U) {
		return 0;
	}
	if (!flash_gd32vw55x_range_valid(offset, len)) {
		return -EINVAL;
	}

	return (raw_flash_write((uint32_t)offset, data, (int)len) == 0) ? 0 : -EIO;
}

static int flash_gd32vw55x_erase(const struct device *dev, off_t offset, size_t size)
{
	ARG_UNUSED(dev);

	if (size == 0U) {
		return 0;
	}
	if (!flash_gd32vw55x_range_valid(offset, size) ||
	    (((uint32_t)offset % GD32VW55X_ERASE_PAGE_SIZE) != 0U) ||
	    ((size % GD32VW55X_ERASE_PAGE_SIZE) != 0U)) {
		return -EINVAL;
	}

	return (raw_flash_erase((uint32_t)offset, (int)size) == 0) ? 0 : -EIO;
}

static const struct flash_parameters flash_gd32vw55x_parameters = {
	/* FMC programs one 32-bit word at a time. */
	.write_block_size = 4U,
	.erase_value = 0xffU,
};

static const struct flash_parameters *flash_gd32vw55x_get_parameters(const struct device *dev)
{
	ARG_UNUSED(dev);

	return &flash_gd32vw55x_parameters;
}

#ifdef CONFIG_FLASH_PAGE_LAYOUT
static const struct flash_pages_layout flash_gd32vw55x_pages_layout[] = {
	{
		.pages_count = GD32VW55X_FLASH_SIZE / GD32VW55X_ERASE_PAGE_SIZE,
		.pages_size = GD32VW55X_ERASE_PAGE_SIZE,
	},
};

static void flash_gd32vw55x_page_layout(const struct device *dev,
					const struct flash_pages_layout **layout,
					size_t *layout_size)
{
	ARG_UNUSED(dev);

	*layout = flash_gd32vw55x_pages_layout;
	*layout_size = ARRAY_SIZE(flash_gd32vw55x_pages_layout);
}
#endif /* CONFIG_FLASH_PAGE_LAYOUT */

static DEVICE_API(flash, flash_gd32vw55x_api) = {
	.read = flash_gd32vw55x_read,
	.write = flash_gd32vw55x_write,
	.erase = flash_gd32vw55x_erase,
	.get_parameters = flash_gd32vw55x_get_parameters,
#ifdef CONFIG_FLASH_PAGE_LAYOUT
	.page_layout = flash_gd32vw55x_page_layout,
#endif
};

static int flash_gd32vw55x_init(const struct device *dev)
{
	ARG_UNUSED(dev);

	/*
	 * Nothing to do: p_rom_api (used by the raw-flash API) is statically
	 * initialised to ROM_API_ARRAY_BASE by the vendor SDK, and the
	 * raw-flash erase-callback list is only touched when the SDK is built
	 * with CFG_BLE_SUPPORT (it is not in this tree).
	 */
	return 0;
}

DEVICE_DT_INST_DEFINE(0, flash_gd32vw55x_init, NULL, NULL, NULL, POST_KERNEL,
		      CONFIG_FLASH_INIT_PRIORITY, &flash_gd32vw55x_api);
