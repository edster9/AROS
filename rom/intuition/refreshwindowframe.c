/*
    Copyright (C) 1995-2013, The AROS Development Team. All rights reserved.
    Copyright (C) 2001-2003, The MorphOS Development Team. All Rights Reserved.
*/

#include <intuition/gadgetclass.h>
#include <intuition/intuitionbase.h>
#include <intuition/windecorclass.h>
#include <graphics/rpattr.h>
#include <cybergraphx/cybergraphics.h>

#include <proto/layers.h>
#include <proto/graphics.h>
#include <proto/layers.h>

#include <string.h>

#include "inputhandler_actions.h"
#include "intuition_intern.h"

// #define GADGETCLIPPING

#ifdef GADGETCLIPPING
void clipbordergadgets(struct Region *region,struct Window *w,struct IntuitionBase *IntuitionBase);
#endif

/*****************************************************************************

    NAME */
#include <proto/intuition.h>

        AROS_LH1(void, RefreshWindowFrame,

/*  SYNOPSIS */
        AROS_LHA(struct Window *, window, A0),

/*  LOCATION */
        struct IntuitionBase *, IntuitionBase, 76, Intuition)

/*  FUNCTION
        Redraw window borders.

    INPUTS
        window - pointer to a window whose borders should be redrawn

    RESULT

    NOTES

    EXAMPLE

    BUGS

    SEE ALSO

    INTERNALS

*****************************************************************************/
{
    AROS_LIBFUNC_INIT

    EnterFunc(bug("RefreshWindowFrame(window=%p)\n", window));

    int_refreshwindowframe(window, 0, 0, IntuitionBase);

    ReturnVoid("RefreshWindowFrame");

    AROS_LIBFUNC_EXIT
} /* RefreshWindowFrame */

/*
    A frame is drawn in many pieces: the border, over everything that was there, and then
    each gadget on top of it. On the screen that flickers, and most while a window is
    being sized. So it's drawn in a bitmap as big as the screen, at the same place, and
    then copied to the screen at once. The layer is locked all the while: whoever draws in
    it takes the RastPort's bitmap when they have the lock.
*/
struct FrameDrawing
{
    struct BitMap   *shown;                 /* the screen's (NULL: the frame is drawn there) */
    struct BitMap   *buffer;
    struct Rectangle part[4];               /* what may be drawn, on the screen */
    WORD             parts;
};

/* Is a gadget that's about to be drawn outside the border? Then the whole window may change. */
static BOOL gadgets_inside(struct Window *window)
{
    struct Gadget *gad;

    for (gad = window->FirstGadget; gad; gad = gad->NextGadget)
        if (!(gad->GadgetType & GTYP_SYSGADGET) &&
            !(gad->Activation & (GACT_RIGHTBORDER | GACT_LEFTBORDER | GACT_TOPBORDER | GACT_BOTTOMBORDER)))
            return TRUE;
    return FALSE;
}

static void frame_part(struct FrameDrawing *f, struct Window *window, WORD x, WORD y, WORD w, WORD h,
                       struct GfxBase *GfxBase)
{
    struct Rectangle *r = &f->part[f->parts];
    struct Rectangle *l = &window->BorderRPort->Layer->bounds;
    WORD maxx = GetBitMapAttr(f->shown, BMA_WIDTH) - 1, maxy = GetBitMapAttr(f->shown, BMA_HEIGHT) - 1;

    r->MinX = l->MinX + x;
    r->MinY = l->MinY + y;
    r->MaxX = r->MinX + w - 1;
    r->MaxY = r->MinY + h - 1;
    if (r->MinX < 0) r->MinX = 0;
    if (r->MinY < 0) r->MinY = 0;
    if (r->MaxX > maxx) r->MaxX = maxx;
    if (r->MaxY > maxy) r->MaxY = maxy;
    if (r->MinX <= r->MaxX && r->MinY <= r->MaxY)
        f->parts++;
}

/* Copy the parts of the frame that can be seen */
static void copy_frame(struct FrameDrawing *f, struct Layer *layer, struct BitMap *from, struct BitMap *to,
                       struct GfxBase *GfxBase)
{
    struct ClipRect *cr;
    WORD i;

    for (cr = layer->ClipRect; cr; cr = cr->Next)
    {
        if (cr->lobs)
            continue;
        for (i = 0; i < f->parts; i++)
        {
            struct Rectangle r = f->part[i];

            if (r.MinX < cr->bounds.MinX) r.MinX = cr->bounds.MinX;
            if (r.MinY < cr->bounds.MinY) r.MinY = cr->bounds.MinY;
            if (r.MaxX > cr->bounds.MaxX) r.MaxX = cr->bounds.MaxX;
            if (r.MaxY > cr->bounds.MaxY) r.MaxY = cr->bounds.MaxY;
            if (r.MinX <= r.MaxX && r.MinY <= r.MaxY)
                BltBitMap(from, r.MinX, r.MinY, to, r.MinX, r.MinY,
                          r.MaxX - r.MinX + 1, r.MaxY - r.MinY + 1, 0xC0, 0xFF, NULL);
        }
    }
}

