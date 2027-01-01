/*
    Copyright (C) 2027, The AROS Development Team. All rights reserved.

    Desc: MirageMarkZune: how fast this machine runs programs made with Zune
          (MUI), one number for each thing such a program does all day. Its
          sisters MirageMark and MirageMark3D measure drawing in 2D and 3D.

    MirageMarkZune [QUIT] [QUICK] [TEST number]

    Every test runs for two seconds (QUICK: half a second) and always does the
    same things. The score is relative to `first`: 100 = the Mirage 2000 when
    this test was made. The total is the geometric mean, so that no test counts
    more than another.

    The results are shown in a list, and written to the shell; started from its
    icon: to RAM:MirageMarkZune.txt. QUIT ends by itself. TEST runs only that
    test.
*/

#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/muimaster.h>
#include <proto/timer.h>
#include <proto/utility.h>
#include <clib/alib_protos.h>

#include <devices/input.h>
#include <devices/inputevent.h>
#include <devices/timer.h>
#include <libraries/mui.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VERSION "1"
const TEXT version[] = "$VER: MirageMarkZune " VERSION ".0 (01.01.2027)";

#define ROWS    500             /* the long list */
#define TURNS   60              /* how many rows one goes down the list before going back up */

struct Device *TimerBase;

static Object *app, *win, *pages, *list, *text, *string, *gauge, *slider, *some, *extra;
static struct IOStdReq *input;
static BOOL stop;
static char names[ROWS][40];
static CONST_STRPTR rows[ROWS];
static CONST_STRPTR titles[] = { "Gadgets", "List", "Text", NULL };
static CONST_STRPTR choices[] = { "Copper", "Blitter", "Sprites", "Paula", NULL };

/* ------------------------------------------------------------- the program itself */

