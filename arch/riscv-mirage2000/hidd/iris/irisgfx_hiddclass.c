/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Iris, the Mirage 2000's display chip: the driver and display classes.

    Iris always sends 1920 x 1080 at 60 Hz and scales the screen up by whole
    numbers, so the modes are the sizes that fill that picture exactly:
    1920 x 1080 (x1), 960 x 540 (x2, the desktop), 640 x 360 (x3, the main
    game mode), 480 x 270 (x4), 384 x 216 (x5) and 320 x 180 (x6). Each comes
    with 8-bit pixels (a palette of 256) and 16-bit ones (RGB 5:6:5).
*/

#define DEBUG 0
#include <aros/debug.h>

#include <proto/exec.h>
#include <proto/oop.h>
#include <proto/utility.h>
#include <exec/memory.h>
#include <hidd/hidd.h>
#include <hidd/gfx.h>
#include <oop/oop.h>
#include <utility/tagitem.h>
#include <stddef.h>
#include <string.h>

#include "irisgfx_intern.h"

#include LC_LIBDEFS_FILE

/* One 1080p frame is 2200 x 1125 clocks of 148.5 MHz. A mode scaled by s
   shows each pixel s times, so to AROS it looks like 1/s of that. */
#define MAKE_SYNC(name, s, descr)                               \
    struct TagItem sync_ ## name[] = {                          \
        { aHidd_Sync_PixelClock,  148500000 / (s)       },      \
        { aHidd_Sync_HDisp,       IRIS_WIDTH / (s)      },      \
        { aHidd_Sync_HSyncStart,  2008 / (s)            },      \
        { aHidd_Sync_HSyncEnd,    2052 / (s)            },      \
        { aHidd_Sync_HTotal,      2200 / (s)            },      \
        { aHidd_Sync_VDisp,       IRIS_HEIGHT / (s)     },      \
        { aHidd_Sync_VSyncStart,  1084 / (s)            },      \
        { aHidd_Sync_VSyncEnd,    1089 / (s)            },      \
        { aHidd_Sync_VTotal,      1125 / (s)            },      \
        { aHidd_Sync_Description, (IPTR)descr           },      \
        { TAG_DONE,               0                     } }

