/*
 * Copyright (c) 2026, GigaDevice Semiconductor Inc.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/init.h>
#include <zephyr/settings/settings.h>

/*
 * The settings subsystem has no SYS_INIT of its own: some piece of
 * board/application code must call settings_subsys_init(). For applications
 * that enable CONFIG_SETTINGS (NVS backend on the storage partition) it is
 * done here at board level -- this keeps upstream
 * sample code (e.g. samples/net/wifi/shell) untouched while making the
 * settings shell and any settings consumer work out of the box for every
 * application built for this board. Both calls are idempotent, so an
 * application (e.g. a Matter stack) initialising settings itself does not
 * conflict.
 */
static int gd32vw553h_start_settings_init(void)
{
	if (IS_ENABLED(CONFIG_SETTINGS)) {
		settings_subsys_init();
		settings_load();
	}

	return 0;
}

SYS_INIT(gd32vw553h_start_settings_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
