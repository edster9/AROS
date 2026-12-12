/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Iris, the Mirage 2000's display chip: driver start-up. Prepares the
          chip RAM allocator and adds the driver to graphics.library.
*/

#define DEBUG 0
#include <aros/debug.h>

#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/oop.h>
#include <exec/memory.h>
#include <graphics/driver.h>
#include <graphics/gfxbase.h>
#include <hidd/gfx.h>
#include <oop/oop.h>
#include <aros/symbolsets.h>

#include "irisgfx_intern.h"

#include LC_LIBDEFS_FILE

static void FreeAttrBases(const STRPTR *iftable, OOP_AttrBase *bases, ULONG num)
{
    ULONG i;

    for (i = 0; i < num; i++)
        if (bases[i])
            OOP_ReleaseAttrBase(iftable[i]);
}

static BOOL GetAttrBases(const STRPTR *iftable, OOP_AttrBase *bases, ULONG num)
{
    ULONG i;

    for (i = 0; i < num; i++)
    {
        bases[i] = OOP_ObtainAttrBase(iftable[i]);
        if (!bases[i])
        {
            FreeAttrBases(iftable, bases, i);
            return FALSE;
        }
    }
    return TRUE;
}

/* In the order of the attrBases[] defines in irisgfx_intern.h */
static const STRPTR interfaces[ATTRBASES_NUM] =
{
    IID_Hidd_ChunkyBM,
    IID_Hidd_BitMap,
    IID_Hidd_Gfx,
    IID_Hidd_PixFmt,
    IID_Hidd_Sync,
    IID_Hidd_Display,
    IID_Hidd_DMEnum,
    IID_Hidd,
    IID_Hidd_ColorMap
};

static int IrisGfx_Init(LIBBASETYPEPTR LIBBASE)
{
    struct IrisGfx_staticdata *xsd = &LIBBASE->xsd;
    struct MemChunk *mc = (struct MemChunk *)IRIS_CHIPRAM_BASE;
    struct GfxBase *GfxBase;
    int res = FALSE;

    D(bug("[IrisGfx] Init\n"));

    /* Chip RAM: one free chunk to begin with. Only screens live here. */
    mc->mc_Next  = NULL;
    mc->mc_Bytes = IRIS_CHIPRAM_SIZE;
    xsd->chipmem.mh_Node.ln_Type = NT_MEMORY;
    xsd->chipmem.mh_Node.ln_Name = "Iris chip RAM";
    xsd->chipmem.mh_Attributes   = MEMF_CHIP | MEMF_PUBLIC;
    xsd->chipmem.mh_First        = mc;
    xsd->chipmem.mh_Lower        = (APTR)IRIS_CHIPRAM_BASE;
    xsd->chipmem.mh_Upper        = (APTR)(IRIS_CHIPRAM_BASE + IRIS_CHIPRAM_SIZE);
    xsd->chipmem.mh_Free         = IRIS_CHIPRAM_SIZE;
    InitSemaphore(&xsd->chiplock);
    xsd->scalex = xsd->scaley = 1;

    /* Nothing on show yet: just the (black) border. */
    IrisBlank();

    GfxBase = (struct GfxBase *)TaggedOpenLibrary(TAGGEDOPEN_GRAPHICS);
    if (!GfxBase)
    {
        D(bug("[IrisGfx] no graphics.library\n"));
        return FALSE;
    }

    if (GetAttrBases(interfaces, xsd->attrBases, ATTRBASES_NUM))
    {
        ULONG err;

        xsd->basebm = OOP_FindClass(CLID_Hidd_BitMap);
        xsd->mid_Dispose = OOP_GetMethodID(IID_Root, moRoot_Dispose);

        err = AddDisplayDriver(xsd->gfxclass, NULL, TAG_DONE);
        D(bug("[IrisGfx] AddDisplayDriver() = %u\n", err));
        if (!err)
        {
            /* Built into Kickstart: never expunged */
            LIBBASE->library.lib_OpenCnt = 1;
            res = TRUE;
        }
        else
            FreeAttrBases(interfaces, xsd->attrBases, ATTRBASES_NUM);
    }

    CloseLibrary(&GfxBase->LibNode);
    return res;
}

ADD2INITLIB(IrisGfx_Init, 0)
