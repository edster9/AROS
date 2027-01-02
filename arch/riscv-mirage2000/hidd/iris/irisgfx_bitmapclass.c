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
#include <stdlib.h>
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
                ULONG a = (ULONG)(data->pixels + first), end = a + words * 4;

                for (a &= ~(ULONG)(DCACHE_LINE - 1); a < end; a += DCACHE_LINE)
                    dcache_clean_line(a);
            }
        return;
    }

    /* To the copy in chip RAM: whole 32-bit words, its own size */

    for (; h > 0; h--, first += data->bytesperrow)
    {
        const ULONG    *s = (const ULONG *)(data->pixels + first);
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

    first = data->chip ? (ULONG)(data->chip - (UBYTE *)IRIS_CHIPRAM_BASE) : (ULONG)data->pixels | IRIS_BASE_MAIN;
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
        data->pixels = (UBYTE *)fast;
        if (!data->pixels || (fast & 3))
        {
            bug("[IrisGfx] the bitmap's buffer in fast RAM is missing or not aligned (%p)\n", data->pixels);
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

    /* The base class frees its own buffer (Bella has finished); the object (and data) are gone after this */
    CPUDraws(xsd);
    OOP_DoSuperMethod(cl, o, msg);
    CPUDrawn(xsd);

    if (chip)
        ChipFree(xsd, chip, chipsize);
}

VOID IrisGfxBM__Root__Get(OOP_Class *cl, OOP_Object *o, struct pRoot_Get *msg)
{
    struct IrisGfxBitMapData *data = OOP_INST_DATA(cl, o);
    ULONG idx;

    if (msg->attrID == aHidd_ChunkyBM_Buffer)   /* who asks for it reads or writes the pixels */
    {
        CPUDraws(XSD(cl));
        CPUDrawn(XSD(cl));
    }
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
VOID class ## __Hidd_BitMap__ ## method(OOP_Class *cl, OOP_Object *o, struct msgtype *msg)      \
{                                                                                               \
    if (!Bella ## method(cl, o, msg))                                                           \
    {                                                                                           \
        CPUDraws(XSD(cl));                                                                      \
        OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);                                                 \
        CPUDrawn(XSD(cl));                                                                      \
    }                                                                                           \
}

/* Always the CPU */
#define CPU_METHOD(class, method, msgtype)                                                      \
VOID class ## __Hidd_BitMap__ ## method(OOP_Class *cl, OOP_Object *o, struct msgtype *msg)      \
{                                                                                               \
    CPUDraws(XSD(cl));                                                                          \
    OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);                                                     \
    CPUDrawn(XSD(cl));                                                                          \
}

/* One pixel. (AROS draws lines and circles with them: no time for CPUDraws().) With the interrupts
   off nobody comes between the look whether Bella is busy and the pixel. */
static inline BOOL CPUPutPixel(struct IrisGfx_staticdata *xsd, UBYTE *pixels, ULONG bytesperrow, ULONG bytesperpix,
                               LONG x, LONG y, HIDDT_Pixel pixel)
{
    UBYTE *at = pixels + y * bytesperrow + x * bytesperpix;
    ULONG status;
    BOOL free;

    if (!pixels || (bytesperpix != 4 && bytesperpix != 2 && bytesperpix != 1))
        return FALSE;
    __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(status) : : "memory");
    if ((free = xsd->jobs == xsd->jobsdone))
    {
        if (bytesperpix == 4)
            *(ULONG *)at = pixel;
        else if (bytesperpix == 2)
            *(UWORD *)at = pixel;
        else
            *at = pixel;
    }
    __asm__ volatile("csrs mstatus, %0" : : "r"(status & 8) : "memory");
    return free;
}

#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))

/* Lines and circles: the base class's (pixel for pixel), but without two method calls for each of them */
struct canvas
{
    UBYTE               *pixels;
    LONG                bytesperrow;
    ULONG               bytesperpix;
    struct Rectangle    *clip;              /* NULL: it's known to be inside */
    HIDDT_Pixel         mask;
    ULONG               mode;
    BOOL                copy;               /* the pixel, and nothing of what's there */
};

static BOOL canvas_ready(struct canvas *c, OOP_Object *gc, UBYTE *pixels, ULONG bytesperrow, ULONG bytesperpix,
                         LONG x1, LONG y1, LONG x2, LONG y2)
{
    struct Rectangle *clip = GC_DOCLIP(gc);

    if (!pixels || (bytesperpix != 4 && bytesperpix != 2 && bytesperpix != 1))
        return FALSE;
    c->pixels      = pixels;
    c->bytesperrow = bytesperrow;
    c->bytesperpix = bytesperpix;
    c->clip        = clip && (x1 < clip->MinX || y1 < clip->MinY || x2 > clip->MaxX || y2 > clip->MaxY) ? clip : NULL;
    c->mask        = GC_COLMASK(gc);
    c->mode        = GC_DRMD(gc);
    c->copy        = c->mode == vHidd_GC_DrawMode_Copy && c->mask == ~0;
    return TRUE;
}

