/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: Graphics function WaitBOVP(), with the Mirage 2000's Iris
*/

#include <aros/kernel.h>
#include <exec/lists.h>
#include <exec/tasks.h>
#include <graphics/view.h>
#include <proto/exec.h>
#include <proto/kernel.h>

#include "graphics_intern.h"
#include "iris_beam.h"

struct BeamWaiter
{
    struct MinNode  node;
    struct Task     *task;
    ULONG           line;
};

static struct MinList waiters;
static APTR beam_irq;                       /* the handler; NULL: not there yet */
static BYTE no_line_irq;                    /* an Iris from before LINE */

/* Iris tells when the beam gets to one line: the one that comes next. (Interrupts are off.) */
static void next_line(void)
{
    struct BeamWaiter *w;
    ULONG now = beam_line(), line = IRIS_NO_LINE, best = ~0UL;

    ForeachNode(&waiters, w)
    {
        ULONG away = w->line > now ? w->line - now : w->line + IRIS_LINES - now;

        if (away < best)
        {
            best = away;
            line = w->line;
        }
    }
    if (IRIS_LINE != line)
        IRIS_LINE = line;
}

static void beam_handler(void *data, void *data2)
{
    struct GfxBase *GfxBase = data;
    struct BeamWaiter *w, *next;
    ULONG line;

    if (!(IRIS_STATUS & IRIS_AT_LINE))
        return;
    IRIS_STATUS = IRIS_AT_LINE;
    line = IRIS_LINE;                       /* (reading waits for the write: her line is down) */
    ForeachNodeSafe(&waiters, w, next)
        if (w->line == line)
        {
            Remove((struct Node *)w);
            Signal(w->task, SIGF_SINGLE);
        }
    next_line();
}

/*****************************************************************************

    NAME */
#include <proto/graphics.h>

        AROS_LH1(void, WaitBOVP,

/*  SYNOPSIS */
        AROS_LHA(struct ViewPort *, vp, A0),

/*  LOCATION */
        struct GfxBase *, GfxBase, 67, Graphics)

/*  FUNCTION
        Wait until the monitor's beam gets past the last line of a ViewPort.

    INPUTS
        vp - the ViewPort: of it only DyOffset and DHeight are looked at. So a
             program that is about to change a part of a screen can wait
             for the beam to leave that part, with a ViewPort of its own.

    NOTES
        Like WaitTOF(), it waits for the next time: called when the beam is there
        or past it already, for the next picture.

******************************************************************************/
{
    AROS_LIBFUNC_INIT

    LONG line = (LONG)(vp->DyOffset + vp->DHeight) * beam_scale();
    struct BeamWaiter w;

    if (line >= IRIS_HEIGHT || line < 0 || no_line_irq)
    {
        WaitTOF();
        return;
    }

    Disable();
    if (!beam_irq)
    {
        APTR KernelBase = OpenResource("kernel.resource");

        NEWLIST((struct List *)&waiters);
        IRIS_LINE = IRIS_NO_LINE;
        if (IRIS_LINE == IRIS_NO_LINE)
            beam_irq = KrnAddIRQHandler(IRIS_IRQ, beam_handler, GfxBase, NULL);
        if (!beam_irq)
        {
            no_line_irq = TRUE;
            Enable();
            WaitTOF();
            return;
        }
        IRIS_STATUS = IRIS_AT_LINE;
        IRIS_IRQEN |= IRIS_AT_LINE;
    }

    w.task = FindTask(NULL);
    w.line = line;
    SetSignal(0, SIGF_SINGLE);
    AddTail((struct List *)&waiters, (struct Node *)&w);
    next_line();
    Wait(SIGF_SINGLE);                      /* (the handler has taken it off the list) */
    Enable();

    AROS_LIBFUNC_EXIT
} /* WaitBOVP */
