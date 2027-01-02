/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Bella, the Mirage 2000's blitter: the drawing she does for AROS.

    Bella fills and copies rectangles in main memory, 16 bytes at a time: with
    one colour, from another bitmap, through a mask (icons, text), with a small
    pattern; she mixes see-through pictures and smooth text with what's there. Each function here looks at a piece of drawing and gives it to her,
    or answers FALSE: then the caller lets the base class draw it with the CPU.
    That's the case for what she can't do (drawing modes that invert what's
    there, other pixel formats), and for pieces so small that telling her would
    take longer than drawing them.

    The CPU's data cache is between the two. What she reads has to be written
    back to memory first; and nothing of what she writes may be in the cache,
    or the CPU would go on seeing the old pixels, and could write them back
    over hers. The first and last cache lines of a row also hold pixels next to
    the rectangle, which another task may be drawing: "Side by side" below says
    when the CPU may go on while she works.
*/

#define DEBUG 0
#include <aros/debug.h>

#include <proto/exec.h>
#include <proto/oop.h>
#include <hidd/gfx.h>
#include <oop/oop.h>

#include "irisgfx_intern.h"

#include LC_LIBDEFS_FILE

/* From which size on is she faster than the CPU? Measured on the board, each drawing at another place
   (the Mirage 2000 project's sw/boardtests/smallops and mixcheck; 2027-01-01). What a fill costs the CPU are
   the cache lines it has to fetch, 0.35 us each, more than the pixels: 8 x 8 pixels 9.3 us, she 6.6; a line of
   50 pixels down 20 us, she 10.5, but across both 6. Through a mask the CPU looks at every pixel. */
#define BELLA_MIN_FILL      12              /* cache lines */
#define BELLA_MIN_COPY      48              /* pixels, as all the following */
#define BELLA_MIN_STENCIL   128
#define BELLA_MIN_CUTOUT    16
#define BELLA_MIN_MIX       40              /* see-through pictures */
#define BELLA_MIN_SMOOTH    16              /* smooth text */
#define BELLA_MIN_REORDER   80              /* pictures with their bytes in another order */

#define BELLA_LINE_BYTES    4096            /* what she copies while the beam draws a line (14.8 us); measured: 4500 */
#define BELLA_MAX_ROW       8000            /* bytes */
#define BELLA_MAX_MIX       1920            /* pixels in a row */

static inline void bella_write(ULONG reg, ULONG value)
{
    *(volatile ULONG *)(BELLA_REGS + reg) = value;
}

static inline ULONG bella_read(ULONG reg)
{
    return *(volatile ULONG *)(BELLA_REGS + reg);
}

/* Is she there? (Older designs read 0 where nobody lives.) */
BOOL BellaPresent(void)
{
    return bella_read(BELLA_ID) == BELLA_ID_VALUE;
}

/* The first one couldn't mix. */
BOOL BellaMixes(void)
{
    return bella_read(BELLA_CAN) & 1;
}

/* A rectangle in main memory: rows of `bytes`, from the top */
struct area
{
    ULONG   at;
    LONG    stride;
    ULONG   bytes, rows;
};

static inline ULONG area_lines(const struct area *a)
{
    return ((a->at & (DCACHE_LINE - 1)) + a->bytes + DCACHE_LINE - 1) / DCACHE_LINE * a->rows;
}

static BOOL area_ok(const struct area *a)
{
    ULONG size = (ULONG)a->stride * (a->rows - 1) + a->bytes;

    return a->stride > 0 && a->stride < 32768 && a->bytes <= BELLA_MAX_ROW &&
           a->at < BELLA_MEMORY && size < BELLA_MEMORY && a->at + size <= BELLA_MEMORY;
}

/* Written back: what she reads is in memory */
static void area_clean(const struct area *a)
{
    ULONG at = a->at, rows = a->rows, line;

    for (; rows; rows--, at += a->stride)
        for (line = at & ~(ULONG)(DCACHE_LINE - 1); line < at + a->bytes; line += DCACHE_LINE)
            dcache_line(line, CCTL_L1D_VA_WB);
}

/* Nothing of what she writes may stay in the cache. `whole`: she writes all of the rectangle's pixels; then a
   line that's all hers is just forgotten. One with other pixels in it, too, is written back before, in two
   steps: the one command for both (VA_WBINVAL) sometimes leaves a changed line as it is, if the cache has
   other changed ones in the same place (sw/boardtests/stale: 1 in 35), and it would be written over her
   pixels later. A line that has just been written back is always forgotten. */
static void area_forget(const struct area *a, BOOL whole)
{
    ULONG at = a->at, rows = a->rows, line;

    for (; rows; rows--, at += a->stride)
        for (line = at & ~(ULONG)(DCACHE_LINE - 1); line < at + a->bytes; line += DCACHE_LINE)
        {
            if (whole && line >= at && line + DCACHE_LINE <= at + a->bytes)
                dcache_line(line, CCTL_L1D_VA_INVAL);
            else
            {
                dcache_line(line, CCTL_L1D_VA_WB);
                dcache_line(line, CCTL_L1D_VA_WBINVAL);
            }
        }
}