OOP_Object *IrisGfx__Root__New(OOP_Class *cl, OOP_Object *o, struct pRoot_New *msg)
{
    MAKE_SYNC(1920x1080, 1, "Iris:1920x1080");
    MAKE_SYNC(960x540,   2, "Iris:960x540");
    MAKE_SYNC(640x360,   3, "Iris:640x360");
    MAKE_SYNC(480x270,   4, "Iris:480x270");
    MAKE_SYNC(384x216,   5, "Iris:384x216");
    MAKE_SYNC(320x180,   6, "Iris:320x180");

    struct TagItem syncs[] =
    {
        { aHidd_DMEnum_SyncTags, (IPTR)sync_960x540   },
        { aHidd_DMEnum_SyncTags, (IPTR)sync_640x360   },
        { aHidd_DMEnum_SyncTags, (IPTR)sync_1920x1080 },
        { aHidd_DMEnum_SyncTags, (IPTR)sync_480x270   },
        { aHidd_DMEnum_SyncTags, (IPTR)sync_384x216   },
        { aHidd_DMEnum_SyncTags, (IPTR)sync_320x180   },
        { TAG_DONE,              0                    }
    };

    /* RGB 5:6:5 as a little-endian halfword: AROS's RGB16_LE */
    struct TagItem pftags_16bpp[] =
    {
        { aHidd_PixFmt_RedShift,      16                          },
        { aHidd_PixFmt_GreenShift,    21                          },
        { aHidd_PixFmt_BlueShift,     27                          },
        { aHidd_PixFmt_AlphaShift,    0                           },
        { aHidd_PixFmt_RedMask,       0x0000F800                  },
        { aHidd_PixFmt_GreenMask,     0x000007E0                  },
        { aHidd_PixFmt_BlueMask,      0x0000001F                  },
        { aHidd_PixFmt_AlphaMask,     0x00000000                  },
        { aHidd_PixFmt_ColorModel,    vHidd_ColorModel_TrueColor  },
        { aHidd_PixFmt_Depth,         16                          },
        { aHidd_PixFmt_BytesPerPixel, 2                           },
        { aHidd_PixFmt_BitsPerPixel,  16                          },
        { aHidd_PixFmt_StdPixFmt,     vHidd_StdPixFmt_RGB16_LE    },
        { aHidd_PixFmt_BitMapType,    vHidd_BitMapType_Chunky     },
        { TAG_DONE,                   0                           }
    };

    /* 0x00RRGGBB as a little-endian word (bytes B, G, R, 0): AROS's BGR032 */
    struct TagItem pftags_32bpp[] =
    {
        { aHidd_PixFmt_RedShift,      8                           },
        { aHidd_PixFmt_GreenShift,    16                          },
        { aHidd_PixFmt_BlueShift,     24                          },
        { aHidd_PixFmt_AlphaShift,    0                           },
        { aHidd_PixFmt_RedMask,       0x00FF0000                  },
        { aHidd_PixFmt_GreenMask,     0x0000FF00                  },
        { aHidd_PixFmt_BlueMask,      0x000000FF                  },
        { aHidd_PixFmt_AlphaMask,     0x00000000                  },
        { aHidd_PixFmt_ColorModel,    vHidd_ColorModel_TrueColor  },
        { aHidd_PixFmt_Depth,         24                          },
        { aHidd_PixFmt_BytesPerPixel, 4                           },
        { aHidd_PixFmt_BitsPerPixel,  32                          },
        { aHidd_PixFmt_StdPixFmt,     vHidd_StdPixFmt_BGR032      },
        { aHidd_PixFmt_BitMapType,    vHidd_BitMapType_Chunky     },
        { TAG_DONE,                   0                           }
    };

    /* One byte a pixel, through the palette */
    struct TagItem pftags_8bpp[] =
    {
        { aHidd_PixFmt_RedShift,      8                           },
        { aHidd_PixFmt_GreenShift,    16                          },
        { aHidd_PixFmt_BlueShift,     24                          },
        { aHidd_PixFmt_AlphaShift,    0                           },
        { aHidd_PixFmt_RedMask,       0x00FF0000                  },
        { aHidd_PixFmt_GreenMask,     0x0000FF00                  },
        { aHidd_PixFmt_BlueMask,      0x000000FF                  },
        { aHidd_PixFmt_AlphaMask,     0x00000000                  },
        { aHidd_PixFmt_ColorModel,    vHidd_ColorModel_Palette    },
        { aHidd_PixFmt_CLUTMask,      0x000000FF                  },
        { aHidd_PixFmt_CLUTShift,     0                           },
        { aHidd_PixFmt_Depth,         8                           },
        { aHidd_PixFmt_BytesPerPixel, 1                           },
        { aHidd_PixFmt_BitsPerPixel,  8                           },
        { aHidd_PixFmt_StdPixFmt,     vHidd_StdPixFmt_LUT8        },
        { aHidd_PixFmt_BitMapType,    vHidd_BitMapType_Chunky     },
        { TAG_DONE,                   0                           }
    };

    struct TagItem modetags[] =
    {
        { aHidd_DMEnum_PixFmtTags, (IPTR)pftags_8bpp  },
        { aHidd_DMEnum_PixFmtTags, (IPTR)pftags_16bpp },
        { aHidd_DMEnum_PixFmtTags, (IPTR)pftags_32bpp },
        { TAG_MORE,                (IPTR)syncs        },
        { TAG_DONE,                0                  }
    };

    struct TagItem newtags[] =
    {
        { aHidd_Name,         (IPTR)"irisgfx.hidd"                    },
        { aHidd_HardwareName, (IPTR)"Iris, the Mirage 2000's display chip" },
        { aHidd_ProducerName, (IPTR)"The Mirage 2000 project"         },
        { TAG_MORE,           (IPTR)msg->attrList                     }
    };
    struct pRoot_New newmsg;

    /* One Iris, one driver object */
    if (XSD(cl)->gfxhidd)
        return NULL;

    newmsg.mID = msg->mID;
    newmsg.attrList = newtags;

    o = (OOP_Object *)OOP_DoSuperMethod(cl, o, (OOP_Msg)&newmsg);
    if (o)
    {
        struct TagItem displaytags[] =
        {
            { aHidd_Display_GfxHidd,  (IPTR)o        },
            { aHidd_Display_ModeTags, (IPTR)modetags },
            { TAG_DONE,               0              }
        };

        XSD(cl)->gfxhidd = o;
        XSD(cl)->display = OOP_NewObject(XSD(cl)->displayclass, NULL, displaytags);
        D(bug("[IrisGfx] driver %p, display %p\n", o, XSD(cl)->display));
        if (!XSD(cl)->display)
        {
            OOP_MethodID dispose_mid = XSD(cl)->mid_Dispose;

            OOP_CoerceMethod(cl, o, (OOP_Msg)&dispose_mid);
            XSD(cl)->gfxhidd = NULL;
            o = NULL;
        }
    }
    return o;
}

