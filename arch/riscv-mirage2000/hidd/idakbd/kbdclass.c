/*
    Copyright (C) 1995-2026, The AROS Development Team. All rights reserved.
    Adapted for the Mirage 2000 (riscv-mirage2000, from arch/m68k-amiga/hidd/keyboard), 2026-12-12.

    Desc: The keyboard on Ida, the Mirage 2000's I/O chip. 100 times a second
          (the VBLANK interrupt: the kernel's tick) it takes the key events
          waiting in Ida's queue, turns their USB codes into the Amiga's raw key
          codes and hands them on. (Holding a key repeats it: input.device does
          that, as on the Amiga.)
*/

#define DEBUG 0
#include <aros/debug.h>

#include <proto/exec.h>
#include <proto/utility.h>
#include <proto/oop.h>
#include <oop/oop.h>
#include <exec/alerts.h>
#include <hidd/hidd.h>
#include <hidd/input.h>
#include <hidd/keyboard.h>
#include <hardware/intbits.h>
#include <devices/inputevent.h>
#include <devices/rawkeycodes.h>

#include <aros/symbolsets.h>

#include "kbd.h"

/*
 * USB key codes (HID usage IDs) to Amiga raw key codes: the table of the
 * Poseidon USB stack's boot keyboard class (rom/usb/classes/bootkeyboard,
 * by Chris Hodges). 0xff: no Amiga key.
 */
static const UBYTE usbkeymap[] =
{
    0xff, 0xff, 0xff, 0xff, 0x20, 0x35, 0x33, 0x22,  /* 0x00 */
    0x12, 0x23, 0x24, 0x25, 0x17, 0x26, 0x27, 0x28,  /* 0x08 */
    0x37, 0x36, 0x18, 0x19, 0x10, 0x13, 0x21, 0x14,  /* 0x10 */
    0x16, 0x34, 0x11, 0x32, 0x15, 0x31, 0x01, 0x02,  /* 0x18 */
    0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a,  /* 0x20 */
    0x44, 0x45, 0x41, 0x42, 0x40, 0x0b, 0x0c, 0x1a,  /* 0x28 */
    0x1b, 0x0d, 0x2b, 0x29, 0x2a, 0x00, 0x38, 0x39,  /* 0x30 */
    0x3a, 0x62, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55,  /* 0x38 */
    0x56, 0x57, 0x58, 0x59, 0xff, 0x5f, 0xff, 0xff,  /* 0x40 */
    0xff, 0xff, 0xff, 0xff, 0x46, 0xff, 0xff, 0x4e,  /* 0x48 */
    0x4f, 0x4d, 0x4c, 0xff, 0x5c, 0x5d, 0x4a, 0x5e,  /* 0x50 */
    0x43, 0x1d, 0x1e, 0x1f, 0x2d, 0x2e, 0x2f, 0x3d,  /* 0x58 */
    0x3e, 0x3f, 0x0f, 0x3c, 0x30, 0xff, 0xff, 0xff,  /* 0x60 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0x68 F13-F24 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0x70 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0x78 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0x80 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0x88 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0x90 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x44, 0xff,  /* 0x98 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0xa0 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0xa8 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0xb0 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0xb8 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0xc0 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0xc8 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0xd0 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0xd8 */
    0x63, 0x60, 0x64, 0x66, 0x63, 0x61, 0x65, 0x67,  /* 0xe0 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0xe8 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  /* 0xf0 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff   /* 0xf8 */
};

#define USB_CAPSLOCK    0x39
#define RAW_CAPSLOCK    0x62

