/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.
    Modified for the Mirage 2000 (riscv-mirage2000, from riscv-virt), 2026-12-12.

    Desc: mirage2000-riscv kernel internals (the Mirage 2000: Andes A25 in
          Gowin's AE350, RV32, M-mode, one hart).

    Adapted from arch/riscv64-sbi/kernel/kernel_intern.h: no SBI, MMU,
    PLIC, ACPI, device tree parse or boot package.
*/

#ifndef KERNEL_INTERN_H_
#define KERNEL_INTERN_H_

#include <aros/libcall.h>
#include <inttypes.h>
#include <exec/lists.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <utility/tagitem.h>
#include <stdio.h>
#include <stdarg.h>

#include "kernel_riscv.h"
#include "kernel_mmode.h"

#undef KernelBase
struct KernelBase;

#define __STR(x) #x
#define STR(x) __STR(x)

/*
 * The Mirage 2000's memory map (the AE350's, from Gowin's RiscV_AE350_SOC
 * Software Programming Manual; the Mirage 2000's own chips sit in the AE350's
 * extended AHB window at 0xE800_0000).
 */
#define M2K_RAM_BASE        0x00000000UL    /* fast RAM: the DDR3              */
#define M2K_RAM_SIZE        (128UL << 20)   /* the machine has 128 MB          */
#define M2K_KICK_BASE       0x07800000UL    /* the boot ROM loads the image here:
                                               the top 8 MB of fast RAM        */
#define M2K_CHIP_BASE       0xE8000000UL    /* chip RAM: the SDRAM, behind Mira */
#define M2K_CHIP_SIZE       (32UL << 20)    /* 32 MB: MEMF_CHIP                  */
#define M2K_PLMT_BASE       0xE6000000UL    /* the AE350's machine timer       */
#define M2K_PLMT_MTIME      (M2K_PLMT_BASE + 0x0)
#define M2K_PLMT_MTIMECMP   (M2K_PLMT_BASE + 0x8)   /* hart 0                  */
/* mtime counts the machine's own clock (148.75 MHz on the board; measured), and
   the system chip says how fast that is: asked, not assumed */
#define M2K_SYS_CLOCK       0xEF000008UL
#define M2K_TIMEBASE_HZ     (*(volatile uint32_t *)M2K_SYS_CLOCK)
#define M2K_UART_BASE       0xEF010000UL    /* the Mirage 2000's UART          */

/* The machine-mode files' contract (riscv-native/mmode, kernel_mmode.h) */
#define MMODE_TIMEBASE_HZ   M2K_TIMEBASE_HZ
#define MMODE_MTIMECMP      M2K_PLMT_MTIMECMP

/* The boot source the boot ROM passed (1 the flash, 2 the SD card) */
extern unsigned long __boot_source;

/* No test device to end a run: report and halt */
static inline void __attribute__((noreturn)) krnBoardExit(unsigned int code)
{
    (void)code;
    for (;;)
        asm volatile("wfi");
}

/* The hart we were booted on, as QEMU's reset code passed it */
extern unsigned long __boot_hartid;

/*
 * The time counter. The A25 has no time CSR (rdtime traps), so time is the
 * AE350's PLMT mtime, read in two halves (retried if the high half moved).
 * riscv-native reads it through RVI_ReadTime, set to this in kernel_cstart.
 */
static inline uint64_t krnPLMTReadTime(void)
{
    volatile uint32_t *mt = (volatile uint32_t *)M2K_PLMT_MTIME;
    uint32_t hi, lo;

    do
    {
        hi = mt[1];
        lo = mt[0];
    } while (hi != mt[1]);
    return ((uint64_t)hi << 32) | lo;
}
static inline uint64_t krnReadTime(void)
{
    return krnPLMTReadTime();
}
UQUAD krnReadTimeHook(void);

/* The console (kernel_mmode.h's krnUart*) is the Mirage 2000's UART (kernel_console.c) */

/* Our chips' interrupts (kernel_plic.c) */
void m2kPLICInit(void);
void m2kExternalIRQ(void);
void m2kPLICRescue(void);

/* The profiler, in place of krnTimerTick (kernel_profile.c) */
struct ExceptionContext;
void m2kProfileTick(struct ExceptionContext *ctx);

/* Trap entry (riscv-native's traps.S) */
extern void __trap_entry(void);

/* One hart: the logical CPU number is always 0 */
static inline int GetCPUNumber(void)
{
    return (int)krnRVCPUNumber();
}

#endif /* KERNEL_INTERN_H_ */