VOID IrisGfx__Root__Dispose(OOP_Class *cl, OOP_Object *o, OOP_Msg msg)
{
    XSD(cl)->gfxhidd = NULL;
    XSD(cl)->display = NULL;
    OOP_DoSuperMethod(cl, o, msg);
}

VOID IrisGfx__Root__Get(OOP_Class *cl, OOP_Object *o, struct pRoot_Get *msg)
{
    ULONG idx;

    if (IS_GFX_ATTR(msg->attrID, idx))
    {
        switch (idx)
        {
        case aoHidd_Gfx_NoFrameBuffer:
            /* Iris shows a screen's own bitmap: nothing to copy into */
            *msg->storage = TRUE;
            return;

        case aoHidd_Gfx_DisplayDefault:
            *msg->storage = (IPTR)XSD(cl)->display;
            return;

        case aoHidd_Gfx_SupportsHWCursor:
            /* Iris draws the pointer itself (otherwise AROS wraps every screen
               in a bitmap that draws a software one into it) */
            *msg->storage = TRUE;
            return;
        }
    }
    OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
}

/* ---------------------------------------------------------------- */
/* The display                                                       */
/* ---------------------------------------------------------------- */

VOID IrisGfxDisplay__Root__Get(OOP_Class *cl, OOP_Object *o, struct pRoot_Get *msg)
{
    ULONG idx;

    Hidd_Display_Switch(msg->attrID, idx)
    {
    case aoHidd_Display_Name:
        *msg->storage = (IPTR)"Iris";
        return;

    case aoHidd_Display_SpriteTypes:
        /* Three colours and transparent, the Amiga's own pointer */
        *msg->storage = vHidd_SpriteType_3Plus1;
        return;
    }
    OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
}

/* The mode a screen gets when it asks for nothing in particular (Workbench):
   the desktop, 960 x 540 shown x2, 256 colours. (The base class would say
   800 x 600, and only 1920 x 1080 is that big.) */
VOID IrisGfxDisplay__Hidd_Display__NominalDimensions(OOP_Class *cl, OOP_Object *o,
                                                     struct pHidd_Display_NominalDimensions *msg)
{
    if (msg->width)
        *msg->width = IRIS_WIDTH / 2;
    if (msg->height)
        *msg->height = IRIS_HEIGHT / 2;
    if (msg->depth)
        *msg->depth = 24;               /* the Workbench in 16.7 million colours (Day 5: 32 MB of chip RAM) */
}

/* ---------------------------------------------------------------- */
/* The mouse pointer                                                 */
/* ---------------------------------------------------------------- */

/* Put Iris's cursor where AROS wants the pointer (or hide it). Iris can't place
   it left of or above the picture's edge: a pointer partly off the top or left
   is drawn at the edge. */
void IrisPlaceCursor(struct IrisGfx_staticdata *xsd)
{
    LONG x = ((LONG)xsd->cursorx + xsd->hotx) * xsd->scalex;
    LONG y = ((LONG)xsd->cursory + xsd->hoty) * xsd->scaley;

    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > IRIS_WIDTH - 1)  x = IRIS_WIDTH - 1;
    if (y > IRIS_HEIGHT - 1) y = IRIS_HEIGHT - 1;
    iris_write(IRIS_CURSOR_POS, (ULONG)y << 16 | (ULONG)x);
    iris_write(IRIS_CURSOR_CTRL, (ULONG)xsd->scalex << 8 | (xsd->cursorvisible ? 1 : 0));
}

BOOL IrisGfxDisplay__Hidd_Display__GetMaxSpriteSize(OOP_Class *cl, OOP_Object *o,
                                                   struct pHidd_Display_GetMaxSpriteSize *msg)
{
    if (!(msg->Type & vHidd_SpriteType_3Plus1))
        return FALSE;
    *msg->Width  = IRIS_CURSOR_SIZE;
    *msg->Height = IRIS_CURSOR_SIZE;
    return TRUE;
}

