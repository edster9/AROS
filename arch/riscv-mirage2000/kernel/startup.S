/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.
    Modified for the Mirage 2000 (riscv-mirage2000, from riscv-virt), 2026-12-12.

    Desc: M-mode entry point for the mirage2000-riscv target.

    The Mirage 2000's boot ROM loads this image (as a KICK image: a 32-byte
    header, then this) to 0x0780_0000 and calls the entry in M-mode with
        a0 = the boot source (1 the flash, 2 the SD card)
    There is one hart (the A25); any other would park. No device tree. Adapted from
    arch/riscv64-sbi/kernel/startup.S (no boot image header, M CSRs,
    32-bit stores).
*/

#include <aros/config.h>

	.section .aros.init,"ax"
	.globl	_start
	.type	_start,%function
_start:
	/* No interrupts until the dispatcher exists */
	csrw	mie, zero
	csrci	mstatus, 0x8		/* MSTATUS_MIE */

	csrr	t0, mhartid
	bnez	t0, __hart_park
	mv	s0, a0			/* the boot source, kept through .bss clearing */

.option push
.option norelax
	la	gp, __global_pointer$
.option pop

	la	sp, __boot_stack_end

	/* Traps go to the dispatcher in direct mode (4-byte aligned) */
	la	t0, __trap_entry
	csrw	mtvec, t0

	/* FPU state on (ilp32d code may use FP registers anywhere); vector
	   state stays off, the scheduler tracks it per task */
	li	t0, 0x2000		/* RV_STATUS_FS_INITIAL */
	csrs	mstatus, t0

	/* Clear .bss (the ldscript 4-aligns __bss_start/__bss_end) */
	la	t0, __bss_start
	la	t1, __bss_end
1:	bgeu	t0, t1, 2f
	sw	zero, 0(t0)
	addi	t0, t0, 4
	j	1b
2:
	/* kernel_cstart(hartid, fdt, boot source): no device tree */
	csrr	a0, mhartid
	li	a1, 0
	mv	a2, s0
	call	kernel_cstart

	.balign	4
__hart_park:
3:	wfi
	j	3b

	.section .bss
	.balign	16
__boot_stack:
	.space	65536
__boot_stack_end:
