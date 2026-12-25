/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/devicetree.h>
#include <zephyr/toolchain.h>
#include <zephyr/linker/sections.h>

#if !defined(CONFIG_XIP)
#error "GD32E53x SRAM initialization requires XIP"
#endif

/* RCU_RSTSCK: LPRSTF | PORRSTF | BORRSTF, SRAM may have lost power */
#define GD32_RCU_RSTSCK       (DT_REG_ADDR(DT_NODELABEL(rcu)) + 0x24)
#define GD32_SRAM_LOST_FLAGS  0x8A000000
#define GD32_RCU_RSTSCK_RSTFC 0x01000000

_ASM_FILE_PROLOGUE

GTEXT(soc_early_reset_hook)

SECTION_FUNC(TEXT, soc_early_reset_hook)
	ldr r0, =GD32_RCU_RSTSCK
	ldr r0, [r0]
	ldr r1, =GD32_SRAM_LOST_FLAGS
	tst r0, r1
	beq 3f
	ldr r0, =DT_REG_ADDR(DT_CHOSEN(zephyr_sram))
	ldr r1, =DT_REG_ADDR(DT_CHOSEN(zephyr_sram)) + DT_REG_SIZE(DT_CHOSEN(zephyr_sram))
	movs r2, #0
1:
	cmp r0, r1
	bcs 2f
	str r2, [r0], #4
	b 1b
2:
	/* Flags persist until cleared; stale ones would clear SRAM on warm resets */
	ldr r0, =GD32_RCU_RSTSCK
	ldr r1, [r0]
	orr r1, r1, #GD32_RCU_RSTSCK_RSTFC
	str r1, [r0]
3:
	bx lr
