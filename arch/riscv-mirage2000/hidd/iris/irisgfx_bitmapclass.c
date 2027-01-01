/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Iris, the Mirage 2000's display chip: the screen bitmap class.

    A screen's bitmap is an ordinary chunky bitmap in fast RAM, where AROS
    draws and where Iris reads it. The CPU's data cache is between the two:
    after each piece of drawing AROS tells us which rectangle changed
    (UpdateRect), and the cache's lines of it are written back to memory.

    The first Iris could only read chip RAM. The CPU reads that very slowly (it
    is never cached: 8 MB/s against 170), and much of drawing reads: scrolling,
    moving a window, blending. There, chip RAM holds a copy of the bitmap, and
    the rectangle is copied into it.

    Showing a screen, or dragging it, only reprograms Iris (where the picture
    starts, where it goes on the display).
*/

#define DEBUG 0
#include <aros/debug.h>

#include <proto/exec.h>
#include <proto/oop.h>
#include <proto/utility.h>
#include <exec/memory.h>
#include <hidd/gfx.h>
#include <oop/oop.h>
#include <string.h>

#include "irisgfx_intern.h"

#include LC_LIBDEFS_FILE

#define IS_BM_ATTR(attr, idx) (((idx) = (attr) - HiddBitMapAttrBase) < num_Hidd_BitMap_Attrs)

/* ---------------------------------------------------------------- */
/* The hardware                                                      */
/* ---------------------------------------------------------------- */

/* Nothing on show: a screen of no size, so all of the picture is the (black)
   border. (Switched off, Iris would pass its test pattern through.) */
void IrisBlank(void)
{
    iris_write(IRIS_SIZE, 0);
    iris_write(IRIS_BORDER, 0x000000);
    iris_write(IRIS_CONTROL, IRIS_ENABLE | IRIS_DEPTH_8);
}

/* The CPU has drawn this rectangle: make sure Iris sees it. */
void IrisUpdateRect(struct IrisGfxBitMapData *data, LONG x, LONG y, LONG w, LONG h)
{
    ULONG first, words, n;

    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (w > data->width - x)  w = data->width - x;
    if (h > data->height - y) h = data->height - y;
    if (w <= 0 || h <= 0)
        return;

    first = ((ULONG)x * data->bytesperpix) & ~3UL;
    words = ((((ULONG)(x + w) * data->bytesperpix) + 3) >> 2) - (first >> 2);
    first += (ULONG)y * data->bytesperrow;

    if (!data->chip)
    {
        /* Iris reads the bitmap itself: write the cache back. For more than a few lines
           all of it, whatever it holds: that's one command, and nothing is forgotten. */
        if ((words * 4 / DCACHE_LINE + 1) * (ULONG)h >= DCACHE_CLEAN_ALL)
            dcache_clean_all();
        else
            for (; h > 0; h--, first += data->bytesperrow)
            {
                ULONG a = (ULONG)(data->fast + first), end = a + words * 4;

                for (a &= ~(ULONG)(DCACHE_LINE - 1); a < end; a += DCACHE_LINE)
                    dcache_clean_line(a);
            }
        return;
    }

    /* To the copy in chip RAM: whole 32-bit words, its own size */

    for (; h > 0; h--, first += data->bytesperrow)
    {
        const ULONG    *s = (const ULONG *)(data->fast + first);
        volatile ULONG *d = (volatile ULONG *)(data->chip + first);

        for (n = words; n >= 8; n -= 8, s += 8, d += 8)
        {
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
            d[4] = s[4]; d[5] = s[5]; d[6] = s[6]; d[7] = s[7];
        }
        for (; n; n--)
            *d++ = *s++;
    }
}