/* Has it all arrived? The last line written back can stay in the CPU for a microsecond and more. A `fence`
   sees to it, but on the A25 it empties the whole data cache: the CPU, which goes on while she works, would
   read everything again (0.2 us for 32 bytes). So: a line of our own is written back after all the others,
   and read again. There's one road to memory; when the answer comes, all of them are there
   (sw/boardtests/barriercheck). Forbid() is on. */
static ULONG own_line[2 * DCACHE_LINE / sizeof(ULONG)];

static inline void cache_arrived(void)
{
    volatile ULONG *own = (volatile ULONG *)(((ULONG)own_line + DCACHE_LINE - 1) & ~(ULONG)(DCACHE_LINE - 1));

    *own = *own + 1;
    dcache_line((ULONG)own, CCTL_L1D_VA_WB);
    dcache_line((ULONG)own, CCTL_L1D_VA_WBINVAL);
    (void)*own;
}

/* Get the cache out of her way: what she reads written back, then `dst` forgotten (they may overlap).
   A command costs 26 ns, whether the line is there or not. Writing back the whole cache takes 1.3 us and
   what it has to write; forgetting all of it costs more: the CPU reads again what it needs. */
static void cache_ready(const struct area *dst, const struct area *src, const struct area *mask, BOOL whole)
{
    if (area_lines(dst) >= DCACHE_SIZE / DCACHE_LINE)
    {
        dcache_clean_forget_all();              /* more lines than the cache has */
        __asm__ volatile("fence" : : : "memory");
        return;
    }
    if ((src ? area_lines(src) : 0) + (mask ? area_lines(mask) : 0) >= DCACHE_CLEAN_ALL)
        dcache_clean_all();
    else
    {
        if (src)
            area_clean(src);
        if (mask)
            area_clean(mask);
    }
    area_forget(dst, whole);
    cache_arrived();
}

static inline ULONG log2_bytes(ULONG bytesperpix)
{
    return bytesperpix == 4 ? 2 : bytesperpix == 2 ? 1 : 0;
}

/* A pixel value, repeated to 32 bits */
static inline ULONG spread(ULONG pixel, ULONG bytesperpix)
{
    if (bytesperpix == 1)
        return (pixel & 0xFF) * 0x01010101UL;
    if (bytesperpix == 2)
        return (pixel & 0xFFFF) * 0x00010001UL;
    return pixel;
}

/* A mask, where she can read it. AROS has many in chip RAM, as the Amiga's blitter wants
   them; she reaches main memory only (so far). Such a mask is copied. (The CPU reads
   chip RAM slowly, 0.5 us for 4 bytes, but drawing through the mask it would too.)
   With what mask_done() has to free: 0 nothing. */
static BOOL mask_ready(struct area *m, const UBYTE *mask, ULONG bpr, ULONG maskx, ULONG w, ULONG h, ULONG *freesize)
{
    ULONG first, words, row, i, *copy;

    *freesize = 0;
    m->at     = (ULONG)mask + (maskx >> 3);
    m->stride = bpr;
    m->bytes  = (w + (maskx & 7) + 7) >> 3;
    m->rows   = h;
    if (area_ok(m))
        return TRUE;
    if (m->at < IRIS_CHIPRAM_BASE || m->at - IRIS_CHIPRAM_BASE >= IRIS_CHIPRAM_SIZE || (LONG)bpr <= 0)
        return FALSE;

    first = m->at & 3;
    words = (first + m->bytes + 3) >> 2;
    if (!(copy = AllocMem(words * 4 * h, MEMF_FAST)))
        return FALSE;
    *freesize = words * 4 * h;
    if (bpr & 3)
    {
        /* (the rows start differently in their words: a byte at a time) */
        for (row = 0; row < h; row++)
            for (i = 0; i < m->bytes; i++)
                ((UBYTE *)copy)[row * words * 4 + first + i] = ((const UBYTE *)m->at)[row * bpr + i];
    }
    else
        for (row = 0; row < h; row++)
        {
            const ULONG *from = (const ULONG *)(m->at - first + row * bpr);

            for (i = 0; i < words; i++)
                copy[row * words + i] = from[i];
        }
    m->at     = (ULONG)copy + first;
    m->stride = words * 4;
    return TRUE;
}

static inline void mask_done(const struct area *m, ULONG freesize)
{
    if (freesize)
        FreeMem((APTR)(m->at & ~3UL), freesize);
}

/* ---------------------------------------------------------------- */
/* Side by side                                                      */
/* ---------------------------------------------------------------- */

/* The CPU gives her a job and goes on. While she works, neither the pixels she reads nor those she
   writes may get into the cache: the CPU would see old ones, or write them back over hers. So:
     - everything the CPU does to a bitmap is between CPUDraws(), which waits for her, and CPUDrawn();
       while anybody is between the two (a task can be interrupted there), and as long as a program
       holds a bitmap's address, the one who gives her a job waits for it: nobody else runs (Forbid());
     - so he does when she writes into a cache line that isn't all the bitmap's own (job_alone());
     - what isn't a bitmap of ours (a program's picture, a mask) may be freed or written as soon as
       we return: wait, too;
     - a bitmap is freed when she's done.
   `jobs` and `jobsdone` only change under Forbid(). */

static void jobs_done(struct IrisGfx_staticdata *xsd)
{
    if (xsd->jobs != xsd->jobsdone)
    {
        ULONG st;

        do
            st = bella_read(BELLA_STATUS);
        while ((st & BELLA_BUSY) || BELLA_FREE(st) != BELLA_PLACES);
        xsd->jobsdone = xsd->jobs;
    }
}