/* The pointer's image: up to 32 x 32 pixels of colours 0 (transparent) to 3. */
BOOL IrisGfxDisplay__Hidd_Display__SetCursorShape(OOP_Class *cl, OOP_Object *o,
                                                  struct pHidd_Display_SetCursorShape *msg)
{
    struct IrisGfx_staticdata *xsd = XSD(cl);
    UBYTE pixels[IRIS_CURSOR_SIZE * IRIS_CURSOR_SIZE];
    IPTR width = 0, height = 0, entries = 0;
    OOP_Object *cmap = NULL;
    ULONG row, col, i;

    if (!msg->shape)
    {
        xsd->cursorvisible = FALSE;
        IrisPlaceCursor(xsd);
        return TRUE;
    }

    OOP_GetAttr(msg->shape, aHidd_BitMap_Width, &width);
    OOP_GetAttr(msg->shape, aHidd_BitMap_Height, &height);
    OOP_GetAttr(msg->shape, aHidd_BitMap_ColorMap, (IPTR *)&cmap);
    if (width > IRIS_CURSOR_SIZE)  width = IRIS_CURSOR_SIZE;
    if (height > IRIS_CURSOR_SIZE) height = IRIS_CURSOR_SIZE;

    memset(pixels, 0, sizeof(pixels));
    if (width && height)
        HIDD_BM_GetImageLUT(msg->shape, pixels, IRIS_CURSOR_SIZE, 0, 0, width, height, NULL);

    for (row = 0; row < IRIS_CURSOR_SIZE; row++)
    {
        ULONG w[2] = { 0, 0 };

        for (col = 0; col < IRIS_CURSOR_SIZE; col++)
        {
            ULONG p = pixels[row * IRIS_CURSOR_SIZE + col];

            if (p > 3)
                p = 3;
            w[col / 16] |= p << (30 - 2 * (col % 16));     /* leftmost pixel in the high bits */
        }
        iris_write(IRIS_CURSOR_SHAPE(2 * row), w[0]);
        iris_write(IRIS_CURSOR_SHAPE(2 * row + 1), w[1]);
    }

    if (cmap)
    {
        OOP_GetAttr(cmap, aHidd_ColorMap_NumEntries, &entries);
        for (i = 1; i < 4 && i < entries; i++)
        {
            HIDDT_Color c;

            if (HIDD_CM_GetColor(cmap, i, &c))
                iris_write(IRIS_CURSOR_COLOR(i), (ULONG)(c.red >> 8) << 16 | (ULONG)(c.green >> 8) << 8 | (c.blue >> 8));
        }
    }

    xsd->hotx = msg->xoffset;
    xsd->hoty = msg->yoffset;
    D(bug("[IrisGfx] pointer %lux%lu, hot spot %d,%d, %lu colours\n", width, height, msg->xoffset, msg->yoffset, entries));
    IrisPlaceCursor(xsd);
    return TRUE;
}

BOOL IrisGfxDisplay__Hidd_Display__SetCursorPos(OOP_Class *cl, OOP_Object *o, struct pHidd_Display_SetCursorPos *msg)
{
    struct IrisGfx_staticdata *xsd = XSD(cl);

    xsd->cursorx = msg->x;
    xsd->cursory = msg->y;
    IrisPlaceCursor(xsd);
    return TRUE;
}

VOID IrisGfxDisplay__Hidd_Display__SetCursorVisible(OOP_Class *cl, OOP_Object *o,
                                                    struct pHidd_Display_SetCursorVisible *msg)
{
    struct IrisGfx_staticdata *xsd = XSD(cl);

    xsd->cursorvisible = msg->visible ? TRUE : FALSE;
    IrisPlaceCursor(xsd);
}

/* Screens (displayable bitmaps) are ours; anything else is an ordinary chunky
   bitmap. */