/* From now on, what's drawn in the window's layer goes into the buffer. (The layer is locked.) */
static void begin_frame(struct FrameDrawing *f, struct Window *window, LONG mustbe, struct IntuitionBase *IntuitionBase)
{
    struct GfxBase *GfxBase = GetPrivIBase(IntuitionBase)->GfxBase;
    struct IntScreen *scr = IS(window->WScreen);
    struct RastPort *rp = window->BorderRPort;
    WORD w = window->Width, h = window->Height, top = window->BorderTop, bottom = window->BorderBottom;

    f->shown = NULL;
    if (!rp->Layer || rp->BitMap != window->WScreen->RastPort.BitMap || rp->Layer->SuperBitMap || scr->NoFrameBuffer)
        return;
    if (!scr->FrameBuffer)
    {
        struct BitMap *bm = rp->BitMap;

        scr->FrameBuffer = AllocBitMap(GetBitMapAttr(bm, BMA_WIDTH), GetBitMapAttr(bm, BMA_HEIGHT),
                                       GetBitMapAttr(bm, BMA_DEPTH), BMF_MINPLANES, bm);
        if (!scr->FrameBuffer)
        {
            scr->NoFrameBuffer = TRUE;
            return;
        }
    }
    f->shown  = rp->BitMap;
    f->buffer = scr->FrameBuffer;
    f->parts  = 0;
    if (mustbe != REFRESHGAD_TOPBORDER && mustbe != REFRESHGAD_BORDER && gadgets_inside(window))
        frame_part(f, window, 0, 0, w, h, GfxBase);
    else
    {
        frame_part(f, window, 0, 0, w, top, GfxBase);
        if (mustbe != REFRESHGAD_TOPBORDER)
        {
            frame_part(f, window, 0, top, window->BorderLeft, h - top - bottom, GfxBase);
            frame_part(f, window, w - window->BorderRight, top, window->BorderRight, h - top - bottom, GfxBase);
            frame_part(f, window, 0, h - bottom, w, bottom, GfxBase);
        }
    }
    copy_frame(f, rp->Layer, f->shown, f->buffer, GfxBase);      /* (not every pixel is drawn anew) */
    rp->BitMap = f->buffer;
    if (window->RPort != rp && window->RPort->Layer == rp->Layer)
        window->RPort->BitMap = f->buffer;
}

/* The frame is finished: show it */
static void end_frame(struct FrameDrawing *f, struct Window *window, struct IntuitionBase *IntuitionBase)
{
    struct GfxBase *GfxBase = GetPrivIBase(IntuitionBase)->GfxBase;
    struct RastPort *rp = window->BorderRPort;

    if (!f->shown)
        return;
    rp->BitMap = f->shown;
    if (window->RPort != rp && window->RPort->Layer == rp->Layer)
        window->RPort->BitMap = f->shown;
    copy_frame(f, rp->Layer, f->buffer, f->shown, GfxBase);
}

VOID int_RefreshWindowFrame(struct Window *window,
                            LONG mustbe, LONG mustnotbe, LONG mode,
                            struct IntuitionBase *IntuitionBase)
{
    /* Draw a frame around the window */
    struct LayersBase *LayersBase = GetPrivIBase(IntuitionBase)->LayersBase;
    struct RastPort *rp = window->BorderRPort;
    struct DrawInfo *dri;
    struct Region   *old_clipregion;

#ifdef GADGETCLIPPING
    struct Region   *gadgetclipregion;
#endif

    WORD             old_scroll_x, old_scroll_y;
    struct FrameDrawing frame;

