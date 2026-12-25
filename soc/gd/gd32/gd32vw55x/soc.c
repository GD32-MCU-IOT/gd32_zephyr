/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/init.h>
#include <zephyr/irq.h>

#include <gd32vw55x.h>

void soc_early_init_hook(void)
{
	uint32_t key;

	key = irq_lock();

	SystemInit();

#ifdef __SYSTIMER_PRESENT
	/* SystemInit() sets MTIMECTL.CLKSRC but does not clear TIMESTOP. If the
	 * boot ROM/MBL left TIMESTOP set, the Nuclei systimer never advances and
	 * Zephyr's RISCV_MACHINE_TIMER wedges every k_msleep()/k_busy_wait().
	 * Start the systimer explicitly before the kernel timer driver uses it.
	 */
	SysTimer_SetControlValue((SysTimer_GetControlValue() | SysTimer_MTIMECTL_CLKSRC_Msk) &
				 ~SysTimer_MTIMECTL_TIMESTOP_Msk);
#endif

	irq_unlock(key);
}

void sys_arch_reboot(int type)
{
	ARG_UNUSED(type);

	SysTimer_SoftwareReset();
}
