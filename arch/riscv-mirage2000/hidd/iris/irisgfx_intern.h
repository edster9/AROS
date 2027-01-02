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
 * sw/include/mirage2000.h). Iris shows one screen, from the CPU's main memory
 * (the first Iris: from chip RAM only), scaled up by
 * whole numbers onto a 1920 x 1080 picture: 8-bit pixels through a palette of
 * 256 24-bit colours, or 16-bit RGB 5:6:5 (a little-endian halfword).
 */
#define IRIS_CHIPRAM_BASE   0xE8000000UL    /* chip RAM: what the chips can see */
#define IRIS_CHIPRAM_SIZE   0x02000000UL    /* 32 MB: the SDRAM, behind Mira (MEMF_CHIP) */

#define IRIS_REGS           0xEF040000UL
#define IRIS_CONTROL        0x000           /* bit 0 ENABLE, bits 6:4 DEPTH */
#define IRIS_BASE           0x004           /* first byte (x4): an offset into chip RAM, or with ... */
#define IRIS_BASE_MAIN      0x80000000UL    /* ... this bit an address in main memory */
#define IRIS_STRIDE         0x008           /* bytes from one line to the next (x4) */
#define IRIS_SIZE           0x00C           /* bits 11:0 width, 26:16 height (source pixels) */
#define IRIS_POS            0x010           /* bits 11:0 x, 26:16 y on the 1080p picture */
#define IRIS_SCALE          0x014           /* bits 3:0 across, 19:16 down */
#define IRIS_BORDER         0x018           /* 0x00RRGGBB */
#define IRIS_BEAM           0x01C           /* bits 11:0 x, 26:16 y: where the monitor's beam is */
#define IRIS_STATUS         0x024           /* bit 0 VBLANK: a picture is finished (write 1 to clear) */
#define IRIS_IRQEN          0x028           /* bit 0: ... raises the interrupt line */
#define IRIS_VBLANK         (1UL << 0)
#define IRIS_IRQ            0               /* its line, for KrnAddIRQHandler() */
#define IRIS_PICTURE_HZ     60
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
#define IRIS_LINES          1125            /* ... with the gap between two pictures */

static inline void iris_write(ULONG reg, ULONG value)
{
    *(volatile ULONG *)(IRIS_REGS + reg) = value;
}

static inline ULONG iris_read(ULONG reg)
{
    return *(volatile ULONG *)(IRIS_REGS + reg);
}

/*
 * The CPU's data cache (Andes A25: 32 KB, lines of 32 bytes) writes to main
 * memory only when it needs the room, and Iris reads what is in the memory: after
 * drawing, the cache's changed lines have to be written back. The cache commands
 * are two CSRs: an address, and what to do.
 */
/*
 * Bella, the blitter (rtl/bella/bella.v). A job: all the registers it uses, GO last.
 */
#define BELLA_REGS          0xEF060000UL
#define BELLA_MEMORY        0x10000000UL    /* she reaches this much of main memory */
#define BELLA_STATUS        0x00            /* bit 0 BUSY, bits 7:4 FREE places in her queue */
#define BELLA_CAN           0x08            /* bit 0: she can MIX and REORDER (the first Bella reads 0) */
#define BELLA_ID            0x0C
#define BELLA_DST           0x40            /* the first row's first byte */
#define BELLA_STRIDES       0x44            /* from a row to the next, signed: bits 15:0 DST's, 31:16 SRC's */
#define BELLA_SIZE          0x48            /* bits 11:0 width in pixels, 27:16 height */
#define BELLA_SRC           0x4C
#define BELLA_COLOR         0x50            /* pixels, repeated to 32 bits */
#define BELLA_BACK          0x54
#define BELLA_MASK          0x58            /* one bit a pixel, the leftmost in a byte's bit 7 */
#define BELLA_MASKING       0x5C            /* bits 15:0 the mask's stride, 19:16 pixels to skip; a pattern: */
                                            /* 22:20 its first row, 25:24 log2 of its rows */
#define BELLA_PATTERN(i)    (0x60 + 4 * (i))    /* two rows of 16 pixels each, the first in bits 15:0 */
#define BELLA_GO            0x74
#define BELLA_BLEND         0x78            /* for MIX and REORDER: bits 7:0 the opacity, and: */
#define BELLA_BLEND_ALPHA   (1UL << 8)      /* the source's byte 3 is its alpha */
#define BELLA_BLEND_ORDER(o) ((ULONG)(o) << 16) /* the source's byte for each of a pixel's, 2 bits each */

