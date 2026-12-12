/*
    Copyright (C) 1995-2026, The AROS Development Team. All rights reserved.
    Adapted for the Mirage 2000 (riscv-mirage2000, from arch/m68k-amiga/hidd/mouse), 2026-12-12.
*/

#define DEBUG 0
#include <aros/debug.h>

#include <aros/symbolsets.h>
#include <proto/oop.h>

#include <hidd/hidd.h>
#include <hidd/input.h>
#include <hidd/mouse.h>

#include "mouse.h"

#undef MSD
#define MSD(cl)         msd

static int IdaMouse_Init(struct mousebase *LIBBASE)
{
    struct mouse_staticdata *msd = &LIBBASE->msd;
    struct OOP_ABDescr attrbases[] =
    {
        { IID_Hidd, &HiddAttrBase },
        { IID_Hidd_Input, &HiddInputAB },
        { IID_Hidd_Mouse, &HiddMouseAB },
        { NULL          , NULL              }
    };
    OOP_Object *ms;
    OOP_Object *drv = NULL;

    EnterFunc(bug("IdaMouse_Init\n"));

    InitSemaphore(&msd->sema);

    ms = OOP_NewObject(NULL, CLID_Hidd_Mouse, NULL);
    if (ms) {
        if (OOP_ObtainAttrBases(attrbases)) {
            OOP_MethodID HiddInputBase = OOP_GetMethodID(IID_Hidd_Input, 0);
            drv = HIDD_Input_AddHardwareDriver(ms, LIBBASE->msd.mouseclass, NULL);
        }
        OOP_DisposeObject(ms);
    }

    if (!drv)
        return FALSE;

    LIBBASE->library.lib_OpenCnt = 1;

    ReturnInt("IdaMouse_Init", int, TRUE);
}

static int IdaMouse_Expunge(struct mousebase *LIBBASE)
{
    struct mouse_staticdata *msd = &LIBBASE->msd;
    struct OOP_ABDescr attrbases[] =
    {
        { IID_Hidd, &HiddAttrBase },
        { IID_Hidd_Input, &HiddInputAB },
        { IID_Hidd_Mouse, &HiddMouseAB },
        { NULL          , NULL              }
    };

    EnterFunc(bug("IdaMouse_Expunge\n"));

    OOP_ReleaseAttrBases(attrbases);

    ReturnInt("IdaMouse_Expunge", int, TRUE);
}

ADD2INITLIB( IdaMouse_Init, 0)
ADD2EXPUNGELIB(IdaMouse_Expunge, 0)
