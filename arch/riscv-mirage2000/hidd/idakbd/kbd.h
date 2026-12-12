#ifndef HIDD_KBD_H
#define HIDD_KBD_H

/*
    Copyright (C) 1995-2026, The AROS Development Team. All rights reserved.
    Adapted for the Mirage 2000 (riscv-mirage2000, from arch/m68k-amiga/hidd/keyboard), 2026-12-12.

    Desc: Include for the keyboard on Ida, the Mirage 2000's I/O chip.
    Lang: English.
*/

#include <exec/libraries.h>
#include <exec/semaphores.h>
#include <exec/interrupts.h>
#include <oop/oop.h>
#include <dos/bptr.h>
#include <hidd/input.h>
#include <hidd/keyboard.h>

/*
 * Ida (the Mirage 2000 project's rtl/ida/ida.v): a queue of key events, each a
 * USB key code, pressed or released. Reading KEY changes nothing; writing it
 * takes the event at the front.
 */
#define IDA_BASE        0xEF050000UL
#define IDA_KEY         0x00    /* bit 31 EVENT, bit 8 DOWN, bits 7:0 the USB code */
#define IDA_EVENT       (1UL << 31)
#define IDA_DOWN        (1UL << 8)

static inline ULONG ida_read(ULONG reg)
{
    return *(volatile ULONG *)(IDA_BASE + reg);
}

static inline void ida_write(ULONG reg, ULONG value)
{
    *(volatile ULONG *)(IDA_BASE + reg) = value;
}

#define CLID_Hidd_IdaKbd    "hidd.kbd.ida"

struct kbd_staticdata
{
    struct SignalSemaphore  sema;       /* protecting this whole struct */
    struct Interrupt        kbint;      /* the VBLANK server that reads Ida */
    OOP_Class               *kbdclass;
    OOP_Object              *kbdhidd;
    OOP_AttrBase            hiddAB;
    OOP_AttrBase            hiddInputAB;
    OOP_MethodID            hiddKbdBase;
    BPTR                    cs_SegList;
    struct Library          *cs_OOPBase;
};

struct kbdbase
{
    struct Library library;
    struct kbd_staticdata ksd;
};

struct kbd_data
{
    InputIrqCallBack_t  kbd_callback;
    APTR                callbackdata;
    BOOL                capslock;       /* the Caps Lock light: on or off */
};

#define XSD(cl)         (&((struct kbdbase *)cl->UserData)->ksd)

#undef HiddAttrBase
#define HiddAttrBase    (XSD(cl)->hiddAB)
#undef HiddInputAB
#define HiddInputAB     (XSD(cl)->hiddInputAB)
#undef HiddKbdBase
#define HiddKbdBase     (XSD(cl)->hiddKbdBase)

#define OOPBase         (XSD(cl)->cs_OOPBase)

#endif /* HIDD_KBD_H */