void CPUDraws(struct IrisGfx_staticdata *xsd)
{
    Forbid();
    jobs_done(xsd);
    xsd->cpudraws++;
    Permit();
}

void CPUDrawn(struct IrisGfx_staticdata *xsd)
{
    Forbid();
    xsd->cpudraws--;
    Permit();
}

/* Before a job's first word: a free place in her queue (Forbid() is on) */
static void job_place(struct IrisGfx_staticdata *xsd)
{
    if (xsd->jobs - xsd->jobsdone >= BELLA_PLACES)
        while (BELLA_FREE(bella_read(BELLA_STATUS)) == 0) {}
}

/* Are all the cache lines she writes the bitmap's own? At its memory's ends there are others' data. */
static BOOL job_alone(const struct BellaBitMap *bm, const struct area *dst)
{
    ULONG from = (ULONG)bm->pixels, to = from + bm->size;
    ULONG end = dst->at + (ULONG)dst->stride * (dst->rows - 1) + dst->bytes;

    return bm->size && (dst->at & ~(ULONG)(DCACHE_LINE - 1)) >= from &&
           ((end + DCACHE_LINE - 1) & ~(ULONG)(DCACHE_LINE - 1)) <= to;
}

/* The job's last word: she starts. `alone`: nobody has to wait for her. (Forbid() is on.) */
static void job_go(struct IrisGfx_staticdata *xsd, ULONG go, BOOL alone)
{
    bella_write(BELLA_GO, go);
    xsd->jobs++;
    if (!alone || xsd->cpudraws)
        jobs_done(xsd);
}

/* ---------------------------------------------------------------- */
/* Whose pixels?                                                     */
/* ---------------------------------------------------------------- */

/* A chunky bitmap of another class */
static BOOL BellaAskBitMap(OOP_Class *cl, OOP_Object *o, struct BellaBitMap *bm)
{
    OOP_Object *pf = NULL;
    IPTR buffer = 0, bpr = 0, bpp = 0;

    OOP_GetAttr(o, aHidd_ChunkyBM_Buffer, &buffer);
    if (!buffer)
        return FALSE;
    OOP_GetAttr(o, aHidd_BitMap_BytesPerRow, &bpr);
    OOP_GetAttr(o, aHidd_BitMap_PixFmt, (IPTR *)&pf);
    if (!pf)
        return FALSE;
    OOP_GetAttr(pf, aHidd_PixFmt_BytesPerPixel, &bpp);
    if (bpp != 1 && bpp != 2 && bpp != 4)
        return FALSE;
    bm->pixels      = (UBYTE *)buffer;
    bm->bytesperrow = bpr;
    bm->bytesperpix = bpp;
    bm->size        = 0;
    bm->pixfmt      = pf;
    return TRUE;
}

/* Any chunky bitmap in main memory, a screen or not */
static BOOL BellaGetBitMap(OOP_Class *cl, OOP_Object *o, struct BellaBitMap *bm)
{
    struct IrisGfx_staticdata *xsd = XSD(cl);

    if (!xsd->bella || !o)
        return FALSE;
    if (OOP_OCLASS(o) == xsd->bmclass)
    {
        struct IrisGfxBitMapData *data = OOP_INST_DATA(xsd->bmclass, o);

        bm->pixels      = data->pixels;
        bm->bytesperrow = data->bytesperrow;
        bm->bytesperpix = data->bytesperpix;
        bm->size        = data->bytesperrow * data->height;
        bm->pixfmt      = data->pixfmt;
        return TRUE;
    }
    if (OOP_OCLASS(o) == xsd->membmclass)
    {
        struct IrisGfxMemBMData *data = OOP_INST_DATA(xsd->membmclass, o);

        bm->pixels      = data->pixels;
        bm->bytesperrow = data->bytesperrow;
        bm->bytesperpix = data->bytesperpix;
        bm->size        = data->foreign ? 0 : data->size;
        bm->pixfmt      = data->pixfmt;
        return data->pixels != NULL;
    }
    return BellaAskBitMap(cl, o, bm);
}

static BOOL bitmap_area(const struct BellaBitMap *bm, LONG x, LONG y, LONG w, LONG h, struct area *a)
{
    a->at     = (ULONG)bm->pixels + (ULONG)y * bm->bytesperrow + (ULONG)x * bm->bytesperpix;
    a->stride = bm->bytesperrow;
    a->bytes  = (ULONG)w * bm->bytesperpix;
    a->rows   = h;
    return x >= 0 && y >= 0 && w > 0 && h > 0 && w < 4096 && h < 4096 && area_ok(a);
}

/* Pixels of 32 bits in another order than a true-colour screen's (blue, green, red, nothing): which byte
   becomes a pixel's byte 0, 1, 2, 3 (bits 1:0, 3:2, 5:4, 7:6)? 0: not such a format. */
