/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: MirageMark: how fast this machine draws, one number for each kind of
          drawing, to compare one build of its graphics chip with the next.

    MirageMark [QUIT] [QUICK] [TEST number]

    Everything is drawn with graphics.library, layers.library and
    cybergraphics.library into a window of a fixed size, so the numbers of
    different machines and screens can be compared. Every test runs for a second
    (QUICK: a quarter) and always draws the same things. The score is relative to
    `first`: 100 = the Mirage 2000 before it had a blitter. The total is the
    geometric mean, so that no test counts more than another.

    The results are shown in the window, and written to the shell; started from
    its icon: to RAM:MirageMark.txt. QUIT closes the window by itself. TEST runs
    only that test, and leaves what it drew in the window.
*/

#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/layers.h>
#include <proto/timer.h>
#include <proto/cybergraphics.h>

#include <cybergraphx/cybergraphics.h>
#include <devices/timer.h>
#include <graphics/gfxmacros.h>
#include <graphics/rpattr.h>
#include <intuition/intuition.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VERSION "1"
const TEXT version[] = "$VER: MirageMark " VERSION ".0 (30.12.2026)";

#define W       640             /* the inside of the window */
#define H       400
#define PLACES  1024            /* random places, the same ones every time */
#define PIC     128             /* the pictures' size */
#define ICON    48
#define MW      400             /* the window that moves */
#define MH      240

struct Device *TimerBase;
struct Library *CyberGfxBase;

static struct Screen *scr;
static struct Window *win, *moving;
static struct RastPort *rp;
static struct TextFont *font;
static struct BitMap *offscreen;
static struct TmpRas tmpras;
static struct AreaInfo area;
static UWORD area_buffer[5 * 8];
static PLANEPTR raster;
static UBYTE *mask;
static LONG mask_size;
static LONG X0, Y0;             /* the inside's corner */
static UWORD rx[PLACES], ry[PLACES];
static ULONG picture[PIC * PIC], glass[PIC * PIC];
static UBYTE *mem;
#define MEM     (512 * 1024)

/* A place where something w x h fits: it only depends on i */
#define PX(i, w) (X0 + rx[(i) % PLACES] * (W - (w)) / 65536)
#define PY(i, h) (Y0 + ry[(i) % PLACES] * (H - (h)) / 65536)

/* ------------------------------------------------------------------ the tests */

static void fill_large(ULONG i)
{
    LONG x = PX(i, 400), y = PY(i, 300);

    SetAPen(rp, i & 7);
    RectFill(rp, x, y, x + 399, y + 299);
}

static void fill_small(ULONG i)
{
    LONG x = PX(i, 16), y = PY(i, 16);

    SetAPen(rp, i & 7);
    RectFill(rp, x, y, x + 15, y + 15);
}

static void fill_pattern(ULONG i)
{
    static UWORD pattern[] = { 0xF0F0, 0x7878, 0x3C3C, 0x1E1E, 0x0F0F, 0x8787, 0xC3C3, 0xE1E1 };
    LONG x = PX(i, 200), y = PY(i, 150);

    SetAPen(rp, i & 7);
    SetBPen(rp, ~i & 7);
    SetAfPt(rp, pattern, 3);
    RectFill(rp, x, y, x + 199, y + 149);
    SetAfPt(rp, NULL, 0);
}

static void fill_triangle(ULONG i)
{
    LONG x = PX(i, 160), y = PY(i, 120);

    SetAPen(rp, i & 7);
    AreaMove(rp, x + (i * 37) % 160, y);
    AreaDraw(rp, x + 159, y + 60 + (i * 13) % 60);
    AreaDraw(rp, x, y + 119 - (i * 7) % 60);
    AreaEnd(rp);
}

static void lines(ULONG i)
{
    LONG x = PX(i, 200), y = PY(i, 200);

    SetAPen(rp, i & 7);
    Move(rp, x + ((i & 1) ? 0 : 199), y + (i * 29) % 200);
    Draw(rp, x + ((i & 1) ? 199 : 0), y + (i * 53) % 200);
}

static void circles(ULONG i)
{
    LONG r = 8 + i % 56;

    SetAPen(rp, i & 7);
    DrawEllipse(rp, PX(i, 128) + 64, PY(i, 128) + 64, r, r);
}

