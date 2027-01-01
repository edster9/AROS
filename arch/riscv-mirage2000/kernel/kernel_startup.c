/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.
    Modified for the Mirage 2000 (riscv-mirage2000, from riscv-virt), 2026-12-12.

    Desc: Kernel startup for the mirage2000-riscv target.
    The Mirage 2000 changes: entered from the Mirage 2000's boot ROM (no device
    tree; a2 = the boot source), time from the AE350's PLMT (the A25 has no
    time CSR), the memory below the Kickstart image (fast RAM from 0 to the
    image at 0x0780_0000), the self-tests run by default (there's no command
    line), and the results reported on the UART (no test device to end a run).

    Entered from startup.S in M-mode on hart 0 with the hart id and the
    device tree address QEMU passed. Prints a banner, starts the CLINT
    tick, builds the memory header and brings exec up from the romtags
    in the image (kernel, exec, task, utility). Self-tests named on the
    command line (kernel_tests.c) then run and end the QEMU run through
    sifive_test with the verdict; otherwise the boot halts.

    Adapted from arch/riscv64-sbi/kernel/kernel_startup.c (the exec
    handover): no EFI, framebuffer, MMU, PLIC, ACPI, boot
    package or warm restart.
*/

#include <inttypes.h>

#include <exec/execbase.h>
#include <exec/memory.h>
#include <exec/resident.h>
#include <exec/tasks.h>
#include <utility/tagitem.h>
#include <aros/kernel.h>
#include <aros/riscv/cpucontext.h>
#include <asm/cpu.h>
#include <proto/exec.h>

#include "kernel_intern.h"
#include "kernel_romtags.h"

#define __KERNEL_NOLIBBASE__
#include <kernel_globals.h>
#include <proto/kernel.h>
#include "tlsf.h"

/* rom/kernel/kernel_memory.c provides no header for this */
void krnCreateMemHeader(CONST_STRPTR name, BYTE pri, APTR start, IPTR size,
                        ULONG flags);

unsigned long __boot_hartid;

/* riscv-native's RVI_ReadTime hook: the A25 has no time CSR, so the PLMT */
UQUAD krnReadTimeHook(void)
{
    return krnPLMTReadTime();
}
unsigned long __boot_source;

/* kernel.resource publishes the boot tags through KrnGetBootInfo() */
extern struct TagItem *BootMsg;

struct ExecBase *SysBase __attribute__((section(".data"))) = NULL;

/* Linker script symbols delimiting the kernel image */
extern char __text_start[];
extern char __kernel_end[];

/*
 * The command line when QEMU passes none (-append): exec's module init
 * log (DINITCODE, DINITRESIDENT) prints only with sysdebug= in
 * KRN_CmdLine (rom/exec/prepareexecbase.c).
 */
/*
 * Each Kickstart image links in its own command line (m2kCmdLine: a --defsym
 * in ../mmakefile.src picks one of these):
 *   tests:   the kernel self-tests (they run only in an image without DOS:
 *            InitCode returns there)
 *   shell:   econsole: with no boot device, DOS boots to a shell on ECON:
 *            (our UART)
 *   display: none: with no boot device, AROS shows its "no boot media"
 *            screen, on Iris
 */
const char m2kCmdLineTests[]   = "testsched testfpu testdisable testcache testpreempt";
const char m2kCmdLineShell[]   = "econsole";
const char m2kCmdLineDisplay[] = "";
const char m2kCmdLineProfile[] = "profile serialshell"; /* core-prof.elf: kernel_profile.c, and a shell on the serial port */
const char m2kCmdLineRemote[]  = "serialshell"; /* core-remote.elf: a second shell, on the serial port (rom/dos/boot.c) */
extern const char m2kCmdLine[];

#define BOOTTAG_MAX 12
static struct TagItem BootTags[BOOTTAG_MAX];

/* ---------------------------------------------------------------- */
/* The device tree: just /chosen bootargs, read in place             */

static uint32_t be32(const void *p)
{
    const uint8_t *b = p;

    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
           ((uint32_t)b[2] << 8) | b[3];
}

static int streq(const char *a, const char *b)
{
    while (*a && *a == *b)
    {
        a++;
        b++;
    }
    return *a == *b;
}

