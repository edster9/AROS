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

#undef KernelBase
struct KernelBase;

#define __STR(x) #x
#define STR(x) __STR(x)

/*
 * Machine-mode timer bits: asm/cpu.h names only the bits shared code
 * uses (FS sits at the same bits in mstatus as in sstatus).
 */
#define MIE_MTIE            0x00000080UL    /* mie: machine timer enable  */
#define MIP_MTIP            0x00000080UL    /* mip: machine timer pending */

/*
 * The Mirage 2000's memory map (the AE350's, from Gowin's RiscV_AE350_SOC
 * Software Programming Manual; the Mirage 2000's own chips sit in the AE350's
 * extended AHB window at 0xE800_0000).
 */
#define M2K_RAM_BASE        0x00000000UL    /* fast RAM: the DDR3              */
#define M2K_RAM_SIZE        (128UL << 20)   /* the machine has 128 MB          */
#define M2K_KICK_BASE       0x07800000UL    /* the boot ROM loads the image here:
                                               the top 8 MB of fast RAM        */
#define M2K_PLMT_BASE       0xE6000000UL    /* the AE350's machine timer       */
#define M2K_PLMT_MTIME      (M2K_PLMT_BASE + 0x0)
#define M2K_PLMT_MTIMECMP   (M2K_PLMT_BASE + 0x8)   /* hart 0                  */
#define M2K_TIMEBASE_HZ     10000000UL      /* mtime_clk: 10 MHz                */
#define M2K_UART_BASE       0xEF010000UL    /* the Mirage 2000's UART          */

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

/* Polled console on the Mirage 2000's UART (kernel_console.c) */
void krnUartPutC(char c);
int  krnUartGetC(void);
void krnUartPutStr(const char *s);
void krnUartPutHex(uint32_t val);
void krnUartPutHex64(uint64_t val);
void krnUartPutHex8(unsigned char val);
void krnUartPutDec(uint32_t val);

/* Trap entry (riscv-native's traps.S) */
extern void __trap_entry(void);
struct ExceptionContext;

/* Timer tick (kernel_timer.c), from the PLMT */
extern volatile uint32_t __timer_ticks;
extern uint32_t __timebase_freq;
void krnTimerInit(uint32_t timebase_hz, uint32_t tick_hz);
void krnTimerTick(struct ExceptionContext *ctx);

/* Command line words (kernel_startup.c) */
int krnArgMatch(const char *args, const char *word);

/* Self-tests (kernel_tests.c); the verdict bits are the QEMU exit code */
#define FAIL_SCHED      1
#define FAIL_FPU        2
#define FAIL_PREEMPT    4
#define FAIL_EXEC       8
#define FAIL_DISABLE    16
#define FAIL_CACHE      32
int krnRunTests(const char *cmdline, unsigned int *fail);

/* One hart: the logical CPU number is always 0 */
static inline int GetCPUNumber(void)
{
    return (int)krnRVCPUNumber();
}

#endif /* KERNEL_INTERN_H_ */
