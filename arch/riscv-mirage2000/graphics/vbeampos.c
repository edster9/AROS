/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: Graphics function VBeamPos(), with the Mirage 2000's Iris
*/

#include <clib/graphics_protos.h>
#include "graphics_intern.h"
#include "iris_beam.h"

/*****************************************************************************

    NAME */
        AROS_LH0(LONG, VBeamPos,

/*  SYNOPSIS */

/*  LOCATION */
        struct GfxBase *, GfxBase, 64, Graphics)

/*  FUNCTION
        Where is the monitor's beam?

    RESULT
        The line it's on, in the shown screen's lines. After the picture's last
        one it goes on counting, until the next picture begins with 0.

******************************************************************************/
{
    AROS_LIBFUNC_INIT

    return beam_line() / beam_scale();

    AROS_LIBFUNC_EXIT
} /* VBeamPos */
