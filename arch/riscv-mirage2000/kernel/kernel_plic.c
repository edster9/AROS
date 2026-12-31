/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: The AE350's interrupt controller (PLIC), for our chips' interrupt lines.

    A line is a level: the chip holds it until its driver's handler has cleared
    the reason. The CPU claims a source, runs its handlers, and completes it.

    The CPU block samples the lines at a moment of its own. One that goes up just then
    confuses the PLIC: it takes the source as claimed, the CPU gets no interrupt,
    nobody completes it, and it never interrupts again. (Measured on the board: up to
    4 % of the time, until the design was changed so that it hardly ever happens.) A
    "complete" by hand frees the source, and does nothing to one that isn't claimed;
    so the 100 Hz tick does that for all of them.
*/

#include <aros/kernel.h>
#include <asm/cpu.h>

#include <kernel_base.h>
#include <kernel_globals.h>
#include <kernel_interrupts.h>

#include "kernel_intern.h"

#define PLIC_REG(off)       (*(volatile uint32_t *)(0xE4000000UL + (off)))
#define PLIC_PRIORITY(src)  PLIC_REG(4 * (src))
#define PLIC_ENABLE_M       PLIC_REG(0x2000)        /* hart 0, machine mode */
#define PLIC_THRESHOLD_M    PLIC_REG(0x200000)
#define PLIC_CLAIM_M        PLIC_REG(0x200004)      /* read: claim; write: complete */

/* Line 0 is the PLIC's source 4; lines 1..15 are 11..25 */
static inline uint32_t line_source(irqid_t line)
{
    return line ? 10 + line : 4;
}

/* RVI_ExternalIRQ: a device */
void m2kExternalIRQ(void)
{
    struct KernelBase *KernelBase = getKernelBase();
    uint32_t src;

    while ((src = PLIC_CLAIM_M) != 0)
    {
        if (KernelBase && src == 4)
            krnRunIRQHandlers(KernelBase, 0);
        else if (KernelBase && src >= 11 && src <= 25)
            krnRunIRQHandlers(KernelBase, src - 10);
        PLIC_CLAIM_M = src;
    }
}

/* From the tick: no handler is running now, so a source that's claimed is a lost one */
void m2kPLICRescue(void)
{
    uint32_t enabled = PLIC_ENABLE_M, src;

    for (src = 0; enabled; src++, enabled >>= 1)
        if (enabled & 1)
            PLIC_CLAIM_M = src;
}

/* Nothing enabled until someone has a handler for it (KrnAddIRQHandler()) */
void m2kPLICInit(void)
{
    PLIC_ENABLE_M = 0;
    PLIC_THRESHOLD_M = 0;
    csr_set(mie, MIE_MEIE);
}

/* (Both are called with interrupts off.) */
void ictl_enable_irq(irqid_t irq, struct KernelBase *KernelBase)
{
    (void)KernelBase;
    if (irq < IRQ_COUNT)
    {
        PLIC_PRIORITY(line_source(irq)) = 1;
        PLIC_ENABLE_M |= 1UL << line_source(irq);
    }
}

void ictl_disable_irq(irqid_t irq, struct KernelBase *KernelBase)
{
    (void)KernelBase;
    if (irq < IRQ_COUNT)
        PLIC_ENABLE_M &= ~(1UL << line_source(irq));
}
