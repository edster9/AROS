/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: How long one step of dragging a whole window takes, for windows of
          several sizes, and the same area copied once with BltBitMap(): how
          many times over the window's pixels are copied for a step.

    movewindow [steps]
*/

#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/layers.h>

#include <intuition/intuition.h>

#include <stdio.h>
#include <stdlib.h>

static double now(void)
{
    ULONG s, u;

    CurrentTime(&s, &u);
    return s * 1e6 + u;
}

int main(int argc, char **argv)
{
    static const WORD size[][2] = { { 200, 120 }, { 400, 240 }, { 600, 360 }, { 800, 440 } };
    ULONG steps = argc > 1 ? atoi(argv[1]) : 40, i, n;

    for (n = 0; n < 8; n++)
    {
        WORD w = size[n / 2][0], h = size[n / 2][1];
        struct Window *win = OpenWindowTags(NULL, WA_Left, 20, WA_Top, 30, WA_Width, w, WA_Height, h,
            WA_Title, (IPTR)"movewindow", (n & 1) ? WA_SimpleRefresh : WA_SmartRefresh, TRUE,
            WA_DragBar, TRUE, WA_Activate, FALSE, TAG_DONE);
        double t, move, blit;

        if (!win)
            continue;
        SetAPen(win->RPort, 3);
        RectFill(win->RPort, win->BorderLeft, win->BorderTop, w - win->BorderRight - 1, h - win->BorderBottom - 1);
        Delay(25);                      /* let the programs behind it finish */

        t = now();
        for (i = 0; i < steps; i++)
            MoveLayer(0, win->WLayer, (i % 20) < 10 ? 6 : -6, (i % 20) < 10 ? 3 : -3);
        move = (now() - t) / steps;

        t = now();
        for (i = 0; i < steps; i++)
            /* 6 to the right and 3 down, as above, but nothing outside the window */
            BltBitMap(win->RPort->BitMap, 20, 30, win->RPort->BitMap, 26, 33, w - 6, h - 3, 0xC0, 0xFF, NULL);
        blit = (now() - t) / steps;

        printf("%4d x %3d %s refresh: a step %6.2f ms, one copy %6.2f ms: %4.1f copies\n", w, h,
            (n & 1) ? "simple" : "smart ", move / 1000, blit / 1000, blit ? move / blit : 0);
        CloseWindow(win);
        Delay(10);
    }
    return 0;
}
