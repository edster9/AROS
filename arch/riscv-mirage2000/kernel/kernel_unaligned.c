/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Unaligned loads and stores in chip RAM, for the Mirage 2000.

    The A25 does unaligned accesses by itself in the DDR3, but never in the
    window our chips sit in (0xE8000000 and up): there it traps, whatever its
    switch for this (mmisc_ctl, bit 6) says; measured on the board. AROS and
    its programs do them all the time in a bitmap (text drawn four pixels at
    once, wherever a letter starts), so for chip RAM the trap handler does the
    access itself, in aligned pieces, and the program goes on. Anywhere else
    the trap goes on to riscv-native's handler: a crash, as before.

    A refused floating-point instruction is reported with fcsr: with an
    invalid rounding mode there (frm 5 to 7), a perfectly good instruction
    is "illegal".
*/

#define __KERNEL_NOLIBBASE__

#include <inttypes.h>
#include <exec/types.h>
#include <exec/execbase.h>
#include <proto/exec.h>
#include <aros/riscv/cpucontext.h>
#include <asm/cpu.h>

#include "kernel_intern.h"
#include "kernel_cpu.h"

#include <kernel_base.h>
#include <kernel_debug.h>
#include <kernel_globals.h>

#define CAUSE_ILLEGAL           2
#define CAUSE_LOAD_MISALIGNED   4
#define CAUSE_STORE_MISALIGNED  6

void krnTrapHandler(struct ExceptionContext *ctx, unsigned long cause,
                    unsigned long tval);

/* ---- The registers of the interrupted program ---------------------------- */

/* Integer register r in the context (which leaves out x0, gp and tp: a
   program never loads into those). NULL: not there. */
static IPTR *xreg(struct ExceptionContext *ctx, unsigned int r)
{
    if (r == 0 || r == 3 || r == 4)
        return NULL;
    return &ctx->x[r < 3 ? r - 1 : r - 3];
}

/* The floating-point registers still hold the program's values: the kernel
   uses none. Moved through memory, 8 bytes at a time. */
#define FREGS(X) \
    X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15) \
    X(16) X(17) X(18) X(19) X(20) X(21) X(22) X(23) X(24) X(25) X(26) X(27) X(28) X(29) X(30) X(31)

static void freg_get(unsigned int r, UQUAD *v)
{
    switch (r)
    {
#define X(n) case n: asm volatile("fsd f" #n ", 0(%0)" :: "r"(v) : "memory"); break;
    FREGS(X)
#undef X
    }
}

static void freg_set(unsigned int r, const UQUAD *v)
{
    switch (r)
    {
#define X(n) case n: asm volatile("fld f" #n ", 0(%0)" :: "r"(v) : "memory"); break;
    FREGS(X)
#undef X
    }
}

/* ---- Memory, in aligned pieces ------------------------------------------- */

/* A byte at a time where it must be, two where it can be: chip RAM is far
   away, every access counts. Little-endian. */
static void chip_write(IPTR a, const UBYTE *p, int size)
{
    while (size)
    {
        if (!(a & 1) && size >= 2)
        {
            *(volatile UWORD *)a = p[0] | (p[1] << 8);
            a += 2; p += 2; size -= 2;
        }
        else
        {
            *(volatile UBYTE *)a = p[0];
            a++; p++; size--;
        }
    }
}

static void chip_read(IPTR a, UBYTE *p, int size)
{
    /* Whole words: two reads give any four bytes */
    ULONG w = 0;
    IPTR have = ~(IPTR)0;

    while (size--)
    {
        if ((a & ~(IPTR)3) != have)
        {
            have = a & ~(IPTR)3;
            w = *(volatile ULONG *)have;
        }
        *p++ = w >> (8 * (a++ & 3));
    }
}

/* ---- The instruction ----------------------------------------------------- */

struct access
{
    unsigned int reg;       /* the register loaded or stored */
    UBYTE size;             /* bytes */
    BOOL store, fp, sign;
};

