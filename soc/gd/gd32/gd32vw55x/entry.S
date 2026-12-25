/*
 * Copyright (c) 2026 GigaDevice Semiconductor Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "nuclei_csr.h"

#include <zephyr/toolchain.h>
#include <zephyr/arch/riscv/csr.h>

GTEXT(__nuclei_start)
SECTION_FUNC(init, __nuclei_start)
	/* Disable Global Interrupt */
	csrc mstatus, MSTATUS_MIE
	/* Jump to logical address first to ensure correct operation of RAM region  */
	la	a0, __nuclei_start
	li	a1, 1
	slli	a1, a1, 29 # 0x2000 0000
	bleu	a1, a0, _start0800
	srli	a1, a1, 2  # 0x0800 0000
	bleu	a1, a0, _start0800
	la	a0, _start0800
	add	a0, a0, a1
	jr	a0

_start0800:
	/* Set the NMI base to share with mtvec by setting CSR_MMISC_CTL */
	li	t0, 0x200
	csrs	CSR_MMISC_CTL, t0

	/* XIP image: nothing else enables the I-Cache without the vendor MBL. */
	csrsi	0x7ca, 1	/* CSR_MCACHE_CTL.IC_EN */

	/*
	 * Do not rely on MBL/ROM leaving the performance counters enabled.
	 * MCOUNTINHIBIT.CY gates MCYCLE and MCOUNTINHIBIT.IR gates MINSTRET;
	 * clearing the register enables all implemented performance counters.
	 * These counters are independent of MTIMER: Zephyr's RISCV_MACHINE_TIMER
	 * reads MTIMER, whose TIMESTOP state is handled in soc_early_init_hook().
	 */
	csrw	mcountinhibit, zero

	/*
	 * MBL can leave MTVT2 enabled and pointing to its ROM non-vectored
	 * interrupt entry. Zephyr uses mtvec/_isr_wrapper in the current
	 * non-vectored ECLIC configuration, so disable MTVT2 before interrupts
	 * are enabled; otherwise the ROM prologue runs with an incompatible
	 * stack-switching contract.
	 *
	 * MSCRATCHCSWL is used by that ROM prologue but not by Zephyr. Scrub it
	 * defensively so an accidental ROM entry cannot reuse MBL's stale stack.
	 */
	csrw	CSR_MTVT2, zero
	csrw	CSR_MSCRATCHCSWL, zero

	/* Jump to common start */
	tail __start