#define BELLA_ID_VALUE      0x42454C4CUL    /* "BELL" */
#define BELLA_BUSY          (1UL << 0)
#define BELLA_FREE(st)      (((st) >> 4) & 15)
#define BELLA_PLACES        7
#define BELLA_GO_SOURCE     (1UL << 0)      /* pixels from SRC (else COLOR) */
#define BELLA_GO_MASK       (1UL << 1)      /* only where the mask in memory has a 1 */
#define BELLA_GO_PATTERN    (2UL << 1)      /* ... or the pattern */
#define BELLA_GO_OPAQUE     (1UL << 3)      /* BACK where it has a 0 */
#define BELLA_GO_INVERT     (1UL << 4)
#define BELLA_GO_ALPHAMASK  (3UL << 1)      /* a mask of one byte a pixel: its alpha (with MIX) */
#define BELLA_GO_BYTES(l)   ((ULONG)(l) << 5)   /* log2 of the bytes a pixel */
#define BELLA_GO_MIX        (1UL << 9)      /* with what's there (32 bits a pixel) */
#define BELLA_GO_REORDER    (1UL << 10)     /* the source's bytes, as BLEND says (32 bits a pixel) */

#define DCACHE_SIZE         32768
#define DCACHE_LINE         32
#define DCACHE_CLEAN_ALL    64              /* from this many lines on, writing all of it back is quicker (1.3 us) */
#define CCTL_L1D_VA_INVAL   0               /* forget the line at this address, changed or not */
#define CCTL_L1D_VA_WB      1               /* write the line at this address back */
#define CCTL_L1D_VA_WBINVAL 2               /* ... and forget it (not reliably, if it was changed: irisgfx_bella.c) */
#define CCTL_L1D_WBINVAL_ALL 6              /* write everything back and forget it: a `fence` does that, too */
#define CCTL_L1D_WB_ALL     7               /* write everything back (nothing is forgotten) */

static inline void dcache_line(ULONG addr, ULONG command)
{
    __asm__ volatile("csrw 0x7cb, %0\n\tcsrw 0x7cc, %1" : : "r"(addr), "r"(command) : "memory");
}

static inline void dcache_clean_line(ULONG addr)
{
    dcache_line(addr, CCTL_L1D_VA_WB);
}

static inline void dcache_clean_forget_all(void)
{
    __asm__ volatile("csrw 0x7cc, %0" : : "r"(CCTL_L1D_WBINVAL_ALL) : "memory");
}

static inline void dcache_clean_all(void)
{
    __asm__ volatile("csrw 0x7cc, %0" : : "r"(CCTL_L1D_WB_ALL) : "memory");
}

#define ATTRBASES_NUM 9

struct IrisGfx_staticdata
{
    OOP_Class               *basebm;        /* the base bitmap class, for CreateObject */
    OOP_Class               *gfxclass;
    OOP_Class               *displayclass;
    OOP_Class               *bmclass;       /* screens */
    OOP_Class               *membmclass;    /* the bitmaps programs draw in before they show */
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

    UBYTE                   mainmem;            /* this Iris shows screens straight from main memory */
    UBYTE                   bella;              /* the blitter is there (and screens are in main memory) */
    UBYTE                   bellamix;           /* ... and mixes colours */
    UBYTE                   vblank;             /* the pictures drive graphics.library's top-of-frame server */

    /* Bella works while the CPU goes on (irisgfx_bella.c). All of these only change under Forbid(). */
    ULONG                   jobs, jobsdone;     /* given to her; known to be done */
    LONG                    cpudraws;           /* so many are drawing with the CPU, or hold a bitmap's address */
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
    UBYTE       *pixels;        /* the pixels AROS draws, in fast RAM (the base class's buffer) */
    UBYTE       *chip;          /* only for an Iris that can't read main memory: a copy in chip RAM */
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
    OOP_Object  *pixfmt;
};

struct IrisGfxMemBMData
{
    UBYTE       *pixels;        /* the base class's buffer; NULL: nothing Bella could use */
    ULONG       bytesperrow, size;
    UBYTE       bytesperpix;
    UBYTE       foreign;        /* the memory is somebody else's: they may use it at any time */
    OOP_Object  *pixfmt;
};

/* What Bella has to know of a bitmap */
struct BellaBitMap
{
    UBYTE       *pixels;
    ULONG       bytesperrow, bytesperpix;
    ULONG       size;           /* of the memory the pixels are in; 0: not the driver's own */
    OOP_Object  *pixfmt;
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
void IrisUpdateRect(struct IrisGfxBitMapData *data, LONG x, LONG y, LONG w, LONG h);
/* irisgfx_bella.c: TRUE if she has drawn it */
BOOL BellaPresent(void);
BOOL BellaMixes(void);
/* Around everything the CPU does to a bitmap's pixels: Bella has finished, and waits for nobody meanwhile */
void CPUDraws(struct IrisGfx_staticdata *xsd);
void CPUDrawn(struct IrisGfx_staticdata *xsd);
BOOL BellaFillRect(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_DrawRect *msg);
BOOL BellaPutTemplate(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_PutTemplate *msg);
BOOL BellaPutPattern(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_PutPattern *msg);
BOOL BellaPutImage(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_PutImage *msg);
BOOL BellaPutAlphaImage(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_PutAlphaImage *msg);
BOOL BellaPutAlphaTemplate(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_PutAlphaTemplate *msg);
/* irisgfx_hiddclass.c */
void IrisPlaceCursor(struct IrisGfx_staticdata *xsd);

#endif /* IRISGFX_INTERN_H */