/* Program Iris to show this bitmap at its offset on the display. */
void IrisShowBitMap(struct IrisGfx_staticdata *xsd, struct IrisGfxBitMapData *data)
{
    LONG srcx = 0, srcy = 0, posx = data->xoffset, posy = data->yoffset;
    LONG w, h;
    ULONG first, i;

    /* A screen dragged up or left starts further into its bitmap; one dragged
       down or right starts further into the display (Iris's POS). */
    if (posx < 0) { srcx = -posx; posx = 0; }
    if (posy < 0) { srcy = -posy; posy = 0; }
    /* Iris starts a line on a 4-byte boundary */
    srcx &= ~(LONG)(4 / data->bytesperpix - 1);

    w = data->width - srcx;
    h = data->height - srcy;
    if (w > data->dispwidth - posx)  w = data->dispwidth - posx;
    if (h > data->dispheight - posy) h = data->dispheight - posy;
    if (w < 0) w = 0;
    if (h < 0) h = 0;

    first = data->chip ? (ULONG)(data->chip - (UBYTE *)IRIS_CHIPRAM_BASE) : (ULONG)data->fast | IRIS_BASE_MAIN;
    first += srcy * data->bytesperrow + srcx * data->bytesperpix;

    D(bug("[IrisGfx] show %ldx%ld from +0x%lx (stride %lu) at %ld,%ld, x%u/x%u\n",
          w, h, first, data->bytesperrow, posx, posy, data->scalex, data->scaley));

    if (data->haspalette)
        for (i = 0; i < 256; i++)
            iris_write(IRIS_PALETTE(i), data->palette[i]);

    iris_write(IRIS_BASE, first);
    iris_write(IRIS_STRIDE, data->bytesperrow);
    iris_write(IRIS_SIZE, (ULONG)h << 16 | (ULONG)w);
    iris_write(IRIS_POS, (ULONG)(posy * data->scaley) << 16 | (ULONG)(posx * data->scalex));
    iris_write(IRIS_SCALE, (ULONG)data->scaley << 16 | data->scalex);
    iris_write(IRIS_BORDER, 0x000000);
    iris_write(IRIS_CONTROL, IRIS_ENABLE | (data->bytesperpix == 4 ? IRIS_DEPTH_32 :
                                            data->bytesperpix == 2 ? IRIS_DEPTH_16 : IRIS_DEPTH_8));

    /* The pointer takes the screen's scale: as big as its pixels */
    xsd->scalex = data->scalex;
    xsd->scaley = data->scaley;
    IrisPlaceCursor(xsd);
}

/* ---------------------------------------------------------------- */
/* Chip RAM                                                          */
/* ---------------------------------------------------------------- */

/* For the copies: exec's MEMF_CHIP pool (the kernel describes it: the SDRAM
   behind Mira). Until Day 5, the driver kept a private 512 KB. */
static APTR ChipAlloc(struct IrisGfx_staticdata *xsd, ULONG size)
{
    (void)xsd;
    return AllocMem(size, MEMF_CHIP);
}

static void ChipFree(struct IrisGfx_staticdata *xsd, APTR mem, ULONG size)
{
    (void)xsd;
    FreeMem(mem, size);
}

/* ---------------------------------------------------------------- */
/* The class                                                         */
/* ---------------------------------------------------------------- */

