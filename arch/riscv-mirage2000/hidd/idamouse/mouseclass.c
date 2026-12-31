/*
    Copyright (C) 1995-2026, The AROS Development Team. All rights reserved.
    Adapted for the Mirage 2000 (riscv-mirage2000, from arch/m68k-amiga/hidd/mouse), 2026-12-12.

    Desc: The mouse on Ida, the Mirage 2000's I/O chip. 100 times a second (the
          VBLANK interrupt: the kernel's tick) it reads Ida's two counters and
          its buttons, as the Amiga's driver reads JOY0DAT: the difference since
          the last look is the move, so none is lost however late the look.
          The wheel is a third counter: its steps go on as wheel events.
          A tablet (absolute: a place on the picture) is read too: its place,
          in the shown screen's pixels, is an absolute event (no
          vHidd_Mouse_Relative flag), so the pointer goes exactly there.
*/

#define DEBUG 0
#include <aros/debug.h>

#include <proto/exec.h>
#include <proto/utility.h>
#include <proto/oop.h>
#include <oop/oop.h>

#include <exec/alerts.h>
#include <exec/memory.h>
#include <hidd/hidd.h>
#include <hidd/input.h>
#include <hidd/mouse.h>
#include <hardware/intbits.h>
#include <devices/inputevent.h>

#include <aros/symbolsets.h>

#include "mouse.h"

static AROS_INTH1(mouse_vblank, struct mouse_data *, mousedata)
{
    AROS_INTFUNC_INIT

    struct pHidd_Mouse_ExtEvent *e = &mousedata->event;
    UWORD x = ida_read(IDA_MOUSEX), y = ida_read(IDA_MOUSEY);
    UWORD buttons = ida_read(IDA_BUTTONS) & 7;
    ULONG tablet = ida_read(IDA_TABLET);
    WORD turned = (WORD)((UWORD)ida_read(IDA_WHEEL) - mousedata->lastwheel);
    int steps;

    /* A mouse: its moves since the last look */
    e->x = (WORD)(x - mousedata->lastx);
    e->y = (WORD)(y - mousedata->lasty);
    mousedata->lastx = x;
    mousedata->lasty = y;
    if (e->x || e->y)
    {
        e->button = vHidd_Mouse_NoButton;
        e->type = vHidd_Mouse_Motion;
        e->flags = vHidd_Mouse_Relative;
        mousedata->mouse_callback(mousedata->callbackdata, e);
    }

    /* A tablet: where it points, in the shown screen's pixels */
    if ((tablet & IDA_TABLET_VALID) && tablet != mousedata->lasttablet)
    {
        ULONG scale = *(volatile ULONG *)IRIS_SCALE_REG;
        ULONG sx = scale & 0xF, sy = (scale >> 16) & 0xF;

        if (sx == 0) sx = 1;
        if (sy == 0) sy = 1;
        mousedata->lasttablet = tablet;
        e->x = (WORD)((tablet & 0xFFF) / sx);
        e->y = (WORD)(((tablet >> 16) & 0x7FF) / sy);
        e->button = vHidd_Mouse_NoButton;
        e->type = vHidd_Mouse_Motion;
        e->flags = 0;                           /* absolute */
        mousedata->mouse_callback(mousedata->callbackdata, e);
    }

    /* The wheel: an event a step (up: y < 0). A few at a time, the rest at the
       next look: the gameport's queue is short. */
    for (steps = 0; turned && steps < 8; steps++)
    {
        WORD up = (turned > 0) ? 1 : -1;

        e->x = 0;
        e->y = -up;
        e->button = vHidd_Mouse_NoButton;
        e->type = vHidd_Mouse_WheelMotion;
        e->flags = vHidd_Mouse_Relative;
        mousedata->mouse_callback(mousedata->callbackdata, e);
        mousedata->lastwheel += up;
        turned -= up;
    }

    if (buttons != mousedata->buttons)
    {
        int i;

        e->x = e->y = 0;
        e->flags = vHidd_Mouse_Relative;
        for (i = 0; i < 3; i++)
        {
            if ((buttons & (1 << i)) != (mousedata->buttons & (1 << i)))
            {
                e->button = vHidd_Mouse_Button1 + i;
                e->type = (buttons & (1 << i)) ? vHidd_Mouse_Press : vHidd_Mouse_Release;
                mousedata->mouse_callback(mousedata->callbackdata, e);
            }
        }
        mousedata->buttons = buttons;
    }

    return 0;

    AROS_INTFUNC_EXIT
}

