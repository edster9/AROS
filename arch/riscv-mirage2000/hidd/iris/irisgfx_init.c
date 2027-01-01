/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Iris, the Mirage 2000's display chip: driver start-up. Finds out
          what this Iris can do and adds the driver to graphics.library.
*/

#define DEBUG 0
#include <aros/debug.h>

#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/kernel.h>
#include <proto/oop.h>
#include <exec/memory.h>
#include <graphics/driver.h>
#include <graphics/gfxbase.h>
#include <exec/interrupts.h>
#include <hardware/intbits.h>
#include <aros/kernel.h>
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

/*
 * Iris has finished a picture: the beam is below the last line. WaitTOF() and the
 * double buffers wait for that. graphics.library has a server for it on
 * INTB_VERTB, but that's the kernel's 100 Hz tick here (timer.device keeps the
 * time with it), which has nothing to do with the pictures. So the server moves
 * from there to Iris, when her first interrupt comes: should there be none, all
 * stays as it was.
 */
static void IrisPicture(void *data, void *data2)
{
    struct IrisGfx_staticdata *xsd = data;
    struct GfxBase *GfxBase = data2;
    struct Interrupt *server = &GfxBase->vbsrv;

    if (!(iris_read(IRIS_STATUS) & IRIS_VBLANK))
        return;                                 /* (her other reason: a line, WaitBOVP()) */
    iris_write(IRIS_STATUS, IRIS_VBLANK);
    (void)iris_read(IRIS_STATUS);               /* her line is down now: this waits for the write */
    if (!xsd->vblank)
    {
        RemIntServer(INTB_VERTB, server);
        GfxBase->VBlank = IRIS_PICTURE_HZ;
        xsd->vblank = TRUE;
    }
    AROS_INTC1(server->is_Code, server->is_Data);
}

static int IrisGfx_Init(LIBBASETYPEPTR LIBBASE)
{
    struct IrisGfx_staticdata *xsd = &LIBBASE->xsd;
    struct GfxBase *GfxBase;
    APTR KernelBase;
    int res = FALSE;

    D(bug("[IrisGfx] Init\n"));

    xsd->scalex = xsd->scaley = 1;

    /* Nothing on show yet: just the (black) border. */
    IrisBlank();

    /* An Iris that reads main memory keeps this bit; the first one has no such bit. */
    iris_write(IRIS_BASE, IRIS_BASE_MAIN);
    xsd->mainmem = (iris_read(IRIS_BASE) & IRIS_BASE_MAIN) != 0;
    bug("[IrisGfx] screens are shown from %s\n", xsd->mainmem ? "main memory" : "a copy in chip RAM");

    xsd->bella = xsd->mainmem && BellaPresent();
    xsd->bellamix = xsd->bella && BellaMixes();
    if (xsd->bella)
        bug("[IrisGfx] Bella, the blitter, draws%s\n", xsd->bellamix ? " and mixes" : "");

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

            /* (graphics.library stays open: the interrupt uses it) */
            KernelBase = OpenResource("kernel.resource");
            iris_write(IRIS_STATUS, IRIS_VBLANK);
            if (KernelBase && KrnAddIRQHandler(IRIS_IRQ, IrisPicture, xsd, GfxBase))
            {
                iris_write(IRIS_IRQEN, IRIS_VBLANK);
                return TRUE;
            }
            res = TRUE;
        }
        else
            FreeAttrBases(interfaces, xsd->attrBases, ATTRBASES_NUM);
    }

    CloseLibrary(&GfxBase->LibNode);
    return res;
}

ADD2INITLIB(IrisGfx_Init, 0)
