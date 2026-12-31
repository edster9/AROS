/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Where the CPU's time goes: a sampling profiler (core-prof.elf only).

    The timer interrupt comes 1000 times a second instead of 100, and each time
    notes where the CPU was (pc and ra) and in which task. After at least 1.5
    busy seconds followed by a quiet one, everything noted goes out on the
    serial port and it starts again: do something slow for a while, let go, and
    the report comes by itself (the machine stands still while it is sent).
    The Mirage 2000's sw/tools/profile.py turns it into function names.
*/

#include <inttypes.h>
#include <exec/execbase.h>
#include <exec/tasks.h>
#include <proto/exec.h>
#include <asm/cpu.h>

#define __KERNEL_NOLIBBASE__
#include <kernel_base.h>
#include <kernel_globals.h>

#include "kernel_intern.h"

void krnTimerTick(struct ExceptionContext *ctx);

#define PROF_HZ     1000
#define SLOTS       8192            /* a power of two */
#define TASKS       32
#define WINDOW      1024            /* samples: about a second */
#define ENOUGH      1500

struct slot { uint32_t pc, ra, n; };

static struct slot slots[SLOTS];
/* (the name is copied: by the time of the report the task may be gone, and its name with it) */
static struct { struct Task *t; uint32_t n; char name[24]; } tasks[TASKS];
static uint32_t used, lost, busy, idle, win, winbusy, lastcyc, lastins;
static uint64_t cycles, instrs, lastidle, lasttime;

static void reset(void)
{
    uint32_t i;

    for (i = 0; i < SLOTS; i++)
        slots[i].n = 0;
    for (i = 0; i < TASKS; i++)
        tasks[i].n = 0;
    used = lost = busy = idle = 0;
    cycles = instrs = 0;
}

static void num(const char *name, uint32_t v)
{
    krnUartPutStr(name);
    krnUartPutDec(v);
}

/* Without the leading zeros: every byte takes 87 us */
static void hex(uint32_t v)
{
    int s = 28;

    while (s && !(v >> s))
        s -= 4;
    for (; s >= 0; s -= 4)
        krnUartPutC("0123456789abcdef"[v >> s & 15]);
}

static void dump(void)
{
    uint32_t i;

    num("\n[prof] begin busy=", busy);
    num(" idle=", idle);
    num(" lost=", lost);
    num(" kcycles=", (uint32_t)(cycles >> 10));
    num(" kinstrs=", (uint32_t)(instrs >> 10));
    krnUartPutStr("\n");
    for (i = 0; i < TASKS && tasks[i].n; i++)
    {
        num("[prof] task ", tasks[i].n);
        krnUartPutStr(" ");
        krnUartPutStr(tasks[i].name);
        krnUartPutStr("\n");
    }
    for (i = 0; i < SLOTS; i++)
    {
        /* (a long list: without the places seen once) */
        if (slots[i].n <= (used > 1500 ? 1 : 0))
            continue;
        krnUartPutStr("@");
        hex(slots[i].pc);
        krnUartPutStr(" ");
        hex(slots[i].ra);
        num(" ", slots[i].n);
        krnUartPutStr("\n");
    }
    krnUartPutStr("[prof] end\n");
}

static void note(uint32_t pc, uint32_t ra)
{
    uint32_t h = ((pc >> 3) * 2654435761u ^ (ra >> 1) * 40503u) >> 7 & (SLOTS - 1);

    while (slots[h].n && (slots[h].pc != pc || slots[h].ra != ra))
        h = (h + 1) & (SLOTS - 1);
    if (!slots[h].n)
    {
        if (used >= SLOTS * 3 / 4)
        {
            lost++;
            return;
        }
        used++;
        slots[h].pc = pc;
        slots[h].ra = ra;
    }
    slots[h].n++;
}

void m2kProfileTick(struct ExceptionContext *ctx)
{
    volatile uint32_t *cmp = (volatile uint32_t *)MMODE_MTIMECMP;
    uint64_t now = krnReadTime(), slept = __riscv_cpu_idletime[0], next;
    uint32_t cyc = csr_read(mcycle), ins = csr_read(minstret), i;

    if (now - lasttime < 2 * (slept - lastidle))
        idle++;                             /* asleep for most of it */
    else if (SysBase)
    {
        struct Task *t = SysBase->ThisTask;

        busy++;
        winbusy++;
        cycles += (uint32_t)(cyc - lastcyc);
        instrs += (uint32_t)(ins - lastins);
        note((uint32_t)ctx->pc & ~15u, (uint32_t)ctx->x[0]);
        for (i = 0; i < TASKS - 1 && tasks[i].n && tasks[i].t != t; i++)
            ;
        tasks[i].t = t;
        if (!tasks[i].n++)
        {
            const char *name = t && t->tc_Node.ln_Name ? t->tc_Node.ln_Name : "?";
            uint32_t c;

            for (c = 0; c < sizeof(tasks[i].name) - 1 && name[c]; c++)
                tasks[i].name[c] = name[c];
            tasks[i].name[c] = 0;
        }
    }

    if (++win == WINDOW)
    {
        if (winbusy < WINDOW / 10)
        {
            if (busy >= ENOUGH)
                dump();
            reset();
        }
        win = winbusy = 0;
    }

    /* The system's own tick, when it is due; then the next sample. (An odd
       interval, so that samples do not walk in step with the 100 Hz tick.) */
    m2kPLICRescue();
    krnTimerTick(ctx);
    now = krnReadTime();
    next = now + M2K_TIMEBASE_HZ / (PROF_HZ + 13);
    cmp[0] = 0xffffffff;
    cmp[1] = (uint32_t)(next >> 32);
    cmp[0] = (uint32_t)next;

    lasttime = now;
    lastidle = __riscv_cpu_idletime[0];
    lastcyc = csr_read(mcycle);
    lastins = csr_read(minstret);
}
