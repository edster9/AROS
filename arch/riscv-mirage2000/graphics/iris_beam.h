#ifndef IRIS_BEAM_H
#define IRIS_BEAM_H
/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: Iris, the Mirage 2000's display chip: her beam and her line interrupt
          (the driver's irisgfx_intern.h has the other registers).
*/
#define IRIS_REG(off)       (*(volatile ULONG *)(0xEF040000UL + (off)))
#define IRIS_SCALE          IRIS_REG(0x14)  /* bits 19:16: how many lines a screen's line takes */
#define IRIS_BEAM           IRIS_REG(0x1C)  /* bits 26:16 */
#define IRIS_STATUS         IRIS_REG(0x24)  /* write 1s to clear */
#define IRIS_IRQEN          IRIS_REG(0x28)
#define IRIS_LINE           IRIS_REG(0x30)  /* LINE is set when the beam gets there */
#define IRIS_AT_LINE        (1UL << 1)      /* STATUS, IRQEN */
#define IRIS_NO_LINE        2047
#define IRIS_IRQ            0
#define IRIS_HEIGHT         1080            /* lines with a picture */
#define IRIS_LINES          1125            /* ... with the gap */

static inline ULONG beam_line(void)
{
    return IRIS_BEAM >> 16 & 0x7FF;
}

static inline ULONG beam_scale(void)
{
    ULONG scale = IRIS_SCALE >> 16 & 15;

    return scale ? scale : 1;
}
#endif