/* What the load or store at pc does. Its length in bytes; 0: not one of ours. */
static int decode(IPTR pc, struct access *ac)
{
    ULONG in = *(UWORD *)pc;
    unsigned int f3;

    ac->sign = FALSE;
    if ((in & 3) == 3)
    {
        in |= (ULONG)*(UWORD *)(pc + 2) << 16;
        f3 = (in >> 12) & 7;
        switch (in & 0x7f)
        {
        case 0x03:                              /* lh, lw, lhu */
            if (f3 != 1 && f3 != 2 && f3 != 5)
                return 0;
            ac->store = FALSE; ac->fp = FALSE; ac->sign = (f3 == 1);
            break;
        case 0x07:                              /* flw, fld */
            if (f3 != 2 && f3 != 3)
                return 0;
            ac->store = FALSE; ac->fp = TRUE;
            break;
        case 0x23:                              /* sh, sw */
            if (f3 != 1 && f3 != 2)
                return 0;
            ac->store = TRUE; ac->fp = FALSE;
            break;
        case 0x27:                              /* fsw, fsd */
            if (f3 != 2 && f3 != 3)
                return 0;
            ac->store = TRUE; ac->fp = TRUE;
            break;
        default:                                /* (an atomic: no) */
            return 0;
        }
        ac->size = 1 << (f3 & 3);
        ac->reg = ac->store ? (in >> 20) & 31 : (in >> 7) & 31;
        return 4;
    }

    /* The two-byte forms: the same eight kinds with a pointer (quadrant 0)
       and relative to sp (quadrant 2): fld, lw, flw, -, fsd, sw, fsw */
    f3 = (in >> 13) & 7;
    if ((in & 3) == 1 || (f3 & 3) == 0)
        return 0;
    ac->store = (f3 & 4) != 0;
    ac->fp = (f3 & 3) != 2;
    ac->size = (f3 & 3) == 1 ? 8 : 4;
    if ((in & 3) == 0)
        ac->reg = 8 + ((in >> 2) & 7);
    else
        ac->reg = ac->store ? (in >> 2) & 31 : (in >> 7) & 31;
    return 2;
}

static BOOL chip_unaligned(struct ExceptionContext *ctx, IPTR addr)
{
    struct access ac;
    union { UQUAD q; ULONG l; UWORD w; WORD sw; UBYTE b[8]; } v;
    IPTR *x;
    int len;

    /* (tval is the access's own address, its first byte) */
    if (addr < M2K_CHIP_BASE || addr > M2K_CHIP_BASE + M2K_CHIP_SIZE - 8)
        return FALSE;
    len = decode(ctx->pc, &ac);
    if (!len)
        return FALSE;

    v.q = 0;
    if (ac.store)
    {
        if (ac.fp)
            freg_get(ac.reg, &v.q);             /* (fsw: the low half) */
        else if ((x = xreg(ctx, ac.reg)))
            v.l = *x;
        else if (ac.reg)
            return FALSE;                       /* (gp, tp: not in the context) */
        chip_write(addr, v.b, ac.size);
    }
    else
    {
        x = ac.fp ? NULL : xreg(ctx, ac.reg);
        if (!ac.fp && !x)
            return FALSE;
        chip_read(addr, v.b, ac.size);
        if (ac.fp)
        {
            if (ac.size == 4)
                v.q |= 0xffffffff00000000ULL;   /* a single in a double's register */
            freg_set(ac.reg, &v.q);
            ctx->sr |= RV_STATUS_FS_DIRTY;      /* the task's registers changed */
        }
        else
            *x = ac.size == 4 ? v.l : ac.sign ? (IPTR)(LONG)v.sw : v.w;
    }
    ctx->pc += len;
    return TRUE;
}

void krnPlatformTrapHandler(struct ExceptionContext *ctx, unsigned long cause,
                            unsigned long tval)
{
    if ((cause == CAUSE_LOAD_MISALIGNED || cause == CAUSE_STORE_MISALIGNED) &&
        chip_unaligned(ctx, tval))
    {
        KRN_TRAPDEPTH++;                        /* (traps.S counts it down on the way out) */
        return;
    }
    if (cause == CAUSE_ILLEGAL && (ctx->sr & RV_STATUS_FS))
        bug("[trap] fcsr=%08lx mstatus=%08lx\n", (unsigned long)csr_read(fcsr), (unsigned long)ctx->sr);

    krnTrapHandler(ctx, cause, tval);
}