/***** Mouse::New()  ***************************************/
OOP_Object *IdaMouse__Root__New(OOP_Class *cl, OOP_Object *o, struct pRoot_New *msg)
{
    struct TagItem mouse_tags[] =
    {
        {aHidd_Name        , (IPTR)"IdaMouse"                                },
        {aHidd_HardwareName, (IPTR)"Ida, the Mirage 2000's I/O chip: a mouse"},
        {TAG_MORE          , (IPTR)msg->attrList                             }
    };
    struct pRoot_New new_msg =
    {
        .mID = msg->mID,
        .attrList = mouse_tags
    };
    BOOL has_mouse_hidd = FALSE;
    struct Library *UtilityBase = TaggedOpenLibrary(TAGGEDOPEN_UTILITY);

    if (!UtilityBase)
        return NULL;

    ObtainSemaphoreShared(&MSD(cl)->sema);
    if (MSD(cl)->mousehidd)
        has_mouse_hidd = TRUE;
    ReleaseSemaphore(&MSD(cl)->sema);

    if (has_mouse_hidd)     /* one mouse */
    {
        CloseLibrary(UtilityBase);
        return NULL;
    }

    o = (OOP_Object *)OOP_DoSuperMethod(cl, o, &new_msg.mID);
    if (o)
    {
        struct mouse_data *data = OOP_INST_DATA(cl, o);
        struct TagItem *tag, *tstate = msg->attrList;
        struct Interrupt *inter = &MSD(cl)->mouseint;

        while ((tag = NextTagItem(&tstate)))
        {
            ULONG idx;

            if (IS_HIDDINPUT_ATTR(tag->ti_Tag, idx) && idx == aoHidd_Input_IrqHandler)
                data->mouse_callback = (APTR)tag->ti_Data;
        }
        OOP_GetAttr(o, aHidd_Input_IrqHandlerData, (IPTR *)&data->callbackdata);

        /* Start from where Ida's counters are now */
        data->lastx = ida_read(IDA_MOUSEX);
        data->lasty = ida_read(IDA_MOUSEY);
        data->lastwheel = ida_read(IDA_WHEEL);
        data->buttons = ida_read(IDA_BUTTONS) & 7;
        data->lasttablet = ida_read(IDA_TABLET);

        inter->is_Code         = (APTR)mouse_vblank;
        inter->is_Data         = data;
        inter->is_Node.ln_Name = "Ida mouse VBlank server";
        inter->is_Node.ln_Pri  = 10;
        inter->is_Node.ln_Type = NT_INTERRUPT;
        AddIntServer(INTB_VERTB, inter);

        ObtainSemaphore(&MSD(cl)->sema);
        MSD(cl)->mousehidd = o;
        ReleaseSemaphore(&MSD(cl)->sema);
    }

    CloseLibrary(UtilityBase);
    return o;
}

VOID IdaMouse__Root__Dispose(OOP_Class *cl, OOP_Object *o, OOP_Msg msg)
{
    ObtainSemaphore(&MSD(cl)->sema);
    if (MSD(cl)->mousehidd == o)
    {
        RemIntServer(INTB_VERTB, &MSD(cl)->mouseint);
        MSD(cl)->mousehidd = NULL;
    }
    ReleaseSemaphore(&MSD(cl)->sema);

    OOP_DoSuperMethod(cl, o, msg);
}

/***** Mouse::Get()  ***************************************/
VOID IdaMouse__Root__Get(OOP_Class *cl, OOP_Object *o, struct pRoot_Get *msg)
{
    ULONG idx;

    if (IS_HIDDMOUSE_ATTR(msg->attrID, idx))
    {
        switch (idx)
        {
        case aoHidd_Mouse_State:
            return;

        case aoHidd_Mouse_Extended:
            /* Extended events: each says whether it's relative (a mouse) or
               absolute (a tablet) */
            *msg->storage = TRUE;
            return;
        }
    }
    OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
}