static ULONG byte_order(HIDDT_StdPixFmt fmt, BOOL *alpha)
{
    *alpha = fmt == vHidd_StdPixFmt_ARGB32 || fmt == vHidd_StdPixFmt_BGRA32 ||
             fmt == vHidd_StdPixFmt_RGBA32 || fmt == vHidd_StdPixFmt_ABGR32;
    switch (fmt)
    {
        case vHidd_StdPixFmt_BGRA32: case vHidd_StdPixFmt_BGR032: return 3 << 6 | 2 << 4 | 1 << 2 | 0;
        case vHidd_StdPixFmt_ARGB32: case vHidd_StdPixFmt_0RGB32: return 0 << 6 | 1 << 4 | 2 << 2 | 3;
        case vHidd_StdPixFmt_RGBA32: case vHidd_StdPixFmt_RGB032: return 3 << 6 | 0 << 4 | 1 << 2 | 2;
        case vHidd_StdPixFmt_ABGR32: case vHidd_StdPixFmt_0BGR32: return 0 << 6 | 3 << 4 | 2 << 2 | 1;
        default: return 0;
    }
}

static inline HIDDT_StdPixFmt std_format(const struct BellaBitMap *bm)
{
    return ((HIDDT_PixelFormat *)bm->pixfmt)->stdpixfmt;
}

/* A true-colour screen, or a bitmap like one: she can mix colours there */
static inline BOOL true_colour(const struct BellaBitMap *bm)
{
    return bm->bytesperpix == 4 && std_format(bm) == vHidd_StdPixFmt_BGR032;
}

/* ---------------------------------------------------------------- */
/* The drawing                                                       */
/* ---------------------------------------------------------------- */

static BOOL BellaFill(struct IrisGfx_staticdata *xsd, const struct BellaBitMap *bm, LONG x, LONG y, LONG w, LONG h, ULONG pixel)
{
    struct area dst;

    if (!bitmap_area(bm, x, y, w, h, &dst) || area_lines(&dst) < BELLA_MIN_FILL)
        return FALSE;

    Forbid();
    cache_ready(&dst, NULL, NULL, TRUE);
    job_place(xsd);
    bella_write(BELLA_DST, dst.at);
    bella_write(BELLA_STRIDES, dst.stride);
    bella_write(BELLA_SIZE, (ULONG)h << 16 | (ULONG)w);
    bella_write(BELLA_COLOR, spread(pixel, bm->bytesperpix));
    job_go(xsd, BELLA_GO_BYTES(log2_bytes(bm->bytesperpix)), job_alone(bm, &dst));
    Permit();
    return TRUE;
}

/* From one bitmap to another, or within one (overlapping, too); with a mask: only
   where it has a 1. Both have the same pixel format. */
static BOOL BellaCopy(struct IrisGfx_staticdata *xsd, const struct BellaBitMap *from, LONG sx, LONG sy, const struct BellaBitMap *to, LONG x, LONG y,
                      LONG w, LONG h, const UBYTE *mask, ULONG maskbpr, ULONG maskx)
{
    struct area src, dst, m;
    ULONG go = BELLA_GO_SOURCE | BELLA_GO_BYTES(log2_bytes(to->bytesperpix));
    ULONG src_at, dst_at, mask_at = 0, freesize = 0;
    LONG src_by, dst_by, mask_by = 0;

    if (w * h < (mask ? BELLA_MIN_CUTOUT : BELLA_MIN_COPY) ||
        !bitmap_area(from, sx, sy, w, h, &src) || !bitmap_area(to, x, y, w, h, &dst))
        return FALSE;
    if (mask)
    {
        if (!mask_ready(&m, mask, maskbpr, maskx, w, h, &freesize))
            return FALSE;
        go |= BELLA_GO_MASK;
        mask_at = m.at;
        mask_by = m.stride;
    }

    /* From the top, as the beam goes; only if it moves down over itself, the last row goes
       first. Within a row she reads before she writes. */
    src_at = src.at;
    dst_at = dst.at;
    src_by = src.stride;
    dst_by = dst.stride;
    if (from->pixels == to->pixels && y > sy && y < sy + h)
    {
        src_at += src_by * (h - 1);
        dst_at += dst_by * (h - 1);
        mask_at += mask_by * (h - 1);
        src_by = -src_by;
        dst_by = -dst_by;
        mask_by = -mask_by;
    }

    Forbid();
    cache_ready(&dst, &src, mask ? &m : NULL, !mask);
    job_place(xsd);
    bella_write(BELLA_DST, dst_at);
    bella_write(BELLA_STRIDES, (ULONG)src_by << 16 | ((ULONG)dst_by & 0xFFFF));
    bella_write(BELLA_SIZE, (ULONG)h << 16 | (ULONG)w);
    bella_write(BELLA_SRC, src_at);
    if (mask)
    {
        bella_write(BELLA_MASK, mask_at);
        bella_write(BELLA_MASKING, (maskx & 7) << 16 | ((ULONG)mask_by & 0xFFFF));
    }
    job_go(xsd, go, from->size && !mask && job_alone(to, &dst));
    Permit();
    mask_done(&m, freesize);
    return TRUE;
}

/* Pixels of 32 bits in any order, to a true-colour bitmap; `mix`: with what's there, by each pixel's
   alpha (`alpha`: the source has one) and the opacity of all. They don't overlap. `keeps`: the
   source is a bitmap of ours, and stays as it is until she's done. */