OOP_Object *IrisGfxBM__Root__New(OOP_Class *cl, OOP_Object *o, struct pRoot_New *msg)
{
    o = (OOP_Object *)OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
    if (o)
    {
        struct IrisGfxBitMapData *data = OOP_INST_DATA(cl, o);
        OOP_Object *display = NULL, *pf = NULL, *sync = NULL, *spf = NULL, *dmenum = NULL;
        HIDDT_ModeID modeid = vHidd_ModeID_Invalid;
        IPTR width = 0, height = 0, bpr = 0, bpp = 0, hdisp = 0, vdisp = 0, model = 0;
        IPTR fast = 0;

        OOP_GetAttr(o, aHidd_BitMap_Display, (IPTR *)&display);
        OOP_GetAttr(o, aHidd_BitMap_PixFmt, (IPTR *)&pf);
        OOP_GetAttr(o, aHidd_BitMap_ModeID, &modeid);
        OOP_GetAttr(o, aHidd_BitMap_Width, &width);
        OOP_GetAttr(o, aHidd_BitMap_Height, &height);
        OOP_GetAttr(o, aHidd_BitMap_BytesPerRow, &bpr);
        if (display)
            OOP_GetAttr(display, aHidd_Display_DMEnumerator, (IPTR *)&dmenum);
        if (pf)
        {
            OOP_GetAttr(pf, aHidd_PixFmt_BytesPerPixel, &bpp);
            OOP_GetAttr(pf, aHidd_PixFmt_ColorModel, &model);
        }
        if (!dmenum || !HIDD_DMEnum_GetMode(dmenum, modeid, &sync, &spf) || !sync ||
            (bpp != 1 && bpp != 2 && bpp != 4) || (bpr & 3))
        {
            D(bug("[IrisGfx] bitmap: no usable mode (modeid 0x%lx, %lu bytes a pixel)\n", modeid, bpp));
            goto fail;
        }
        OOP_GetAttr(sync, aHidd_Sync_HDisp, &hdisp);
        OOP_GetAttr(sync, aHidd_Sync_VDisp, &vdisp);
        if (!hdisp || !vdisp)
            goto fail;
        if (bpp == 4 && hdisp > 1024)       /* Iris's line buffer: 1024 words */
        {
            bug("[IrisGfx] a %u-pixel-wide screen at 32 bits: Iris shows at most 1024\n", (unsigned)hdisp);
            goto fail;
        }

        data->width       = width;
        data->height      = height;
        data->bytesperrow = bpr;
        data->bytesperpix = bpp;
        data->dispwidth   = hdisp;
        data->dispheight  = vdisp;
        data->scalex      = IRIS_WIDTH / hdisp;
        data->scaley      = IRIS_HEIGHT / vdisp;
        data->pixfmt      = pf;
        data->haspalette  = (model == vHidd_ColorModel_Palette);

        /* AROS draws in the base class's buffer; Iris shows it, or a copy of it in chip RAM. */
        OOP_GetAttr(o, aHidd_ChunkyBM_Buffer, &fast);
        data->fast = (UBYTE *)fast;
        if (!data->fast || (fast & 3))
        {
            bug("[IrisGfx] the bitmap's buffer in fast RAM is missing or not aligned (%p)\n", data->fast);
            goto fail;
        }
        if (!XSD(cl)->mainmem)
        {
            data->chipsize = bpr * height;
            data->chip = ChipAlloc(XSD(cl), data->chipsize);
            if (!data->chip)
            {
                bug("[IrisGfx] a %ldx%ld screen (mode 0x%lx, %ux%u) needs %lu bytes of chip RAM: not enough free\n",
                    width, height, modeid, data->dispwidth, data->dispheight, data->chipsize);
                goto fail;
            }
            memset(data->chip, 0, data->chipsize);
        }

        D(bug("[IrisGfx] bitmap %p: %ldx%ld, %lu bytes a row, %lu a pixel, chip RAM %p, mode %ux%u\n",
              o, width, height, bpr, bpp, data->chip, data->dispwidth, data->dispheight));
        return o;

fail:
        {
            OOP_MethodID dispose_mid = XSD(cl)->mid_Dispose;

            OOP_CoerceMethod(cl, o, (OOP_Msg)&dispose_mid);
        }
        return NULL;
    }
    return o;
}

VOID IrisGfxBM__Root__Dispose(OOP_Class *cl, OOP_Object *o, OOP_Msg msg)
{
    struct IrisGfxBitMapData *data = OOP_INST_DATA(cl, o);
    struct IrisGfx_staticdata *xsd = XSD(cl);
    APTR chip = data->chip;
    ULONG chipsize = data->chipsize;

    if (xsd->visible == o)
    {
        xsd->visible = NULL;
        IrisBlank();
    }

    /* The base class frees its own buffer; the object (and data) are gone after this */
    OOP_DoSuperMethod(cl, o, msg);

    if (chip)
        ChipFree(xsd, chip, chipsize);
}

VOID IrisGfxBM__Root__Get(OOP_Class *cl, OOP_Object *o, struct pRoot_Get *msg)
{
    struct IrisGfxBitMapData *data = OOP_INST_DATA(cl, o);
    ULONG idx;

    if (IS_BM_ATTR(msg->attrID, idx))
    {
        switch (idx)
        {
        case aoHidd_BitMap_Visible:
            *msg->storage = data->disp;
            return;
        }
    }
    OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
}