static void pixels(ULONG i)
{
    SetAPen(rp, i & 7);
    WritePixel(rp, PX(i, 1), PY(i, 1));
}

#define LINE "The quick brown fox jumps over the lazy dog: 0123456789 (64 ch.)"

static void text(ULONG i)
{
    SetABPenDrMd(rp, 1 + (i & 3), 0, JAM1);
    Move(rp, PX(i, 8 * 64), PY(i, 8) + 6);
    Text(rp, LINE, 64);
}

static void text_ground(ULONG i)
{
    SetABPenDrMd(rp, 1 + (i & 3), i & 7, JAM2);
    Move(rp, PX(i, 8 * 64), PY(i, 8) + 6);
    Text(rp, LINE, 64);
}

static void copy_screen(ULONG i)        /* there and back: up and to the left, down and to the right */
{
    LONG a = (i & 1) ? 24 : 40, b = (i & 1) ? 40 : 24;

    ClipBlit(rp, X0 + a, Y0 + a, rp, X0 + b, Y0 + b, 400, 300, 0xC0);
}

static void copy_memory(ULONG i)
{
    BltBitMapRastPort(offscreen, 0, 0, rp, PX(i, 200), PY(i, 150), 200, 150, 0xC0);
}

static void copy_mask(ULONG i)
{
    BltMaskBitMapRastPort(offscreen, 0, 0, rp, PX(i, ICON), PY(i, ICON), ICON, ICON, 0xE0, mask);
}

static void scroll(ULONG i)
{
    ScrollRaster(rp, 0, 8, X0, Y0, X0 + W - 1, Y0 + H - 1);
}

static void pictures(ULONG i)
{
    WritePixelArray(picture, 0, 0, PIC * 4, rp, PX(i, PIC), PY(i, PIC), PIC, PIC, RECTFMT_ARGB);
}

static void pictures_glass(ULONG i)
{
    WritePixelArrayAlpha(glass, 0, 0, PIC * 4, rp, PX(i, PIC), PY(i, PIC), PIC, PIC, 0xFFFFFFFF);
}

static void move_window(ULONG i)
{
    BOOL there = (i % 20) < 10;

    MoveLayer(0, moving->WLayer, there ? 12 : -12, there ? 6 : -6);
}

static struct Window *extra(LONG w, LONG h)
{
    return OpenWindowTags(NULL, WA_PubScreen, (IPTR)scr, WA_Left, win->LeftEdge + 40, WA_Top, win->TopEdge + 50,
        WA_Width, w, WA_Height, h, WA_Title, (IPTR)"A window", WA_DragBar, TRUE, WA_DepthGadget, TRUE,
        WA_CloseGadget, TRUE, WA_SizeGadget, TRUE, WA_MinWidth, 50, WA_MinHeight, 50, WA_SmartRefresh, TRUE,
        WA_Activate, FALSE, TAG_DONE);
}

static void open_window(ULONG i)
{
    struct Window *w = extra(300, 200);

    if (w)
        CloseWindow(w);
}

static void memory(ULONG i)
{
    CopyMem(mem, mem + MEM / 2, MEM / 2);
}

/*
 * `amount`: what one call draws, in the test's unit. `batch`: that many calls
 * between two looks at the clock. `first`: the result of the first board, 100
 * points (0: this machine isn't measured yet).
 */