/* Everything that waits for the program is done: messages, redrawing */
static void events(BOOL wait)
{
    ULONG sigs = 0;

    do {
        if (DoMethod(app, MUIM_Application_NewInput, (IPTR)&sigs) == (IPTR)MUIV_Application_ReturnID_Quit)
            stop = TRUE;
        if (wait && sigs && !stop)
            sigs = Wait(sigs | SIGBREAKF_CTRL_C);
        else
            sigs |= SetSignal(0, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C;
        if (sigs & SIGBREAKF_CTRL_C)
            stop = TRUE;
    } while (!stop && wait);
}

/* A page of gadgets, like in a preferences program */
static Object *gadgets(void)
{
    return VGroup,
        Child, (IPTR)(HGroup,
            Child, (IPTR)(ColGroup(2), GroupFrameT("Settings"),
                Child, (IPTR)Label2("Name"),
                Child, (IPTR)(StringObject, StringFrame, MUIA_String_Contents, (IPTR)"Mirage 2000", End),
                Child, (IPTR)Label1("Chip"),
                Child, (IPTR)(CycleObject, MUIA_Cycle_Entries, (IPTR)choices, End),
                Child, (IPTR)Label2("Volume"),
                Child, (IPTR)(SliderObject, MUIA_Numeric_Min, 0, MUIA_Numeric_Max, 64, MUIA_Numeric_Value, 40, End),
                Child, (IPTR)Label1("Tear-free"),
                Child, (IPTR)(HGroup, Child, (IPTR)MUI_MakeObject(MUIO_Checkmark, NULL), Child, (IPTR)HSpace(0), End),
                End),
            Child, (IPTR)(RadioObject, GroupFrameT("Mode"), MUIA_Radio_Entries, (IPTR)choices, End),
            End),
        Child, (IPTR)(HGroup,
            Child, (IPTR)SimpleButton("_Save"),
            Child, (IPTR)SimpleButton("_Use"),
            Child, (IPTR)SimpleButton("_Cancel"),
            End),
        End;
}

static const char *prepare(void)
{
    ULONG i, r = 1;

    for (i = 0; i < ROWS; i++) {        /* the same names every time, in no order */
        r = r * 1103515245 + 12345;
        sprintf(names[i], "%05lu file number %lu.iff", (unsigned long)((r >> 8) % 100000), (unsigned long)i);
        rows[i] = names[i];
    }
    app = ApplicationObject,
        MUIA_Application_Title, (IPTR)"MirageMarkZune",
        MUIA_Application_Version, (IPTR)version,
        MUIA_Application_Base, (IPTR)"MIRAGEMARKZUNE",
        SubWindow, (IPTR)(win = WindowObject,
            MUIA_Window_Title, (IPTR)"MirageMarkZune " VERSION,
            MUIA_Window_ID, 0,
            MUIA_Window_Width, 480, MUIA_Window_Height, 320,
            WindowContents, (IPTR)(VGroup,
                Child, (IPTR)(pages = RegisterGroup(titles),
                    Child, (IPTR)(some = gadgets()),
                    Child, (IPTR)(ListviewObject, MUIA_Listview_List, (IPTR)(list = ListObject,
                        InputListFrame,
                        MUIA_List_ConstructHook, MUIV_List_ConstructHook_String,
                        MUIA_List_DestructHook, MUIV_List_DestructHook_String,
                        End), End),
                    Child, (IPTR)(VGroup,
                        Child, (IPTR)(text = TextObject, TextFrame, MUIA_Background, MUII_TextBack,
                            MUIA_Text_Contents, (IPTR)"-", End),
                        Child, (IPTR)(string = StringObject, StringFrame, MUIA_String_MaxLen, 200, End),
                        Child, (IPTR)(gauge = GaugeObject, GaugeFrame, MUIA_Gauge_Horiz, TRUE,
                            MUIA_Gauge_Max, 100, End),
                        Child, (IPTR)(slider = SliderObject, MUIA_Numeric_Min, 0, MUIA_Numeric_Max, 100, End),
                        Child, (IPTR)VSpace(0),
                        End),
                    End),
                End),
            End),
        End;
    if (!app)
        return "Zune could not make the window";
    DoMethod(win, MUIM_Notify, MUIA_Window_CloseRequest, TRUE,
        (IPTR)app, 2, MUIM_Application_ReturnID, MUIV_Application_ReturnID_Quit);
    return NULL;
}

/* ----------------------------------------------------- what the tests need open */

static void page(LONG n)
{
    set(win, MUIA_Window_Open, TRUE);
    set(pages, MUIA_Group_ActivePage, n);
    events(FALSE);
}

static void page_gadgets(void) { page(0); }
static void page_text(void) { page(2); }

static void page_list(void)
{
    page(1);
    DoMethod(list, MUIM_List_Clear);
    DoMethod(list, MUIM_List_Insert, (IPTR)rows, ROWS, MUIV_List_Insert_Bottom);
}

/* ------------------------------------------------------------------- the tests */

/* Made, and thrown away, without a window */
static void make(ULONG i)
{
    Object *o = gadgets();

    if (o)
        MUI_DisposeObject(o);
}

static void open_close(ULONG i)
{
    set(win, MUIA_Window_Open, FALSE);
    events(FALSE);
    set(win, MUIA_Window_Open, TRUE);
    events(FALSE);
}

/* Another size: done when Zune knows it, and has drawn everything again */
static void size(ULONG i)
{
    struct Window *w = (struct Window *)XGET(win, MUIA_Window_Window);
    LONG step = (i / 10) & 1 ? -8 : 8, want, tries;

    if (!w)
        return;
    want = w->Width + step;
    ChangeWindowBox(w, w->LeftEdge, w->TopEdge, want, w->Height + step / 2);
    for (tries = 0; tries < 200 && !stop; tries++) {
        struct InputEvent ie;

        /* Intuition works with every event: a mouse that moves sends many */
        memset(&ie, 0, sizeof(ie));
        ie.ie_Class = IECLASS_NULL;
        input->io_Command = IND_WRITEEVENT;
        input->io_Data = &ie;
        input->io_Length = sizeof(ie);
        DoIO((struct IORequest *)input);
        events(FALSE);
        if (w->Width == want && XGET(win, MUIA_Window_Width) == w->GZZWidth)
            break;
    }
}

static void next_page(ULONG i)
{
    set(pages, MUIA_Group_ActivePage, i % 3);
}

/* A gadget comes and goes: the whole window is laid out again */
static void layout(ULONG i)
{
    if (!DoMethod(some, MUIM_Group_InitChange))
        return;
    if (extra) {
        DoMethod(some, OM_REMMEMBER, (IPTR)extra);
        MUI_DisposeObject(extra);
        extra = NULL;
    } else if ((extra = SimpleButton("One more")))
        DoMethod(some, OM_ADDMEMBER, (IPTR)extra);
    DoMethod(some, MUIM_Group_ExitChange);
    events(FALSE);
}

static void fill(ULONG i)
{
    DoMethod(list, MUIM_List_Clear);
    DoMethod(list, MUIM_List_Insert, (IPTR)rows, ROWS, MUIV_List_Insert_Bottom);
}

/* One by one, as a program does that reads a drawer */
static void add(ULONG i)
{
    if (i % ROWS == 0)
        DoMethod(list, MUIM_List_Clear);
    DoMethod(list, MUIM_List_InsertSingle, (IPTR)rows[i % ROWS], MUIV_List_Insert_Bottom);
}

static void sort(ULONG i)
{
    DoMethod(list, MUIM_List_Clear);
    set(list, MUIA_List_Quiet, TRUE);
    DoMethod(list, MUIM_List_Insert, (IPTR)rows, ROWS, MUIV_List_Insert_Bottom);
    DoMethod(list, MUIM_List_Sort);
    set(list, MUIA_List_Quiet, FALSE);
}

static void scroll(ULONG i)
{
    ULONG at = i % (2 * TURNS);

    set(list, MUIA_List_First, at < TURNS ? at : 2 * TURNS - at);
}

static void select_row(ULONG i)
{
    ULONG at = i % 20;

    set(list, MUIA_List_Active, at < 10 ? at : 20 - at);
}

static void new_text(ULONG i)
{
    set(text, MUIA_Text_Contents, (IPTR)rows[i % ROWS]);
}

/* One letter more each time */
static void type(ULONG i)
{
    static const char line[] = "The quick brown fox jumps over the lazy dog, and the Amiga never died.";
    char s[sizeof(line)];
    ULONG n = i % (sizeof(line) - 1) + 1;

    memcpy(s, line, n);
    s[n] = 0;
    set(string, MUIA_String_Contents, (IPTR)s);
}

static void move_gauge(ULONG i)
{
    set(gauge, MUIA_Gauge_Current, i % 101);
}

static void move_slider(ULONG i)
{
    set(slider, MUIA_Numeric_Value, i % 101);
}

static struct test
{
    const char *name, *unit;
    void (*prepare)(void);
    void (*go)(ULONG i);
    double amount;
    double first;
    double result;
} tests[] =
{
    { "Making gadgets",         "pages/s",   page_gadgets, make,        1,           866.0 },
    { "Opening a window",       "windows/s", page_gadgets, open_close,  1,           20.2 },
    { "Sizing a window",        "sizes/s",   page_gadgets, size,        1,           29.0 },
    { "Turning pages",          "pages/s",   page_gadgets, next_page,   1,           128.0 },
    { "A new layout",           "layouts/s", page_gadgets, layout,      1,           58.5 },
    { "Filling a list",         "1000 rows/s", page_list,  fill,        ROWS / 1e3,  37.5 },
    { "... row by row",         "1000 rows/s", page_list,  add,         1e-3,        0.28 },
    { "Sorting a list",         "1000 rows/s", page_list,  sort,        ROWS / 1e3,  31.75 },
    { "Scrolling a list",       "rows/s",    page_list,    scroll,      1,           503.5 },
    { "Choosing in a list",     "rows/s",    page_list,    select_row,  1,           1391.0 },
    { "New text",               "texts/s",   page_text,    new_text,    1,           1775.0 },
    { "Typing",                 "letters/s", page_text,    type,        1,           1709.0 },
    { "A gauge",                "steps/s",   page_text,    move_gauge,  1,           1119.0 },
    { "A slider",               "steps/s",   page_text,    move_slider, 1,           973.0 },
};
#define TESTS   (sizeof(tests) / sizeof(tests[0]))

/* ------------------------------------------------------------------- measuring */

static double seconds(void)
{
    struct EClockVal t;
    ULONG rate = ReadEClock(&t);

    return (t.ev_hi * 4294967296.0 + t.ev_lo) / rate;
}

static void run(struct test *t, double least)
{
    double from, now;
    ULONG i = 1;

    t->prepare();
    t->go(0);                           /* once beforehand: fonts and pictures are loaded */
    events(FALSE);
    from = seconds();
    do {
        t->go(i++);
        if (!(i & 15))
            events(FALSE);
        now = seconds();
    } while (now - from < least && !stop);
    events(FALSE);
    now = seconds();
    t->result = (i - 1) * t->amount / (now - from);
}

static LONG score(struct test *t)
{
    return t->first > 0 ? (LONG)(100 * t->result / t->first + 0.5) : 0;
}

static void line(FILE *f, struct test *t)
{
    fprintf(f, "%-22s | %9.2f | %-11s | %5d\n", t->name, t->result, t->unit, (int)score(t));
}

/* The results, in the list that was just measured */
static void show(LONG total)
{
    char s[80];
    ULONG n;

    page(1);
    DoMethod(list, MUIM_List_Clear);
    for (n = 0; n < TESTS; n++) {
        sprintf(s, "%s: %.2f %s, score %d", tests[n].name, tests[n].result, tests[n].unit, (int)score(&tests[n]));
        DoMethod(list, MUIM_List_InsertSingle, (IPTR)s, MUIV_List_Insert_Bottom);
    }
    sprintf(s, "\033bTotal: %d", (int)total);
    DoMethod(list, MUIM_List_InsertSingle, (IPTR)s, MUIV_List_Insert_Bottom);
}

int main(int argc, char **argv)
{
    struct timerequest *io = NULL;
    struct MsgPort *port = NULL;
    BOOL quit = FALSE, quick = FALSE;
    const char *why = "no timer or input device";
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
    if (TimerBase && (input = (struct IOStdReq *)CreateIORequest(port, sizeof(*input))) &&
        OpenDevice("input.device", 0, (struct IORequest *)input, 0)) {
        DeleteIORequest((struct IORequest *)input);
        input = NULL;
    }

    if (input && !(why = prepare())) {
        struct Window *w;

        set(win, MUIA_Window_Open, TRUE);
        if ((w = (struct Window *)XGET(win, MUIA_Window_Window))) {
            LONG width = w->WScreen->Width, height = w->WScreen->Height;
            LONG inner_w = w->GZZWidth, inner_h = w->GZZHeight;

            Delay(25);                  /* the programs behind the window finish drawing */
            for (n = 0; n < TESTS && !stop; n++) {
                if (only && n + 1 != only)
                    continue;
                run(&tests[n], quick ? 0.5 : 2.0);
                if (only)
                    line(f, &tests[n]);
                logs += score(&tests[n]) ? log(score(&tests[n])) : 0;
            }
            rc = stop ? RETURN_WARN : RETURN_OK;
            if (!stop && !only) {
                total = logs > 0 ? (LONG)(exp(logs / TESTS) + 0.5) : 0;
                if (argc == 0)
                    f = fopen("RAM:MirageMarkZune.txt", "w");
                if (f) {
                    fprintf(f, "MirageMarkZune " VERSION ": a window of %d x %d on a screen of %d x %d%s\n",
                        (int)inner_w, (int)inner_h, (int)width, (int)height, quick ? ", QUICK" : "");
                    for (n = 0; n < TESTS; n++)
                        line(f, &tests[n]);
                    fprintf(f, "%-22s | %9s | %-11s | %5d\n", "Total", "", "", (int)total);
                    if (f != stdout)
                        fclose(f);
                }
                if (!quit) {
                    show(total);
                    events(TRUE);
                }
            }
        } else
            why = "the window did not open";
    }
    if (why && argc)
        fprintf(stderr, "MirageMarkZune: %s\n", why);

    if (app)
        MUI_DisposeObject(app);
    if (input) {
        CloseDevice((struct IORequest *)input);
        DeleteIORequest((struct IORequest *)input);
    }
    if (TimerBase)
        CloseDevice((struct IORequest *)io);
    if (io)
        DeleteIORequest((struct IORequest *)io);
    if (port)
        DeleteMsgPort(port);
    return rc;
}