static BOOL BellaPicture(struct IrisGfx_staticdata *xsd, const UBYTE *pixels, LONG modulo, BOOL keeps, ULONG order, BOOL mix, BOOL alpha, ULONG opacity,
                         const struct BellaBitMap *to, LONG x, LONG y, LONG w, LONG h)
{
    struct area src, dst;

    src.at     = (ULONG)pixels;
    src.stride = modulo;
    src.bytes  = (ULONG)w * 4;
    src.rows   = h;
    if (w > BELLA_MAX_MIX || !bitmap_area(to, x, y, w, h, &dst) || !area_ok(&src))
        return FALSE;

    Forbid();
    cache_ready(&dst, &src, NULL, !mix);
    job_place(xsd);
    bella_write(BELLA_DST, dst.at);
    bella_write(BELLA_STRIDES, (ULONG)src.stride << 16 | dst.stride);
    bella_write(BELLA_SIZE, (ULONG)h << 16 | (ULONG)w);
    bella_write(BELLA_SRC, src.at);
    bella_write(BELLA_BLEND, BELLA_BLEND_ORDER(order) | (alpha ? BELLA_BLEND_ALPHA : 0) | opacity);
    job_go(xsd, BELLA_GO_SOURCE | BELLA_GO_REORDER | BELLA_GO_BYTES(2) | (mix ? BELLA_GO_MIX : 0), keeps && job_alone(to, &dst));
    Permit();
    return TRUE;
}

/* Some rows, however small (the caller has checked them; they don't overlap) */
static void copy_rows(struct IrisGfx_staticdata *xsd, const struct BellaBitMap *from, LONG sx, LONG sy, const struct BellaBitMap *to, LONG x, LONG y, LONG w, LONG h)
{
    struct area src, dst;

    if (!bitmap_area(from, sx, sy, w, h, &src) || !bitmap_area(to, x, y, w, h, &dst))
        return;                                     /* (can't be: they are parts of what was checked) */
    cache_ready(&dst, &src, NULL, TRUE);
    job_place(xsd);
    bella_write(BELLA_DST, dst.at);
    bella_write(BELLA_STRIDES, (ULONG)src.stride << 16 | dst.stride);
    bella_write(BELLA_SIZE, (ULONG)h << 16 | (ULONG)w);
    bella_write(BELLA_SRC, src.at);
    job_go(xsd, BELLA_GO_SOURCE | BELLA_GO_BYTES(log2_bytes(to->bytesperpix)), FALSE);
}

/* A part of the screen on show is about to be copied over itself, and the beam is in its last
   lines: a copy started now would catch up with it, and the picture show the upper part in its old
   place, the lower in the new one. Wait the moment (at most BEAM_PATIENCE lines) until it can't.
   From the top it may start behind the beam, if it takes longer than the beam does for the rest. */
#define BEAM_PATIENCE       128             /* lines of the picture: 1.9 ms */

static void beam_leaves(struct IrisGfx_staticdata *xsd, const struct BellaBitMap *bm, struct IrisGfxBitMapData *shown, LONG sy, LONG y, LONG w, LONG h)
{
    ULONG scale = shown->scaley, origin = iris_read(IRIS_POS) >> 16 & 0x7FF, first, last, rest = 0, beam;

    /* This job is to start at once: not behind others */
    Forbid();
    jobs_done(xsd);
    Permit();
    first = origin + (y < sy ? y : sy) * scale;
    last  = origin + ((y > sy ? y : sy) + h) * scale;
    if (last > IRIS_HEIGHT)
        last = IRIS_HEIGHT;
    if (y <= sy)
        rest = (ULONG)w * h * bm->bytesperpix / BELLA_LINE_BYTES / 2;   /* (half: to be safe) */
    beam = iris_read(IRIS_BEAM) >> 16 & 0x7FF;
    if (beam < first || beam + rest >= last || last - rest - beam > BEAM_PATIENCE)
        return;
    do
        beam = iris_read(IRIS_BEAM) >> 16 & 0x7FF;
    while (beam >= first && beam + rest < last);
}

/* A window on show that moves down over itself, and the beam is on its way to it: copied from
   the bottom, it would meet the beam, and be seen half here, half there. So it's done from the
   top and stays ahead of the beam (it's more than twice as fast), by way of two buffers: each
   holds the rows that the one before is about to be written over.
   FALSE: no need, or no use (the beam is on it already). */
static BOOL BellaMoveDown(struct IrisGfx_staticdata *xsd, const struct BellaBitMap *bm, struct IrisGfxBitMapData *shown,
                          LONG sx, LONG sy, LONG x, LONG y, LONG w, LONG h)
{
    ULONG rowbytes = (w * bm->bytesperpix + 63) & ~31UL, size, scale = shown->scaley, beam, first, last, away, takes;
    LONG by = y - sy, rows = by < 16 ? 16 : by, row, n, next;
    struct BellaBitMap keep[2];
    UBYTE *mem;
    int k = 0;

    if (by <= 0 || by >= h || x >= sx + w || sx >= x + w)
        return FALSE;
    beam  = (iris_read(IRIS_BEAM) >> 16) & 0x7FF;
    first = (iris_read(IRIS_POS) >> 16 & 0x7FF) + sy * scale;
    last  = first + (h + by) * scale;
    takes = (ULONG)w * h * bm->bytesperpix / BELLA_LINE_BYTES + 8;          /* in lines of the picture */
    away  = first >= beam ? first - beam : first + IRIS_LINES - beam;
    if ((beam >= first && beam <= last) || away > takes || 2 * takes > away + last - first)
        return FALSE;

    size = 2 * rows * rowbytes + 32;
    if (!(mem = AllocMem(size, MEMF_FAST)))
        return FALSE;
    keep[0] = *bm;
    keep[0].pixels = (UBYTE *)(((ULONG)mem + 31) & ~31UL);
    keep[0].bytesperrow = rowbytes;
    keep[1] = keep[0];
    keep[1].pixels += rows * rowbytes;

    Forbid();
    n = rows < h ? rows : h;
    copy_rows(xsd, bm, sx, sy, &keep[0], 0, 0, w, n);
    for (row = 0; row < h; row += rows, k ^= 1, n = next)
    {
        next = h - row - rows;
        if (next > rows)
            next = rows;
        if (next > 0)
            copy_rows(xsd, bm, sx, sy + row + rows, &keep[k ^ 1], 0, 0, w, next);
        copy_rows(xsd, &keep[k], 0, 0, bm, x, y + row, w, n);
    }
    Permit();
    FreeMem(mem, size);
    return TRUE;
}