/* /chosen/bootargs, or NULL. A plain walk of the structure block. */
static const char *krnFDTBootArgs(const void *fdt)
{
    const uint8_t *base = fdt;
    const uint8_t *p, *strs;
    int depth = 0, inchosen = 0;

    if (!fdt || be32(base) != 0xd00dfeed)
        return NULL;

    p = base + be32(base + 8);          /* off_dt_struct  */
    strs = base + be32(base + 12);      /* off_dt_strings */

    for (;;)
    {
        uint32_t tok = be32(p);

        p += 4;
        switch (tok)
        {
        case 1:                         /* FDT_BEGIN_NODE */
        {
            const char *name = (const char *)p;
            int len = 0;

            while (name[len])
                len++;
            depth++;
            if (depth == 2)
                inchosen = streq(name, "chosen");
            p += (len + 4) & ~3;
            break;
        }
        case 2:                         /* FDT_END_NODE */
            if (depth == 2)
                inchosen = 0;
            depth--;
            break;
        case 3:                         /* FDT_PROP */
        {
            uint32_t len = be32(p);
            uint32_t nameoff = be32(p + 4);

            if (inchosen && streq((const char *)strs + nameoff, "bootargs") &&
                len > 1)
                return (const char *)(p + 8);
            p += 8 + ((len + 3) & ~3);
            break;
        }
        case 4:                         /* FDT_NOP */
            break;
        default:                        /* FDT_END or garbage */
            return NULL;
        }
    }
}

/* Size of the blob, to keep it out of the free pool */
static uint32_t krnFDTSize(const void *fdt)
{
    if (!fdt || be32(fdt) != 0xd00dfeed)
        return 0;
    return be32((const uint8_t *)fdt + 4);
}

/* ---------------------------------------------------------------- */

/* The 100 Hz tick */
static void m2kTimerTick(struct ExceptionContext *ctx)
{
    m2kPLICRescue();
    krnTimerTick(ctx);
}

static struct TagItem *krnPrepareBootTags(void *fdt, const char *cmdline)
{
    struct TagItem *tag = BootTags;

    tag->ti_Tag  = KRN_KernelBase;
    tag->ti_Data = (IPTR)__text_start;
    tag++;
    tag->ti_Tag  = KRN_KernelLowest;
    tag->ti_Data = (IPTR)__text_start;
    tag++;
    tag->ti_Tag  = KRN_KernelHighest;
    tag->ti_Data = (IPTR)__kernel_end;
    tag++;
    tag->ti_Tag  = KRN_MEMLower;
    tag->ti_Data = (IPTR)__kernel_end;
    tag++;
    tag->ti_Tag  = KRN_MEMUpper;
    tag->ti_Data = (IPTR)M2K_KICK_BASE;
    tag++;
    tag->ti_Tag  = KRN_FlattenedDeviceTree;
    tag->ti_Data = (IPTR)fdt;
    tag++;
    tag->ti_Tag  = KRN_BootLoader;
    tag->ti_Data = (IPTR)"Mirage 2000 boot ROM";
    tag++;
    tag->ti_Tag  = KRN_CmdLine;
    tag->ti_Data = (IPTR)cmdline;
    tag++;
    tag->ti_Tag  = TAG_DONE;
    tag->ti_Data = 0;

    return BootTags;
}