VOID IrisGfxBM__Root__Set(OOP_Class *cl, OOP_Object *o, struct pRoot_Set *msg)
{
    struct IrisGfxBitMapData *data = OOP_INST_DATA(cl, o);
    IPTR xoffset = data->xoffset, yoffset = data->yoffset;

    OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);

    /* Dragging a screen: the base class checks the new position */
    OOP_GetAttr(o, aHidd_BitMap_LeftEdge, &xoffset);
    OOP_GetAttr(o, aHidd_BitMap_TopEdge, &yoffset);
    if ((LONG)xoffset != data->xoffset || (LONG)yoffset != data->yoffset)
    {
        data->xoffset = (LONG)xoffset;
        data->yoffset = (LONG)yoffset;
        if (data->disp)
            IrisShowBitMap(XSD(cl), data);
    }
}

/* AROS has drawn something: show it */
VOID IrisGfxBM__Hidd_BitMap__UpdateRect(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_UpdateRect *msg)
{
    struct IrisGfxBitMapData *data = OOP_INST_DATA(cl, o);

    if (data->disp)             /* (a hidden one is brought up to date whole when it's shown) */
        IrisUpdateRect(data, msg->x, msg->y, msg->width, msg->height);
}

BOOL IrisGfxBM__Hidd_BitMap__SetColors(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_SetColors *msg)
{
    struct IrisGfxBitMapData *data = OOP_INST_DATA(cl, o);
    ULONG i, c;

    if (!OOP_DoSuperMethod(cl, o, (OOP_Msg)msg))
        return FALSE;
    if (!data->haspalette)
        return TRUE;
    if (msg->firstColor + msg->numColors > 256)
        return FALSE;

    for (i = msg->firstColor, c = 0; c < msg->numColors; i++, c++)
    {
        data->palette[i] = (ULONG)(msg->colors[c].red   >> 8) << 16
                         | (ULONG)(msg->colors[c].green >> 8) << 8
                         | (ULONG)(msg->colors[c].blue  >> 8);
        if (data->disp)
            iris_write(IRIS_PALETTE(i), data->palette[i]);
    }
    return TRUE;
}


/* ---------------------------------------------------------------- */
/* Drawing: Bella's if she can, the CPU's (the base class) if not     */
/* ---------------------------------------------------------------- */

#define BELLA_METHOD(class, method, msgtype)                                                    \
VOID class ## __Hidd_BitMap__ ## method(OOP_Class *cl, OOP_Object *o, struct msgtype *msg)     \
{                                                                                               \
    if (!Bella ## method(cl, o, msg))                                                           \
        OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);                                                 \
}

BELLA_METHOD(IrisGfxBM, FillRect, pHidd_BitMap_DrawRect)
BELLA_METHOD(IrisGfxBM, PutTemplate, pHidd_BitMap_PutTemplate)
BELLA_METHOD(IrisGfxBM, PutPattern, pHidd_BitMap_PutPattern)
BELLA_METHOD(IrisGfxBM, PutImage, pHidd_BitMap_PutImage)
BELLA_METHOD(IrisGfxBM, PutAlphaImage, pHidd_BitMap_PutAlphaImage)
BELLA_METHOD(IrisGfxBM, PutAlphaTemplate, pHidd_BitMap_PutAlphaTemplate)

/* The same for bitmaps that aren't screens (a window drawn first and shown then) */
BELLA_METHOD(IrisGfxMemBM, FillRect, pHidd_BitMap_DrawRect)
BELLA_METHOD(IrisGfxMemBM, PutTemplate, pHidd_BitMap_PutTemplate)
BELLA_METHOD(IrisGfxMemBM, PutPattern, pHidd_BitMap_PutPattern)
BELLA_METHOD(IrisGfxMemBM, PutImage, pHidd_BitMap_PutImage)
BELLA_METHOD(IrisGfxMemBM, PutAlphaImage, pHidd_BitMap_PutAlphaImage)
BELLA_METHOD(IrisGfxMemBM, PutAlphaTemplate, pHidd_BitMap_PutAlphaTemplate)