/* One or two colours through a mask in memory: text, icons of one colour */
static BOOL BellaTemplate(struct IrisGfx_staticdata *xsd, const struct BellaBitMap *bm, LONG x, LONG y, LONG w, LONG h, const UBYTE *mask,
                          ULONG maskbpr, ULONG maskx, BOOL invert, BOOL opaque, ULONG fg, ULONG bg)
{
    struct area dst, m;
    ULONG freesize;

    if (!bitmap_area(bm, x, y, w, h, &dst) || !mask_ready(&m, mask, maskbpr, maskx, w, h, &freesize))
        return FALSE;

    Forbid();
    cache_ready(&dst, NULL, &m, FALSE);
    job_place(xsd);
    bella_write(BELLA_DST, dst.at);
    bella_write(BELLA_STRIDES, dst.stride);
    bella_write(BELLA_SIZE, (ULONG)h << 16 | (ULONG)w);
    bella_write(BELLA_COLOR, spread(fg, bm->bytesperpix));
    if (opaque)
        bella_write(BELLA_BACK, spread(bg, bm->bytesperpix));
    bella_write(BELLA_MASK, m.at);
    bella_write(BELLA_MASKING, (maskx & 7) << 16 | m.stride);
    job_go(xsd, BELLA_GO_MASK | BELLA_GO_BYTES(log2_bytes(bm->bytesperpix)) |
                (invert ? BELLA_GO_INVERT : 0) | (opaque ? BELLA_GO_OPAQUE : 0), FALSE);
    Permit();
    mask_done(&m, freesize);
    return TRUE;
}

/* A colour through a mask of one byte a pixel, its alpha: smooth text, soft shadows. Mixed with what's
   there, or with a second colour. */
static BOOL BellaAlphaTemplate(struct IrisGfx_staticdata *xsd, const struct BellaBitMap *bm, LONG x, LONG y, LONG w, LONG h, const UBYTE *mask,
                               ULONG modulo, BOOL invert, BOOL opaque, ULONG fg, ULONG bg)
{
    struct area dst, m;
    ULONG freesize;

    if (w > BELLA_MAX_MIX || !bitmap_area(bm, x, y, w, h, &dst) || !mask_ready(&m, mask, modulo, 0, w * 8, h, &freesize))
        return FALSE;

    Forbid();
    cache_ready(&dst, NULL, &m, FALSE);
    job_place(xsd);
    bella_write(BELLA_DST, dst.at);
    bella_write(BELLA_STRIDES, dst.stride);
    bella_write(BELLA_SIZE, (ULONG)h << 16 | (ULONG)w);
    bella_write(BELLA_COLOR, fg);
    if (opaque)
        bella_write(BELLA_BACK, bg);
    bella_write(BELLA_MASK, m.at);
    bella_write(BELLA_MASKING, m.stride);
    bella_write(BELLA_BLEND, 255);
    job_go(xsd, BELLA_GO_ALPHAMASK | BELLA_GO_MIX | BELLA_GO_BYTES(2) |
                (invert ? BELLA_GO_INVERT : 0) | (opaque ? BELLA_GO_OPAQUE : 0), FALSE);
    Permit();
    mask_done(&m, freesize);
    return TRUE;
}

/* A pattern of 1, 2, 4 or 8 rows of 16 pixels (each a big-endian word) */
static BOOL BellaPattern(struct IrisGfx_staticdata *xsd, const struct BellaBitMap *bm, LONG x, LONG y, LONG w, LONG h, const UBYTE *pattern,
                         ULONG patx, ULONG paty, ULONG rows, BOOL invert, BOOL opaque, ULONG fg, ULONG bg)
{
    struct area dst;
    ULONG log2rows, i, row[8];

    for (log2rows = 0; log2rows < 4 && (1UL << log2rows) != rows; log2rows++) {}
    if (log2rows == 4 || !bitmap_area(bm, x, y, w, h, &dst))
        return FALSE;
    for (i = 0; i < 8; i++)
    {
        const UBYTE *p = pattern + 2 * (i & (rows - 1));

        row[i] = (ULONG)p[0] << 8 | p[1];
    }

    Forbid();
    cache_ready(&dst, NULL, NULL, FALSE);
    job_place(xsd);
    bella_write(BELLA_DST, dst.at);
    bella_write(BELLA_STRIDES, dst.stride);
    bella_write(BELLA_SIZE, (ULONG)h << 16 | (ULONG)w);
    bella_write(BELLA_COLOR, spread(fg, bm->bytesperpix));
    if (opaque)
        bella_write(BELLA_BACK, spread(bg, bm->bytesperpix));
    bella_write(BELLA_MASKING, log2rows << 24 | (paty & (rows - 1)) << 20 | (patx & 15) << 16);
    for (i = 0; i < 4; i++)
        bella_write(BELLA_PATTERN(i), row[2 * i + 1] << 16 | row[2 * i]);
    job_go(xsd, BELLA_GO_PATTERN | BELLA_GO_BYTES(log2_bytes(bm->bytesperpix)) |
                (invert ? BELLA_GO_INVERT : 0) | (opaque ? BELLA_GO_OPAQUE : 0), job_alone(bm, &dst));
    Permit();
    return TRUE;
}

