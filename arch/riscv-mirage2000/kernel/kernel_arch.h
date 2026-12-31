/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Machine-specific kernel definitions for the Mirage 2000.

    Replaces rom/kernel/kernel_arch.h, whose defaults turn the interrupt
    controller calls into no-ops.
*/

#ifndef KERNEL_ARCH_H
#define KERNEL_ARCH_H

#include <kernel_cpu.h>        /* riscv-native's */
#include <kernel_irqtypes.h>   /* irqid_t - this header may be reached without kernel_base.h */

/*
 * Interrupt numbers are the lines our chips have to the CPU (EXT_INT[15:0]):
 * 0 Iris (a picture is finished), 1 the UART, 2 Ida, 3 Bella.
 */
#define IRQ_COUNT       16
#define HW_IRQ_COUNT    IRQ_COUNT

/* Interrupt controller, over the AE350's PLIC (kernel_plic.c) */
extern void ictl_enable_irq(irqid_t irq, struct KernelBase *KernelBase);
extern void ictl_disable_irq(irqid_t irq, struct KernelBase *KernelBase);

#endif /* KERNEL_ARCH_H */