static inline void put(UBYTE *at, ULONG bytesperpix, HIDDT_Pixel pixel)
{
    if (bytesperpix == 4)
        *(ULONG *)at = pixel;
    else if (bytesperpix == 2)
        *(UWORD *)at = pixel;
    else
        *at = pixel;
}

static inline void canvas_plot(const struct canvas *c, LONG x, LONG y, HIDDT_Pixel src)
{
    UBYTE *at;

    if (c->clip && (x < c->clip->MinX || x > c->clip->MaxX || y < c->clip->MinY || y > c->clip->MaxY))
        return;
    at = c->pixels + y * c->bytesperrow + x * (LONG)c->bytesperpix;
    if (!c->copy)
    {
        HIDDT_Pixel dest = c->bytesperpix == 4 ? *(ULONG *)at : c->bytesperpix == 2 ? *(UWORD *)at : *at, val = 0;

        if (c->mode & 1) val |= src & dest;
        if (c->mode & 2) val |= src & ~dest;
        if (c->mode & 4) val |= ~src & dest;
        if (c->mode & 8) val |= ~src & ~dest;
        src = (val & c->mask) | (dest & ~c->mask);
    }
    put(at, c->bytesperpix, src);
}

static BOOL CPUDrawLine(struct IrisGfx_staticdata *xsd, UBYTE *pixels, ULONG bytesperrow, ULONG bytesperpix, struct pHidd_BitMap_DrawLine *msg)
{
    OOP_Object  *gc = msg->gc;
    struct canvas c;
    LONG        x = msg->x1, y = msg->y1, s1 = msg->x2 > msg->x1 ? 1 : -1, s2 = msg->y2 > msg->y1 ? 1 : -1;
    LONG        dx = abs(msg->x2 - msg->x1), dy = abs(msg->y2 - msg->y1), i, d, incrE, incrNE;
    LONG        minx = min(msg->x1, msg->x2), maxx = max(msg->x1, msg->x2), miny = min(msg->y1, msg->y2), maxy = max(msg->y1, msg->y2);
    BOOL        flat = dx >= dy, opaque = (GC_COLEXP(gc) & vHidd_GC_ColExp_Opaque) != 0;
    HIDDT_Pixel fg = GC_FG(gc), bg = GC_BG(gc);
    UWORD       pattern = GC_LINEPAT(gc), bit = 1 << GC_LINEPATCNT(gc);

    if (!canvas_ready(&c, gc, pixels, bytesperrow, bytesperpix, minx, miny, maxx, maxy))
        return FALSE;
    if (c.clip && (minx > c.clip->MaxX || maxx < c.clip->MinX || miny > c.clip->MaxY || maxy < c.clip->MinY))
        return TRUE;                                            /* all of it is outside */
    if (!flat)
    {
        d  = dx;
        dx = dy;
        dy = d;
    }
    d      = 2 * dy - dx;
    incrE  = 2 * dy;
    incrNE = 2 * (dy - dx);

    CPUDraws(xsd);
    if (c.copy && !c.clip && pattern == 0xFFFF)
    {
        /* The usual line */
        UBYTE *at = pixels + y * (LONG)bytesperrow + x * (LONG)bytesperpix;
        LONG  across = s1 * (LONG)bytesperpix, down = s2 * (LONG)bytesperrow;
        LONG  straight = flat ? across : down, diagonal = across + down;

        if (bytesperpix == 4)
            for (i = dx; i >= 0; i--)
            {
                *(ULONG *)at = fg;
                if (d < 0)
                    at += straight, d += incrE;
                else
                    at += diagonal, d += incrNE;
            }
        else
            for (i = dx; i >= 0; i--)
            {
                put(at, bytesperpix, fg);
                if (d < 0)
                    at += straight, d += incrE;
                else
                    at += diagonal, d += incrNE;
            }
    }
    else
        for (i = dx; i >= 0; i--)
        {
            if (pattern & bit)
                canvas_plot(&c, x, y, fg);
            else if (opaque)
                canvas_plot(&c, x, y, bg);
            if (!(bit >>= 1))
                bit = 1 << 15;
            if (d < 0)
            {
                if (flat)
                    x += s1;
                else
                    y += s2;
                d += incrE;
            }
            else
            {
                x += s1;
                y += s2;
                d += incrNE;
            }
        }
    CPUDrawn(xsd);
    return TRUE;
}