/* ---------------------------------------------------------------- */
/* A bitmap's methods, for screens and for the ones in memory        */
/* ---------------------------------------------------------------- */

BOOL BellaFillRect(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_DrawRect *msg)
{
    struct BellaBitMap bm;
    LONG w = msg->maxX - msg->minX + 1, h = msg->maxY - msg->minY + 1;

    return GC_DRMD(msg->gc) == vHidd_GC_DrawMode_Copy && w > 0 && h > 0 &&
           BellaGetBitMap(cl, o, &bm) && BellaFill(XSD(cl), &bm, msg->minX, msg->minY, w, h, GC_FG(msg->gc));
}

/* What a mask or a pattern draws: as in the base class's PutMemTemplate and PutMemPattern.
   FALSE: it inverts what's there. */
static BOOL two_colours(OOP_Object *gc, BOOL *invert, BOOL *opaque)
{
    *opaque = GC_COLEXP(gc) != vHidd_GC_ColExp_Transparent;
    return !*opaque || GC_DRMD(gc) != vHidd_GC_DrawMode_Invert;
}

BOOL BellaPutTemplate(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_PutTemplate *msg)
{
    struct BellaBitMap bm;
    BOOL invert = msg->inverttemplate, opaque;

    return msg->width > 0 && msg->height > 0 && msg->width * msg->height >= BELLA_MIN_STENCIL && msg->srcx >= 0 &&
           two_colours(msg->gc, &invert, &opaque) && BellaGetBitMap(cl, o, &bm) &&
           BellaTemplate(XSD(cl), &bm, msg->x, msg->y, msg->width, msg->height, msg->masktemplate, msg->modulo, msg->srcx,
                         invert, opaque, GC_FG(msg->gc), GC_BG(msg->gc));
}

BOOL BellaPutPattern(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_PutPattern *msg)
{
    struct BellaBitMap bm;
    BOOL invert = msg->invertpattern, opaque;

    return !msg->mask && msg->patterndepth <= 1 && msg->width > 0 && msg->height > 0 &&
           msg->width * msg->height >= BELLA_MIN_STENCIL && msg->patternsrcx >= 0 && msg->patternsrcy >= 0 &&
           two_colours(msg->gc, &invert, &opaque) && BellaGetBitMap(cl, o, &bm) &&
           BellaPattern(XSD(cl), &bm, msg->x, msg->y, msg->width, msg->height, msg->pattern, msg->patternsrcx, msg->patternsrcy,
                        msg->patternheight, invert, opaque, GC_FG(msg->gc), GC_BG(msg->gc));
}

/* Pixels a program has in memory, in the bitmap's own format or another one with 32 bits */
BOOL BellaPutImage(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_PutImage *msg)
{
    struct BellaBitMap bm, image;

    if (msg->width * msg->height < BELLA_MIN_COPY || !BellaGetBitMap(cl, o, &bm))
        return FALSE;
    if (msg->pixFmt != vHidd_StdPixFmt_Native && !(msg->pixFmt == vHidd_StdPixFmt_Native32 && bm.bytesperpix == 4))
    {
        BOOL alpha;
        ULONG order = byte_order(msg->pixFmt, &alpha);

        return order && XSD(cl)->bellamix && true_colour(&bm) && msg->width * msg->height >= BELLA_MIN_REORDER &&
               BellaPicture(XSD(cl), msg->pixels, msg->modulo, FALSE, order, FALSE, FALSE, 255,
                            &bm, msg->x, msg->y, msg->width, msg->height);
    }
    image = bm;
    image.pixels = msg->pixels;
    image.bytesperrow = msg->modulo;
    image.size = 0;                                 /* (the program's: it may be gone when we return) */
    return BellaCopy(XSD(cl), &image, 0, 0, &bm, msg->x, msg->y, msg->width, msg->height, NULL, 0, 0);
}

/* A see-through picture: the bytes alpha, red, green, blue for each pixel */
BOOL BellaPutAlphaImage(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_PutAlphaImage *msg)
{
    struct BellaBitMap bm;
    BOOL alpha;

    return XSD(cl)->bellamix && msg->width > 0 && msg->height > 0 && msg->width * msg->height >= BELLA_MIN_MIX &&
           BellaGetBitMap(cl, o, &bm) && true_colour(&bm) &&
           BellaPicture(XSD(cl), msg->pixels, msg->modulo, FALSE, byte_order(vHidd_StdPixFmt_ARGB32, &alpha), TRUE, TRUE, 255,
                        &bm, msg->x, msg->y, msg->width, msg->height);
}

