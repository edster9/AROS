#ifndef _MOUSE_H
#define _MOUSE_H

/*
    Copyright (C) 1995-2026, The AROS Development Team. All rights reserved.
    Adapted for the Mirage 2000 (riscv-mirage2000, from arch/m68k-amiga/hidd/mouse), 2026-12-12.

    Desc: Include for the mouse on Ida, the Mirage 2000's I/O chip.
    Lang: English.
*/

#include <exec/libraries.h>
#include <exec/semaphores.h>
#include <exec/interrupts.h>
#include <oop/oop.h>
#include <dos/bptr.h>
#include <hidd/mouse.h>

/*
 * Ida (the Mirage 2000 project's rtl/ida/ida.v): the mouse as two counters,
 * the sums of every move (16 bits, wrapping), like the Amiga's JOY0DAT, and
 * the buttons held now.
 */
#define IDA_BASE        0xEF050000UL
#define IDA_MOUSEX      0x10
#define IDA_MOUSEY      0x14
#define IDA_BUTTONS     0x18    /* bit 0 left, 1 right, 2 middle */
#define IDA_TABLET      0x1C    /* bit 31 VALID, bits 26:16 y, 11:0 x: a tablet's place on the 1080p picture */
#define IDA_TABLET_VALID (1UL << 31)
#define IDA_WHEEL       0x28    /* bits 15:0: the sum of the wheel's steps, + away from the user */

/* Iris's SCALE register: how many times the shown screen's pixels are repeated
   (bits 3:0 across, 19:16 down), to turn a place on the picture into a pixel of
   the screen. */
#define IRIS_SCALE_REG  0xEF040014UL

static inline ULONG ida_read(ULONG reg)
{
    return *(volatile ULONG *)(IDA_BASE + reg);
}

/* defines for buttonstate (Ida's order) */
#define LEFT_BUTTON     1
#define RIGHT_BUTTON    2
#define MIDDLE_BUTTON   4

#define CLID_Hidd_IdaMouse "hidd.mouse.ida"

struct mouse_staticdata
{
    struct SignalSemaphore  sema;       /* protecting this whole struct */
    struct Interrupt        mouseint;   /* the VBLANK server that reads Ida */
    OOP_Class               *mouseclass;
    OOP_Object              *mousehidd;
    OOP_AttrBase            hiddAB;
    OOP_AttrBase            hiddInputAB;
    OOP_AttrBase            hiddMouseAB;
    OOP_MethodID            hiddMouseBase;
    struct Library          *cs_SysBase;
    struct Library          *cs_OOPBase;
    BPTR                    cs_SegList;
};

struct mousebase
{
    struct Library library;
    struct mouse_staticdata msd;
};

/* Object data */
struct mouse_data
{
    VOID (*mouse_callback)(APTR, struct pHidd_Mouse_ExtEvent *);
    APTR callbackdata;
    struct pHidd_Mouse_ExtEvent event;
    UWORD buttons;
    UWORD lastx, lasty;                 /* Ida's counters at the last look */
    UWORD lastwheel;                    /* the wheel's steps passed on so far */
    ULONG lasttablet;                   /* Ida's TABLET at the last look */
};

#define MSD(cl)         (&((struct mousebase *)cl->UserData)->msd)

#undef HiddAttrBase
#define HiddAttrBase    (MSD(cl)->hiddAB)
#undef HiddInputAB
#define HiddInputAB     (MSD(cl)->hiddInputAB)
#undef HiddMouseAB
#define HiddMouseAB     (MSD(cl)->hiddMouseAB)
#undef HiddMouseBase
#define HiddMouseBase   (MSD(cl)->hiddMouseBase)

#define OOPBase         (MSD(cl)->cs_OOPBase)

#endif /* _MOUSE_H */