/* The four points of a circle, in the base class's order; those on an axis twice (inverting ones are gone again) */
static inline void canvas_plot4(const struct canvas *c, LONG mx, LONG my, LONG x, LONG y, HIDDT_Pixel fg)
{
    canvas_plot(c, mx + x, my + y, fg);
    canvas_plot(c, mx + x, my - y, fg);
    canvas_plot(c, mx - x, my + y, fg);
    canvas_plot(c, mx - x, my - y, fg);
}

static BOOL CPUDrawEllipse(struct IrisGfx_staticdata *xsd, UBYTE *pixels, ULONG bytesperrow, ULONG bytesperpix, struct pHidd_BitMap_DrawEllipse *msg)
{
    OOP_Object  *gc = msg->gc;
    struct canvas c;
    HIDDT_Pixel fg = GC_FG(gc);
    WORD        x = msg->rx, y = 0;
    LONG        t1 = msg->rx * msg->rx, t2 = t1 << 1, t3 = t2 << 1;
    LONG        t4 = msg->ry * msg->ry, t5 = t4 << 1, t6 = t5 << 1;
    LONG        t7 = msg->rx * t5, t8 = t7 << 1, t9 = 0;
    LONG        d1 = t2 - t7 + (t4 >> 1), d2 = (t1 >> 1) - t8 + t5;     /* as the base class, where big ones overflow, too */
    LONG        rx = abs(msg->rx), ry = abs(msg->ry);

    if (rx > 200 || ry > 200 ||
        !canvas_ready(&c, gc, pixels, bytesperrow, bytesperpix, msg->x - rx, msg->y - ry, msg->x + rx, msg->y + ry))
        return FALSE;
    CPUDraws(xsd);
    while (d2 < 0)                  /* till slope = -1 */
    {
        canvas_plot4(&c, msg->x, msg->y, x, y, fg);
        y++;
        t9 += t3;
        if (d1 < 0)
        {
            d1 += t9 + t2;
            d2 += t9;
        }
        else
        {
            x--;
            t8 -= t6;
            d1 += t9 + t2 - t8;
            d2 += t9 + t5 - t8;
        }
    }
    do
    {
        canvas_plot4(&c, msg->x, msg->y, x, y, fg);
        x--;
        t8 -= t6;
        if (d2 < 0)
        {
            y++;
            t9 += t3;
            d2 += t9 + t5 - t8;
        }
        else
            d2 += t5 - t8;
    } while (x >= 0);
    CPUDrawn(xsd);
    return TRUE;
}

#define DATA_IrisGfxBM      struct IrisGfxBitMapData
#define DATA_IrisGfxMemBM   struct IrisGfxMemBMData

/* (What the base class draws instead, it draws with PutPixel: no guard needed) */
#define CPU_SHAPE(class, method, msgtype)                                                       \
VOID class ## __Hidd_BitMap__ ## method(OOP_Class *cl, OOP_Object *o, struct msgtype *msg)      \
{                                                                                               \
    DATA_ ## class *data = OOP_INST_DATA(cl, o);                                                \
                                                                                                \
    if (!CPU ## method(XSD(cl), data->pixels, data->bytesperrow, data->bytesperpix, msg))       \
        OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);                                                 \
}

/* For screens, and for bitmaps that aren't (a window drawn first and shown then). A program that has
   the pixels' address draws until it gives it back. */