/* Smooth text. (A third drawing mode, as in two_colours(), inverts what's there.) */
BOOL BellaPutAlphaTemplate(OOP_Class *cl, OOP_Object *o, struct pHidd_BitMap_PutAlphaTemplate *msg)
{
    struct BellaBitMap bm;
    BOOL invert, opaque;

    return XSD(cl)->bellamix && msg->width > 0 && msg->height > 0 && msg->width * msg->height >= BELLA_MIN_SMOOTH &&
           two_colours(msg->gc, &invert, &opaque) && BellaGetBitMap(cl, o, &bm) && true_colour(&bm) &&
           BellaAlphaTemplate(XSD(cl), &bm, msg->x, msg->y, msg->width, msg->height, msg->alpha, msg->modulo,
                              msg->invertalpha, opaque, GC_FG(msg->gc), GC_BG(msg->gc));
}

/* ---------------------------------------------------------------- */
/* The driver's methods: from bitmap to bitmap                       */
/* ---------------------------------------------------------------- */

VOID IrisGfx__Hidd_Gfx__CopyBox(OOP_Class *cl, OOP_Object *o, struct pHidd_Gfx_CopyBox *msg)
{
    struct BellaBitMap from, to;

    if (GC_DRMD(msg->gc) == vHidd_GC_DrawMode_Copy && (LONG)msg->width * msg->height >= BELLA_MIN_COPY &&
        BellaGetBitMap(cl, msg->src, &from) && BellaGetBitMap(cl, msg->dest, &to) && from.pixfmt == to.pixfmt)
    {
        struct area a, b;

        if (msg->src == msg->dest && msg->src == XSD(cl)->visible &&
            bitmap_area(&from, msg->srcX, msg->srcY, msg->width, msg->height, &a) &&
            bitmap_area(&to, msg->destX, msg->destY, msg->width, msg->height, &b))
        {
            struct IrisGfxBitMapData *shown = OOP_INST_DATA(XSD(cl)->bmclass, msg->dest);

            beam_leaves(XSD(cl), &to, shown, msg->srcY, msg->destY, msg->width, msg->height);
            if (msg->destY > msg->srcY &&
                BellaMoveDown(XSD(cl), &to, shown, msg->srcX, msg->srcY, msg->destX, msg->destY, msg->width, msg->height))
                return;
        }
        if (BellaCopy(XSD(cl), &from, msg->srcX, msg->srcY, &to, msg->destX, msg->destY, msg->width, msg->height, NULL, 0, 0))
            return;
    }
    CPUDraws(XSD(cl));
    OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
    CPUDrawn(XSD(cl));
}

IPTR IrisGfx__Hidd_Gfx__CopyBoxMasked(OOP_Class *cl, OOP_Object *o, struct pHidd_Gfx_CopyBoxMasked *msg)
{
    struct BellaBitMap from, to;
    HIDDT_DrawMode mode = GC_DRMD(msg->gc);
    IPTR done;

    if ((mode == vHidd_GC_DrawMode_Copy || mode == vHidd_GC_DrawMode_Or) && msg->mask &&
        (LONG)msg->width * msg->height >= BELLA_MIN_CUTOUT &&
        BellaGetBitMap(cl, msg->src, &from) && BellaGetBitMap(cl, msg->dest, &to) && from.pixfmt == to.pixfmt)
    {
        /* The mask is a plane as wide as the source bitmap (as in the base class) */
        IPTR width = 0, align = 0;

        OOP_GetAttr(msg->src, aHidd_BitMap_Width, &width);
        OOP_GetAttr(msg->src, aHidd_BitMap_Align, &align);
        if (align)
            width = (width + align - 1) & ~(align - 1);
        width >>= 3;
        if (BellaCopy(XSD(cl), &from, msg->srcX, msg->srcY, &to, msg->destX, msg->destY, msg->width, msg->height,
                      (const UBYTE *)msg->mask + msg->srcY * width, width, msg->srcX))
            return TRUE;
    }
    CPUDraws(XSD(cl));
    done = OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
    CPUDrawn(XSD(cl));
    return done;
}

/* A see-through bitmap onto another one */
VOID IrisGfx__Hidd_Gfx__CopyBoxAlpha(OOP_Class *cl, OOP_Object *o, struct pHidd_Gfx_CopyBoxAlpha *msg)
{
    struct BellaBitMap from, to;
    struct area src;
    ULONG order;
    BOOL alpha;

    if (XSD(cl)->bellamix && (LONG)msg->width * msg->height >= BELLA_MIN_MIX && msg->opacity &&
        BellaGetBitMap(cl, msg->src, &from) && BellaGetBitMap(cl, msg->dest, &to) && from.pixels != to.pixels &&
        from.bytesperpix == 4 && true_colour(&to) && (order = byte_order(std_format(&from), &alpha)) &&
        bitmap_area(&from, msg->srcX, msg->srcY, msg->width, msg->height, &src) &&
        BellaPicture(XSD(cl), (const UBYTE *)src.at, src.stride, from.size != 0, order, TRUE, alpha, msg->opacity,
                     &to, msg->destX, msg->destY, msg->width, msg->height))
        return;
    CPUDraws(XSD(cl));
    OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
    CPUDrawn(XSD(cl));
}