static struct test
{
    const char *name, *unit;
    void (*draw)(ULONG i);
    double amount;
    UWORD batch;
    double first;
    double result;
} tests[] =
{
    { "Large rectangles",      "Mpixel/s",  fill_large,     400 * 300 / 1e6,      1, 18 },
    { "Small rectangles",      "1000/s",    fill_small,     1e-3,                50, 35.45 },
    { "Patterns",              "Mpixel/s",  fill_pattern,   200 * 150 / 1e6,      1, 17.28 },
    { "Filled triangles",      "a second",  fill_triangle,  1,                    2, 725 },
    { "Lines",                 "1000/s",    lines,          1e-3,                10, 11.81 },
    { "Circles",               "1000/s",    circles,        1e-3,                10, 8.39 },
    { "Single pixels",         "1000/s",    pixels,         1e-3,               100, 186.4 },
    { "Text",                  "1000 ch/s", text,           64e-3,                5, 206.9 },
    { "Text on a colour",      "1000 ch/s", text_ground,    64e-3,                5, 166.6 },
    { "Copies on the screen",  "Mpixel/s",  copy_screen,    400 * 300 / 1e6,      1, 13.68 },
    { "Copies from memory",    "Mpixel/s",  copy_memory,    200 * 150 / 1e6,      1, 10.57 },
    { "Cut-out images",        "a second",  copy_mask,      1,                    5, 880 },
    { "Scrolling",             "steps/s",   scroll,         1,                    1, 51 },
    { "True colour pictures",  "Mpixel/s",  pictures,       PIC * PIC / 1e6,      1, 11.18 },
    { "See-through pictures",  "Mpixel/s",  pictures_glass, PIC * PIC / 1e6,      1, 7.72 },
    { "Moving a window",       "steps/s",   move_window,    1,                   20, 138.6 },
    { "Opening a window",      "windows/s", open_window,    1,                    1, 39.6 },
};
#define TESTS   (sizeof(tests) / sizeof(tests[0]))

/* Only the CPU and its memory: told, but not part of the total */
static struct test cpu = { "(CPU: copying memory)", "MB/s", memory, MEM / 2 / 1048576.0, 1, 37.75 };

/* ------------------------------------------------------------- measuring them */

static double seconds(void)
{
    struct EClockVal t;
    ULONG rate = ReadEClock(&t);

    return (t.ev_hi * 4294967296.0 + t.ev_lo) / rate;
}

static void clear(void)
{
    SetABPenDrMd(rp, 1, 0, JAM2);
    EraseRect(rp, X0, Y0, X0 + W - 1, Y0 + H - 1);
}

static void run(struct test *t, double least)
{
    double from, now;
    ULONG i = 0, n;

    /* The clock may only move in steps (of 10 ms): start right at one */
    WaitBlit();
    now = seconds();
    while ((from = seconds()) == now)
        ;
    do {
        for (n = 0; n < t->batch; n++)
            t->draw(i++);
        WaitBlit();                     /* a blitter must be done, too */
        now = seconds();
    } while (now - from < least);
    t->result = i * t->amount / (now - from);
}

static LONG score(struct test *t)
{
    return t->first > 0 ? (LONG)(100 * t->result / t->first + 0.5) : 0;
}

/* ------------------------------------------------------------------ the window */