#define BITMAP_METHODS(class)                                                                   \
BELLA_METHOD(class, FillRect, pHidd_BitMap_DrawRect)                                            \
BELLA_METHOD(class, PutTemplate, pHidd_BitMap_PutTemplate)                                      \
BELLA_METHOD(class, PutPattern, pHidd_BitMap_PutPattern)                                        \
BELLA_METHOD(class, PutImage, pHidd_BitMap_PutImage)                                            \
BELLA_METHOD(class, PutAlphaImage, pHidd_BitMap_PutAlphaImage)                                  \
BELLA_METHOD(class, PutAlphaTemplate, pHidd_BitMap_PutAlphaTemplate)                            \
CPU_METHOD(class, GetImage, pHidd_BitMap_GetImage)                                              \
CPU_METHOD(class, PutImageLUT, pHidd_BitMap_PutImageLUT)                                        \
VOID class ## __Hidd_BitMap__PutPixel(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_PutPixel *msg) \
{                                                                                               \
    DATA_ ## class *data = OOP_INST_DATA(cl, o);                                                \
                                                                                                \
    if (!CPUPutPixel(XSD(cl), data->pixels, data->bytesperrow, data->bytesperpix, msg->x, msg->y, msg->pixel)) \
    {                                                                                           \
        CPUDraws(XSD(cl));                                                                      \
        OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);                                                 \
        CPUDrawn(XSD(cl));                                                                      \
    }                                                                                           \
}                                                                                               \
CPU_SHAPE(class, DrawLine, pHidd_BitMap_DrawLine)                                               \
CPU_SHAPE(class, DrawEllipse, pHidd_BitMap_DrawEllipse)                                         \
HIDDT_Pixel class ## __Hidd_BitMap__GetPixel(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_GetPixel *msg) \
{                                                                                               \
    HIDDT_Pixel pixel;                                                                          \
                                                                                                \
    CPUDraws(XSD(cl));                                                                          \
    pixel = OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);                                             \
    CPUDrawn(XSD(cl));                                                                          \
    return pixel;                                                                               \
}                                                                                               \
BOOL class ## __Hidd_BitMap__ObtainDirectAccess(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_ObtainDirectAccess *msg) \
{                                                                                               \
    CPUDraws(XSD(cl));                                                                          \
    if (OOP_DoSuperMethod(cl, o, (OOP_Msg)msg))                                                 \
        return TRUE;                                                                            \
    CPUDrawn(XSD(cl));                                                                          \
    return FALSE;                                                                               \
}                                                                                               \
VOID class ## __Hidd_BitMap__ReleaseDirectAccess(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_ReleaseDirectAccess *msg) \
{                                                                                               \
    OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);                                                     \
    CPUDrawn(XSD(cl));                                                                          \
}

BITMAP_METHODS(IrisGfxBM)
BITMAP_METHODS(IrisGfxMemBM)

/* ---------------------------------------------------------------- */
/* The bitmaps that aren't screens                                   */
/* ---------------------------------------------------------------- */

/* What Bella needs to know, asked once. `foreign` stays as it is. */
static void MemBMLook(OOP_Class *cl, OOP_Object *o, struct IrisGfxMemBMData *data)
{
    OOP_Object *pf = NULL;
    IPTR buffer = 0, bpr = 0, bpp = 0, height = 0;
    OOP_MethodID get = OOP_GetMethodID(IID_Root, moRoot_Get);
    struct pRoot_Get msg = { get, aHidd_ChunkyBM_Buffer, &buffer };

    OOP_DoSuperMethod(cl, o, (OOP_Msg)&msg);        /* (ours would wait for her) */
    OOP_GetAttr(o, aHidd_BitMap_BytesPerRow, &bpr);
    OOP_GetAttr(o, aHidd_BitMap_Height, &height);
    OOP_GetAttr(o, aHidd_BitMap_PixFmt, (IPTR *)&pf);
    if (pf)
        OOP_GetAttr(pf, aHidd_PixFmt_BytesPerPixel, &bpp);
    data->pixels      = pf && (bpp == 1 || bpp == 2 || bpp == 4) ? (UBYTE *)buffer : NULL;
    data->bytesperrow = bpr;
    data->bytesperpix = bpp;
    data->size        = bpr * height;
    data->pixfmt      = pf;
}

OOP_Object *IrisGfxMemBM__Root__New(OOP_Class *cl, OOP_Object *o, struct pRoot_New *msg)
{
    o = (OOP_Object *)OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
    if (o)
    {
        struct IrisGfxMemBMData *data = OOP_INST_DATA(cl, o);

        data->foreign = FindTagItem(aHidd_ChunkyBM_Buffer, msg->attrList) != NULL;
        MemBMLook(cl, o, data);
    }
    return o;
}

VOID IrisGfxMemBM__Root__Dispose(OOP_Class *cl, OOP_Object *o, OOP_Msg msg)
{
    struct IrisGfx_staticdata *xsd = XSD(cl);

    CPUDraws(xsd);
    OOP_DoSuperMethod(cl, o, msg);
    CPUDrawn(xsd);
}

/* Who asks for the pixels' address reads or writes them (the base class, copying) */
VOID IrisGfxMemBM__Root__Get(OOP_Class *cl, OOP_Object *o, struct pRoot_Get *msg)
{
    if (msg->attrID == aHidd_ChunkyBM_Buffer)
    {
        CPUDraws(XSD(cl));
        CPUDrawn(XSD(cl));
    }
    OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
}

/* Another size or format, other memory: the base class may free the old one */
VOID IrisGfxMemBM__Root__Set(OOP_Class *cl, OOP_Object *o, struct pRoot_Set *msg)
{
    struct IrisGfxMemBMData *data = OOP_INST_DATA(cl, o);

    CPUDraws(XSD(cl));
    OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
    if (FindTagItem(aHidd_ChunkyBM_Buffer, msg->attrList))
        data->foreign = TRUE;
    MemBMLook(cl, o, data);
    CPUDrawn(XSD(cl));
}
