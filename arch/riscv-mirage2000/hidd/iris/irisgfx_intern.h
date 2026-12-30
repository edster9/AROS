#ifndef IRISGFX_INTERN_H
#define IRISGFX_INTERN_H

/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Iris, the Mirage 2000's display chip: driver data and registers.
*/

#include <exec/libraries.h>
#include <exec/memory.h>
#include <exec/semaphores.h>
#include <oop/oop.h>
#include <hidd/gfx.h>

#define CLID_Hidd_Gfx_Iris      "hidd.gfx.iris"
#define CLID_Hidd_Display_Iris  "hidd.display.iris"

/*
 * The hardware (the Mirage 2000 project's rtl/iris/iris.v and
 * sw/include/mirage2000.h). Iris shows one screen from chip RAM, scaled up by
 * whole numbers onto a 1920 x 1080 picture: 8-bit pixels through a palette of
 * 256 24-bit colours, or 16-bit RGB 5:6:5 (a little-endian halfword).
 */
#define IRIS_CHIPRAM_BASE   0xE8000000UL    /* chip RAM: what the chips can see */
#define IRIS_CHIPRAM_SIZE   0x02000000UL    /* 32 MB: the SDRAM, behind Mira (MEMF_CHIP) */

#define IRIS_REGS           0xEF040000UL
#define IRIS_CONTROL        0x000           /* bit 0 ENABLE, bits 6:4 DEPTH */
#define IRIS_BASE           0x004           /* first byte, as an offset into chip RAM (x4) */
#define IRIS_STRIDE         0x008           /* bytes from one line to the next (x4) */
#define IRIS_SIZE           0x00C           /* bits 11:0 width, 26:16 height (source pixels) */
#define IRIS_POS            0x010           /* bits 11:0 x, 26:16 y on the 1080p picture */
#define IRIS_SCALE          0x014           /* bits 3:0 across, 19:16 down */
#define IRIS_BORDER         0x018           /* 0x00RRGGBB */
#define IRIS_CURSOR_POS     0x040           /* bits 11:0 x, 26:16 y: the top-left corner, in 1080p pixels */
#define IRIS_CURSOR_CTRL    0x044           /* bit 0 VISIBLE, bits 11:8 SCALE */
#define IRIS_CURSOR_COLOR(i) (0x044 + 4 * (i))  /* i = 1..3, 0x00RRGGBB; 0 is transparent */
#define IRIS_CURSOR_SHAPE(w) (0x100 + 4 * (w))  /* 32 rows of 32 2-bit pixels: row r = words 2r, 2r+1 */
#define IRIS_CURSOR_SIZE    32
#define IRIS_PALETTE(i)     (0x400 + 4 * (i))

#define IRIS_ENABLE         (1UL << 0)
#define IRIS_DEPTH_8        (3UL << 4)
#define IRIS_DEPTH_16       (4UL << 4)
#define IRIS_DEPTH_32       (5UL << 4)    /* 0x00RRGGBB; at most 1024 pixels a line (Day 5) */

#define IRIS_WIDTH          1920            /* the picture Iris always sends */
#define IRIS_HEIGHT         1080

static inline void iris_write(ULONG reg, ULONG value)
{
    *(volatile ULONG *)(IRIS_REGS + reg) = value;
}

#define ATTRBASES_NUM 9

struct IrisGfx_staticdata
{
    OOP_Class               *basebm;        /* the base bitmap class, for CreateObject */
    OOP_Class               *gfxclass;
    OOP_Class               *displayclass;
    OOP_Class               *bmclass;
    OOP_Object              *gfxhidd;
    OOP_Object              *display;
    OOP_Object              *visible;       /* the bitmap on show */
    OOP_MethodID            mid_Dispose;
    OOP_AttrBase            attrBases[ATTRBASES_NUM];

    /* The mouse pointer: Iris's cursor, a "3 plus 1" sprite. AROS gives its
       position in the shown screen's pixels; Iris wants 1080p pixels. */
    WORD                    cursorx, cursory;   /* where AROS put it */
    WORD                    hotx, hoty;         /* the shape's offset from that point */
    UBYTE                   cursorvisible;
    UBYTE                   scalex, scaley;     /* the shown screen's scale */

    /* Chip RAM is the display's own memory: screens are allocated from it here,
       and exec never sees it (a plain list of free chunks). */
};

struct IrisGfxBase
{
    struct Library library;
    struct IrisGfx_staticdata xsd;
};

struct IrisGfxData
{
    int unused;
};

struct IrisGfxDisplayData
{
    int unused;
};

struct IrisGfxBitMapData
{
    UBYTE       *fast;          /* the pixels AROS draws, in fast RAM (the base class's buffer) */
    UBYTE       *chip;          /* the pixels Iris shows, in chip RAM: copied from there */
    ULONG       chipsize;
    LONG        width, height;
    ULONG       bytesperrow;
    UBYTE       bytesperpix;
    UBYTE       disp;           /* on show */
    UWORD       dispwidth;      /* the mode's size, and how many times Iris repeats a pixel */
    UWORD       dispheight;
    UBYTE       scalex, scaley;
    LONG        xoffset, yoffset;   /* where the bitmap sits on the display (screen dragging) */
    ULONG       palette[256];   /* 0x00RRGGBB, loaded into Iris while on show */
    BOOL        haspalette;
};

#define XSD(cl) (&((struct IrisGfxBase *)cl->UserData)->xsd)

#undef HiddChunkyBMAttrBase
#undef HiddBitMapAttrBase
#undef HiddGfxAttrBase
#undef HiddPixFmtAttrBase
#undef HiddSyncAttrBase
#undef HiddDisplayAttrBase
#undef HiddDMEnumAttrBase
#undef HiddAttrBase
#undef HiddColorMapAttrBase

/* In the order of interfaces[] in irisgfx_init.c */
#define HiddChunkyBMAttrBase    XSD(cl)->attrBases[0]
#define HiddBitMapAttrBase      XSD(cl)->attrBases[1]
#define HiddGfxAttrBase         XSD(cl)->attrBases[2]
#define HiddPixFmtAttrBase      XSD(cl)->attrBases[3]
#define HiddSyncAttrBase        XSD(cl)->attrBases[4]
#define HiddDisplayAttrBase     XSD(cl)->attrBases[5]
#define HiddDMEnumAttrBase      XSD(cl)->attrBases[6]
#define HiddAttrBase            XSD(cl)->attrBases[7]
#define HiddColorMapAttrBase    XSD(cl)->attrBases[8]

/* irisgfx_bitmapclass.c */
void IrisShowBitMap(struct IrisGfx_staticdata *xsd, struct IrisGfxBitMapData *data);
void IrisBlank(void);
void IrisCopyRect(struct IrisGfxBitMapData *data, LONG x, LONG y, LONG w, LONG h);
/* irisgfx_hiddclass.c */
void IrisPlaceCursor(struct IrisGfx_staticdata *xsd);

#endif /* IRISGFX_INTERN_H */