    if (!(window->Flags & WFLG_BORDERLESS))
    {
        dri = GetScreenDrawInfo(window->WScreen);
        if (dri)
        {
            LOCK_REFRESH(window->WScreen);
            LOCKGADGET(IntuitionBase)
        #if 1
            if ((rp->Layer==NULL) ||
                    ((!(window->Flags & WFLG_GIMMEZEROZERO)) && (rp->Layer != window->RPort->Layer)))
            {
                dprintf("RefreshWindowFrame: Window 0x%lx\n",window);
                dprintf("RefreshWindowFrame: WLayer 0x%lx\n",window->WLayer);
                dprintf("RefreshWindowFrame: RPort 0x%lx BorderRPort 0x%lx\n",window->RPort,window->BorderRPort);
                dprintf("RefreshWindowFrame: RPort's layer 0x%lx BorderRPort's layer 0x%lx\n",window->RPort,window->RPort->Layer,window->BorderRPort,window->BorderRPort->Layer);
            }

        #endif

            LockLayer(0,rp->Layer);

            old_scroll_x = rp->Layer->Scroll_X;
            old_scroll_y = rp->Layer->Scroll_Y;

            rp->Layer->Scroll_X = 0;
            rp->Layer->Scroll_Y = 0;

        #ifdef GADGETCLIPPING
            gadgetclipregion = NewRegion();
            if (gadgetclipregion)
            {
                struct Rectangle rect;

                /* add all gadgets to region */
                clipbordergadgets(gadgetclipregion,window,IntuitionBase);

                /* then remove them with xor */
                rect.MinX = 0;
                rect.MinY = 0;
                rect.MaxX = window->Width - 1;
                rect.MaxY = window->Height - 1;
                XorRectRegion(gadgetclipregion,&rect);

            }

            old_clipregion = InstallClipRegion(rp->Layer, gadgetclipregion);
        #else
            old_clipregion = InstallClipRegion(rp->Layer, NULL);
        #endif

            begin_frame(&frame, window, mustbe, IntuitionBase);
            {
                struct wdpDrawWinBorder  msg;

                msg.MethodID            = WDM_DRAW_WINBORDER;
                msg.wdp_TrueColor       = (((struct IntScreen *)window->WScreen)->DInfo.dri_Flags & DRIF_DIRECTCOLOR) ? TRUE : FALSE;
                msg.wdp_Window          = window;
                msg.wdp_RPort           = rp;
                msg.wdp_Flags           = (mustbe == REFRESHGAD_TOPBORDER) ? WDF_DWB_TOP_ONLY : 0;
                msg.wdp_Dri             = dri;
                msg.wdp_UserBuffer      = ((struct IntWindow *)window)->DecorUserBuffer;
                DoMethodA(((struct IntScreen *)(window->WScreen))->WinDecorObj, (Msg)&msg);
            }

        #ifdef GADGETCLIPPING
            InstallClipRegion(rp->Layer,NULL);
        #endif

            /* Emm: RefreshWindowFrame() is documented to refresh *all* the gadgets,
             * but when a window is activated/deactivated, only border gadgets
             * are refreshed. */
        #if 1
            /* Refresh rel gadgets first, since wizard.library (burn in hell!) seems
             * to rely on that. */
            int_refreshglist(window->FirstGadget,
                             window,
                             NULL,
                             -1,
                             mustbe | REFRESHGAD_REL,
                             mustnotbe,
                             IntuitionBase);
            int_refreshglist(window->FirstGadget,
                             window,
                             NULL,
                             -1,
                             mustbe,
                             mustnotbe | REFRESHGAD_REL,
                             IntuitionBase);
        #else
            int_refreshglist(window->FirstGadget,
                             window,
                             NULL,
                             -1,
                             mustbe,
                             mustnotbe,
                             IntuitionBase);
        #endif

            end_frame(&frame, window, IntuitionBase);
            InstallClipRegion(rp->Layer,old_clipregion);

        #ifdef GADGETCLIPPING
            if (gadgetclipregion) DisposeRegion(gadgetclipregion);
        #endif

            rp->Layer->Scroll_X = old_scroll_x;
            rp->Layer->Scroll_Y = old_scroll_y;

            UnlockLayer(rp->Layer);
            UNLOCKGADGET(IntuitionBase)

            UNLOCK_REFRESH(window->WScreen);

            FreeScreenDrawInfo(window->WScreen, (struct DrawInfo *)dri);

        } /* if (dri) */

    } /* if (!(win->Flags & WFLG_BORDERLESS)) */
}

#ifdef GADGETCLIPPING
void clipbordergadgets(struct Region *region,struct Window *w,struct IntuitionBase *IntuitionBase)
{
    struct Gadget *gad;

    for (gad = w->FirstGadget; gad; gad = gad->NextGadget)
    {
        BOOL qualified = FALSE;
        WORD left,top,right,bottom;

        top = gad->TopEdge;
        left = gad->LeftEdge;

        if (gad->Flags & GFLG_RELBOTTOM) top = w->Height - 1 + gad->TopEdge;
        if (gad->Flags & GFLG_RELRIGHT) left = w->Width - 1 + gad->LeftEdge;

        /* we need to be prepared for GFLG_GADGIMAGE and IA_Left set to -1, etc */
        if (gad->Flags & GFLG_GADGIMAGE && gad->SelectRender)
            left += ((struct Image *)gad->SelectRender)->LeftEdge;

        right = left + gad->Width - 1;
        bottom = top + gad->Height - 1;

        /* let's do some clipping now */

        if (left >= w->Width) continue;
        if (top >= w->Height) continue;
        if (right < 0) continue;
        if (bottom < 0) continue;

        if (left < 0) left = 0;
        if (top < 0) top = 0;
        if (right > w->Width) right = w->Width;
        if (top > w->Height) top = w->Height;

        /* sanity check */

        if (right < left) continue;
        if (bottom < top) continue;

        /* clip this gadget ? */

        if (top >= w->Height - 1 - w->BorderBottom) qualified = TRUE;
        if (left >= w->Width - 1 - w->BorderRight) qualified = TRUE;
        if (top + gad->Height - 1 <= w->BorderTop) qualified = TRUE;
        if (left + gad->Width - 1 <= w->BorderLeft) qualified = TRUE;

        if (qualified)
        {
            struct Rectangle rect;
            
            rect.MinX = left;
            rect.MinY = top;
            rect.MaxX = right;
            rect.MaxY = bottom;

            OrRectRegion(region,&rect);

        }

    }
};
#endif