OOP_Object *IrisGfxDisplay__Hidd_Display__CreateObject(OOP_Class *cl, OOP_Object *o,
                                                       struct pHidd_Display_CreateObject *msg)
{
    if (msg->cl == XSD(cl)->basebm &&
        GetTagData(aHidd_BitMap_Displayable, FALSE, msg->attrList))
    {
        struct TagItem tags[] =
        {
            { aHidd_BitMap_ClassPtr, (IPTR)XSD(cl)->bmclass },
            { TAG_MORE,              (IPTR)msg->attrList    }
        };
        struct pHidd_Display_CreateObject p;

        p.mID = msg->mID;
        p.cl = msg->cl;
        p.attrList = tags;
        return (OOP_Object *)OOP_DoSuperMethod(cl, o, (OOP_Msg)&p);
    }
    if (msg->cl == XSD(cl)->basebm)
    {
        OOP_Object *friend = (OOP_Object *)GetTagData(aHidd_BitMap_Friend, 0, msg->attrList);

        if (friend && (OOP_OCLASS(friend) == XSD(cl)->bmclass || OOP_OCLASS(friend) == XSD(cl)->membmclass))
        {
            struct TagItem tags[] =
            {
                { aHidd_BitMap_ClassPtr, (IPTR)XSD(cl)->membmclass },
                { TAG_MORE,              (IPTR)msg->attrList       }
            };
            struct pHidd_Display_CreateObject p;

            p.mID = msg->mID;
            p.cl = msg->cl;
            p.attrList = tags;
            return (OOP_Object *)OOP_DoSuperMethod(cl, o, (OOP_Msg)&p);
        }
    }
    return (OOP_Object *)OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
}

/* Show a screen: point Iris at its bitmap (no copying), or blank the display. */
OOP_Object *IrisGfxDisplay__Hidd_Display__Show(OOP_Class *cl, OOP_Object *o, struct pHidd_Display_Show *msg)
{
    struct IrisGfx_staticdata *xsd = XSD(cl);

    D(bug("[IrisGfx] Show(%p), was %p\n", msg->bitMap, xsd->visible));
    if (msg->bitMap && OOP_OCLASS(msg->bitMap) != xsd->bmclass)
    {
        bug("[IrisGfx] Show: %p is a %s, not one of our screens\n", msg->bitMap,
            OOP_OCLASS(msg->bitMap)->ClassNode.ln_Name ? OOP_OCLASS(msg->bitMap)->ClassNode.ln_Name : "(no name)");
        return (OOP_Object *)OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);
    }

    if (xsd->visible)
        ((struct IrisGfxBitMapData *)OOP_INST_DATA(xsd->bmclass, xsd->visible))->disp = FALSE;

    xsd->visible = msg->bitMap;
    if (msg->bitMap)
    {
        struct IrisGfxBitMapData *data = OOP_INST_DATA(xsd->bmclass, msg->bitMap);

        data->disp = TRUE;
        IrisUpdateRect(data, 0, 0, data->width, data->height);
        IrisShowBitMap(xsd, data);
    }
    else
        IrisBlank();

    return msg->bitMap;
}

/* Iris puts a screen anywhere on the display, with black around it: a screen
   dragged down is one register write, not a new picture each time. (AROS's
   compositor still draws the picture when another screen shows behind it.) */
ULONG IrisGfxDisplay__Hidd_Display__GetPlaneInfo(OOP_Class *cl, OOP_Object *o, struct pHidd_Display_GetPlaneInfo *msg)
{
    ULONG len = OOP_DoSuperMethod(cl, o, (OOP_Msg)msg);

    if (msg->index == 0 && len >= offsetof(struct HIDD_PlaneInfo, Flags) + sizeof(ULONG))
        msg->info->Flags |= PIF_ANY_POSITION;
    return len;
}

/* The bitmap has been moved to where it was asked to go; the compositor then
   says how far it may go. Uncomposed, the bitmap itself is on show: put it there. */
BOOL IrisGfxDisplay__Hidd_Display__ViewPortPositionChange(OOP_Class *cl, OOP_Object *o,
                                                          struct pHidd_Display_ViewPortPositionChange *msg)
{
    if (OOP_DoSuperMethod(cl, o, (OOP_Msg)msg))
        return TRUE;
    if (OOP_OCLASS(msg->bitMap) == XSD(cl)->bmclass)
    {
        struct TagItem tags[] =
        {
            { aHidd_BitMap_LeftEdge, *msg->x },
            { aHidd_BitMap_TopEdge,  *msg->y },
            { TAG_DONE,              0       }
        };

        OOP_SetAttrs(msg->bitMap, tags);
    }
    return FALSE;
}