void __attribute__((noreturn)) kernel_cstart(unsigned long hartid, void *fdt,
                                             unsigned long source)
{
    const char *cmdline;
    struct TagItem *msg;
    unsigned int fail = 0;

    __boot_hartid = hartid;
    __boot_source = source;

    /* Before anything can read the time (krnRVIdleWait, the tick) */
    __riscv_arosintern.RVI_TimebaseFreq = M2K_TIMEBASE_HZ;
    __riscv_arosintern.RVI_TimerTick = m2kTimerTick;
    __riscv_arosintern.RVI_ReadTime = krnReadTimeHook;    /* no time CSR: the PLMT */

    cmdline = krnFDTBootArgs(fdt);
    if (!cmdline)
        cmdline = m2kCmdLine;

    krnUartPutStr("\nAROS/riscv mirage2000-riscv (the Mirage 2000: A25, M-mode, no MMU)\n");
    krnUartPutStr("booted:    from ");
    krnUartPutStr(source == 2 ? "the SD card" : source == 1 ? "the flash" : "?");
    krnUartPutStr(" by the Mirage 2000 boot ROM\n");
    krnUartPutStr("hart:      ");
    krnUartPutDec(hartid);
    krnUartPutStr("\nmisa:      ");
    krnUartPutHex(csr_read(misa));
    krnUartPutStr("\nRAM:       ");
    krnUartPutHex(M2K_RAM_BASE);
    krnUartPutStr(" - ");
    krnUartPutHex(M2K_RAM_BASE + M2K_RAM_SIZE - 1);
    krnUartPutStr("\nkernel:    ");
    krnUartPutHex((IPTR)__text_start);
    krnUartPutStr(" - ");
    krnUartPutHex((IPTR)__kernel_end);

    krnUartPutStr("\ncmdline:   ");
    krnUartPutStr(cmdline);
    krnUartPutStr("\n");

    if (streq(cmdline, m2kCmdLineProfile))
        __riscv_arosintern.RVI_TimerTick = m2kProfileTick;

    /* The 100 Hz tick, our chips' interrupts, and M-mode interrupt delivery */
    krnTimerInit(M2K_TIMEBASE_HZ, 100);
    __riscv_arosintern.RVI_ExternalIRQ = m2kExternalIRQ;
    m2kPLICInit();
    csr_set(RV_CSR_STATUS, RV_STATUS_IE);

    msg = krnPrepareBootTags(fdt, cmdline);
    BootMsg = msg;

    /*
     * Hand over to exec: one memory header in the RAM after the kernel
     * image (and below the device tree, which QEMU puts near the top),
     * scan the image for residents, create ExecBase and run the resident
     * init chain.
     */
    {
        struct MemHeader *mh, *chipmh;
        UWORD *ranges[3];
        /* Fast RAM below the Kickstart image (the first 4 KB kept out of the
           pool, so a NULL pointer can never be an allocation) */
        IPTR memlow  = M2K_RAM_BASE + 0x1000;
        IPTR memhigh = M2K_KICK_BASE;
        IPTR dtb = (IPTR)fdt;

        if (krnFDTSize(fdt) && dtb >= memlow && dtb < memhigh)
            memhigh = dtb & ~(IPTR)4095;

        /*
         * Chip RAM: the memory the custom chips can see, the Amiga's meaning
         * of MEMF_CHIP. On the Mirage 2000 that is the SDRAM module behind
         * Mira, 32 MB at 0xE800_0000: screens, and what the blitter, copper
         * and sound will work on. The CPU reaches it through its AHB port,
         * more slowly than its own fast RAM, so it has a lower priority:
         * ordinary allocations use fast RAM first. (Days 3 and 4: 8 MB of
         * fast RAM stood in, as chip RAM was then 512 KB of block RAM.)
         */
        chipmh = (struct MemHeader *)M2K_CHIP_BASE;
        krnCreateMemHeader("Chip Memory", -10, (APTR)M2K_CHIP_BASE, M2K_CHIP_SIZE,
                           MEMF_CHIP | MEMF_PUBLIC | MEMF_KICK | MEMF_LOCAL);
        {
            struct MemHeader *tmh = krnConvertMemHeaderToTLSF(chipmh);
            if (tmh)
                chipmh = tmh;
        }

        mh = (struct MemHeader *)memlow;
        krnCreateMemHeader("System Memory", 0, (APTR)memlow, memhigh - memlow,
                           MEMF_FAST | MEMF_PUBLIC | MEMF_KICK | MEMF_LOCAL |
                           MEMF_31BIT);
        {
            struct MemHeader *tmh = krnConvertMemHeaderToTLSF(mh);
            if (tmh)
                mh = tmh;
        }

        ranges[0] = (UWORD *)__text_start;
        ranges[1] = (UWORD *)__kernel_end;
        ranges[2] = (UWORD *)-1;

        krnUartPutStr("exec:      preparing ExecBase (memory ");
        krnUartPutHex(memlow);
        krnUartPutStr(" - ");
        krnUartPutHex(memhigh);
        krnUartPutStr(")\n");

        if (!krnPrepareExecBase(ranges, mh, msg))
        {
            krnUartPutStr("[boot] FAIL: krnPrepareExecBase failed\n");
            krnBoardExit(FAIL_EXEC);
        }

        Enqueue(&SysBase->MemList, &chipmh->mh_Node);

        /* The tick is exec's VBLANK: timer.device counts it */
        SysBase->VBlankFrequency = 100;

        krnUartPutStr("exec:      SysBase @ ");
        krnUartPutHex((IPTR)SysBase);
        krnUartPutStr("\n[boot] InitCode(RTF_SINGLETASK)\n");
        InitCode(RTF_SINGLETASK, 0);

        krnUartPutStr("[boot] InitCode(RTF_COLDSTART)\n");
        InitCode(RTF_COLDSTART, 0);

        /* Nothing (like dos.library) takes over the machine, so
           InitCode returns. (With DOS in the image it never does.) */
        krnExecSmokeTest(&fail);

        /* Self-tests named on the command line (kernel_tests.c): the
           QEMU run then ends through sifive_test with the verdict */
        if (krnRunTests(cmdline, &fail))
        {
            krnUartPutStr(fail ? "[mirage2000] FAIL, code " : "[mirage2000] PASS\n");
            if (fail)
            {
                krnUartPutDec(fail);
                krnUartPutStr("\n");
            }
            krnBoardExit(fail);
        }
    }

    krnUartPutStr("[mirage2000] early startup complete - halting\n");
    for (;;)
        asm volatile("wfi");
}