static AROS_INTH1(keyboard_vblank, struct kbd_data *, kbddata)
{
    AROS_INTFUNC_INIT

    struct pHidd_Kbd_Event kEvt;
    ULONG ev;

    while ((ev = ida_read(IDA_KEY)) & IDA_EVENT)
    {
        UBYTE usb = ev & 0xFF, raw = usbkeymap[usb];
        BOOL down = (ev & IDA_DOWN) != 0;

        ida_write(IDA_KEY, 0);                  /* take it */
        if (raw == 0xff)
            continue;

        /* The Amiga's Caps Lock locks: its key is "down" while the light is on. A
           USB one goes down and up at each press, so each press toggles. */
        if (usb == USB_CAPSLOCK)
        {
            if (!down)
                continue;
            kbddata->capslock = !kbddata->capslock;
            down = kbddata->capslock;
        }

        kEvt.flags = 0;
        kEvt.code = raw | (down ? 0 : IECODE_UP_PREFIX);
        D(bug("[kbd:ida] USB 0x%02x %s: raw 0x%02x\n", usb, down ? "down" : "up", kEvt.code));
        kbddata->kbd_callback(kbddata->callbackdata, &kEvt);
    }
    return 0;

    AROS_INTFUNC_EXIT
}

OOP_Object *IdaKbd__Root__New(OOP_Class *cl, OOP_Object *o, struct pRoot_New *msg)
{
    struct TagItem kbd_tags[] =
    {
        {aHidd_Name,            (IPTR)"IdaKbd"                                  },
        {aHidd_HardwareName,    (IPTR)"Ida, the Mirage 2000's I/O chip: a keyboard" },
        {TAG_MORE,              (IPTR)msg->attrList                             }
    };
    struct pRoot_New new_msg =
    {
        .mID = msg->mID,
        .attrList = kbd_tags
    };
    struct TagItem *tag, *tstate;
    InputIrqCallBack_t callback = NULL;
    BOOL has_kbd_hidd = FALSE;
    struct Library *UtilityBase = TaggedOpenLibrary(TAGGEDOPEN_UTILITY);

    if (!UtilityBase)
        return NULL;

    ObtainSemaphoreShared(&XSD(cl)->sema);
    if (XSD(cl)->kbdhidd)
        has_kbd_hidd = TRUE;
    ReleaseSemaphore(&XSD(cl)->sema);

    if (has_kbd_hidd)       /* one keyboard */
    {
        CloseLibrary(UtilityBase);
        return NULL;
    }

    tstate = msg->attrList;
    while ((tag = NextTagItem(&tstate)))
    {
        ULONG idx;

        if (IS_HIDDINPUT_ATTR(tag->ti_Tag, idx) && idx == aoHidd_Input_IrqHandler)
            callback = (APTR)tag->ti_Data;
    }
    CloseLibrary(UtilityBase);

    if (NULL == callback)
        return NULL;

    o = (OOP_Object *)OOP_DoSuperMethod(cl, o, &new_msg.mID);
    if (o)
    {
        struct kbd_data *data = OOP_INST_DATA(cl, o);
        struct Interrupt *inter = &XSD(cl)->kbint;

        data->kbd_callback = callback;
        OOP_GetAttr(o, aHidd_Input_IrqHandlerData, (IPTR *)&data->callbackdata);
        data->capslock = FALSE;

        inter->is_Node.ln_Pri  = 0;
        inter->is_Node.ln_Type = NT_INTERRUPT;
        inter->is_Node.ln_Name = "Ida keyboard VBlank server";
        inter->is_Code         = (APTR)keyboard_vblank;
        inter->is_Data         = data;
        AddIntServer(INTB_VERTB, inter);

        ObtainSemaphore(&XSD(cl)->sema);
        XSD(cl)->kbdhidd = o;
        ReleaseSemaphore(&XSD(cl)->sema);
    }
    return o;
}

VOID IdaKbd__Root__Dispose(OOP_Class *cl, OOP_Object *o, OOP_Msg msg)
{
    ObtainSemaphore(&XSD(cl)->sema);
    if (XSD(cl)->kbdhidd == o)
    {
        RemIntServer(INTB_VERTB, &XSD(cl)->kbint);
        XSD(cl)->kbdhidd = NULL;
    }
    ReleaseSemaphore(&XSD(cl)->sema);

    OOP_DoSuperMethod(cl, o, msg);
}