static BOOL prepare(void)
{
    struct TextAttr topaz = { "topaz.font", 8, FS_NORMAL, FPF_ROMFONT };
    ULONG r = 1, x, y;
    LONG l, t;

    CyberGfxBase = OpenLibrary("cybergraphics.library", 0);
    scr = LockPubScreen(NULL);
    if (!CyberGfxBase || !scr)
        return FALSE;
    font = OpenFont(&topaz);
    l = (scr->Width - W) / 2 - 4;
    t = (scr->Height - H) / 2 - 8;
    win = OpenWindowTags(NULL, WA_PubScreen, (IPTR)scr, WA_Left, l < 0 ? 0 : l, WA_Top, t < 0 ? 0 : t,
        WA_InnerWidth, W, WA_InnerHeight, H, WA_Title, (IPTR)"MirageMark " VERSION, WA_DragBar, TRUE,
        WA_CloseGadget, TRUE, WA_DepthGadget, TRUE, WA_Activate, TRUE, WA_SmartRefresh, TRUE,
        WA_IDCMP, IDCMP_CLOSEWINDOW, TAG_DONE);
    if (!win || !font)
        return FALSE;
    X0 = win->BorderLeft;
    Y0 = win->BorderTop;
    if (win->Width < X0 + W || win->Height < Y0 + H)
        return FALSE;                   /* the screen is too small for it */
    rp = win->RPort;
    SetFont(rp, font);

    raster = AllocRaster(scr->Width, scr->Height);
    offscreen = AllocBitMap(256, 160, GetBitMapAttr(rp->BitMap, BMA_DEPTH), BMF_CLEAR, rp->BitMap);
    mem = AllocVec(MEM, MEMF_ANY | MEMF_CLEAR);
    if (!raster || !offscreen || !mem)
        return FALSE;
    /* The mask: a bit for each pixel of `offscreen`, as wide as that is */
    mask_size = RASSIZE(256, 160);
    if (!(mask = AllocVec(mask_size, MEMF_CHIP | MEMF_CLEAR)))
        return FALSE;
    InitTmpRas(&tmpras, raster, RASSIZE(scr->Width, scr->Height));
    InitArea(&area, area_buffer, 8);
    rp->TmpRas = &tmpras;
    rp->AreaInfo = &area;

    for (x = 0; x < PLACES; x++) {
        r = r * 1103515245 + 12345;
        rx[x] = r >> 16;
        r = r * 1103515245 + 12345;
        ry[x] = r >> 16;
    }
    for (y = 0; y < PIC; y++)
        for (x = 0; x < PIC; x++) {
            LONG dx = x - PIC / 2, dy = y - PIC / 2, d = dx * dx + dy * dy, a = 255 - d / 17;
            UBYTE *p = (UBYTE *)&picture[y * PIC + x], *g = (UBYTE *)&glass[y * PIC + x];

            p[0] = 255; p[1] = x * 2; p[2] = y * 2; p[3] = 255 - x - y / 2;
            g[0] = a < 0 ? 0 : a; g[1] = 255 - y; g[2] = x * 2; g[3] = 255;
        }
    {
        struct RastPort off;

        InitRastPort(&off);
        off.BitMap = offscreen;
        WritePixelArray(picture, 0, 0, PIC * 4, &off, 0, 0, PIC, PIC, RECTFMT_ARGB);
        WritePixelArray(picture, 0, 0, PIC * 4, &off, PIC, 0, PIC, PIC, RECTFMT_ARGB);
        SetAPen(&off, 3);
        RectFill(&off, 0, PIC, 255, 159);
    }
    for (y = 0; y < ICON; y++)
        for (x = 0; x < ICON; x++) {
            LONG dx = x - ICON / 2, dy = y - ICON / 2;

            if (dx * dx + dy * dy < ICON * ICON / 4)
                mask[y * 256 / 8 + x / 8] |= 0x80 >> (x & 7);
        }
    return TRUE;
}

static void tidy(void)
{
    if (moving)
        CloseWindow(moving);
    if (win) {
        if (rp) {
            rp->TmpRas = NULL;
            rp->AreaInfo = NULL;
        }
        CloseWindow(win);
    }
    if (raster)
        FreeRaster(raster, scr->Width, scr->Height);
    if (offscreen)
        FreeBitMap(offscreen);
    FreeVec(mask);
    FreeVec(mem);
    if (font)
        CloseFont(font);
    if (scr)
        UnlockPubScreen(NULL, scr);
    if (CyberGfxBase)
        CloseLibrary(CyberGfxBase);
}

/* The close gadget, or Ctrl-C */
static BOOL stopped(BOOL wait)
{
    ULONG port = 1UL << win->UserPort->mp_SigBit, got;
    struct IntuiMessage *m;
    BOOL yes = FALSE;

    do {
        got = wait ? Wait(port | SIGBREAKF_CTRL_C) : SetSignal(0, SIGBREAKF_CTRL_C);
        if (got & SIGBREAKF_CTRL_C)
            yes = TRUE;
        while ((m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
            yes |= m->Class == IDCMP_CLOSEWINDOW;
            ReplyMsg((struct Message *)m);
        }
    } while (wait && !yes);
    return yes;
}

static void print(LONG x, LONG y, const char *s)
{
    Move(rp, X0 + x, Y0 + y + 6);
    Text(rp, s, strlen(s));
}

static void show(LONG total)
{
    char s[80];
    ULONG n;

    clear();
    SetABPenDrMd(rp, 1, 0, JAM1);
    print(16, 12, "Test");
    print(200, 12, "Result");
    print(352, 12, "Score (100: 30 Dec 2026)");
    for (n = 0; n < TESTS; n++) {
        struct test *t = &tests[n];
        LONG y = 32 + n * 19, bar = score(t) * 200 / (total > 200 ? 2 * total : 400);

        SetAPen(rp, 1);
        print(16, y, t->name);
        sprintf(s, "%9.2f %s", t->result, t->unit);
        print(184, y, s);
        sprintf(s, "%6d", (int)score(t));
        print(344, y, s);
        if (bar > 0) {
            SetAPen(rp, 3);
            RectFill(rp, X0 + 408, Y0 + y - 1, X0 + 408 + (bar > 215 ? 215 : bar), Y0 + y + 8);
        }
    }
    SetAPen(rp, 1);
    sprintf(s, "Total: %d", (int)total);
    print(16, 32 + TESTS * 19 + 12, s);
    sprintf(s, "%s: %.0f %s", cpu.name, cpu.result, cpu.unit);
    print(200, 32 + TESTS * 19 + 12, s);
}

static void line(FILE *f, struct test *t)
{
    fprintf(f, "%-22s | %9.2f | %-9s | %5d\n", t->name, t->result, t->unit, (int)score(t));
}

int main(int argc, char **argv)
{
    struct timerequest *io = NULL;
    struct MsgPort *port = NULL;
    BOOL quit = FALSE, quick = FALSE, stop = FALSE;
    double logs = 0;
    LONG total = 0, n, only = 0, rc = RETURN_FAIL;
    FILE *f = stdout;

    for (n = 1; n < argc; n++) {
        quit |= !stricmp(argv[n], "QUIT");
        quick |= !stricmp(argv[n], "QUICK");
        if (!stricmp(argv[n], "TEST") && n + 1 < argc)
            only = atoi(argv[n + 1]);
    }
    if ((port = CreateMsgPort()) && (io = (struct timerequest *)CreateIORequest(port, sizeof(*io))) &&
        !OpenDevice("timer.device", UNIT_MICROHZ, (struct IORequest *)io, 0))
        TimerBase = io->tr_node.io_Device;

    if (TimerBase && prepare()) {
        double least = quick ? 0.25 : 1.0;

        Delay(25);                      /* the programs behind the window finish drawing */
        for (n = 0; n < TESTS && !(stop = stopped(FALSE)); n++) {
            struct test *t = &tests[n];
            char title[80];

            if (only && n + 1 != only)
                continue;
            sprintf(title, "MirageMark " VERSION ": %s (%d of %d)", t->name, (int)n + 1, (int)TESTS);
            SetWindowTitles(win, title, (CONST_STRPTR)-1);
            clear();
            if (t->draw == move_window) {
                if (!(moving = extra(MW, MH)))
                    break;
                SetAPen(moving->RPort, 3);
                RectFill(moving->RPort, 20, 40, MW - 40, MH - 40);
            }
            if (t->draw == copy_screen || t->draw == scroll) {
                ULONG i;

                for (i = 0; i < 60; i++)
                    pictures(i);
            }
            Delay(5);
            run(t, least);
            if (only) {
                line(f, t);
                if (!quit)
                    stopped(TRUE);
            }
            if (moving)
                CloseWindow(moving);
            moving = NULL;
            logs += score(t) ? log(score(t)) : 0;
        }
        if (n == TESTS && !only) {
            run(&cpu, least);
            total = (LONG)(exp(logs / TESTS) + 0.5);
            SetWindowTitles(win, "MirageMark " VERSION, (CONST_STRPTR)-1);
            show(total);
            if (argc == 0)
                f = fopen("RAM:MirageMark.txt", "w");
            if (f) {
                fprintf(f, "MirageMark " VERSION ": a window of %d x %d on a screen of %d x %d, %d bits a pixel%s\n",
                    W, H, scr->Width, scr->Height, (int)GetBitMapAttr(rp->BitMap, BMA_DEPTH), quick ? ", QUICK" : "");
                for (n = 0; n < TESTS; n++)
                    line(f, &tests[n]);
                line(f, &cpu);
                fprintf(f, "%-22s | %9s | %-9s | %5d\n", "Total", "", "", (int)total);
                if (f != stdout)
                    fclose(f);
            }
            if (!quit)
                stopped(TRUE);
            rc = RETURN_OK;
        } else
            rc = stop ? RETURN_WARN : only ? RETURN_OK : RETURN_FAIL;
    } else if (argc)
        fprintf(stderr, "MirageMark: no window of %d x %d\n", W, H);

    tidy();
    if (TimerBase)
        CloseDevice((struct IORequest *)io);
    if (io)
        DeleteIORequest((struct IORequest *)io);
    if (port)
        DeleteMsgPort(port);
    return rc;
}
