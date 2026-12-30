#ifndef SDSPI_INTERN_H
#define SDSPI_INTERN_H

/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: sdspi.device: the Mirage 2000's SD card, through its SPI port.
*/

#include <exec/devices.h>
#include <exec/lists.h>
#include <exec/semaphores.h>

/*
 * The SD card's SPI controller (the Mirage 2000 project's rtl/io/spi.v and
 * sw/include/mirage2000.h): one byte at a time, the card selected by CTRL;
 * and its block collector, which takes in whole blocks by itself (STREAM).
 */
#define SDSPI_BASE      0xEF030000UL
#define SDSPI_DATA      0x00    /* write: send a byte; read: bit 31 BUSY, bits 7:0 the byte received */
#define SDSPI_CTRL      0x04    /* bit 0 CS (1 = selected); read: bit 1 PRESENT (a card in the slot) */
#define SDSPI_DIVIDER   0x08    /* SCK = clock / (2 x (DIVIDER + 1)) */
#define SDSPI_STREAM    0x0C    /* write: bit 0 RUN; read: bit 0 RUN, bit 1 ERROR, bits 6:4 blocks waiting */
#define SDSPI_WORD      0x10    /* the next 4 bytes of those blocks */
#define SDSPI_RUN       (1UL << 0)
#define SDSPI_ERROR     (1UL << 1)
#define SDSPI_WAITING   (7UL << 4)
#define SDSPI_BUSY      (1UL << 31)
#define SDSPI_CS        (1UL << 0)
#define SDSPI_PRESENT   (1UL << 1)

#define SDSPI_DIV_SLOW  185     /* 399 kHz at 148.5 MHz: cards start slowly */
#define SDSPI_DIV_FAST  2       /* 24.75 MHz */

#define SDSPI_BLOCK     512

struct SDSPIBase
{
    struct Device           dev;
    struct SignalSemaphore  lock;       /* one transfer at a time */
    BOOL                    present;    /* a card answered at start-up */
    BOOL                    collector;  /* the controller has the block collector */
    BOOL                    blockaddr;  /* SDHC/SDXC: addressed in blocks; SDSC: in bytes */
    ULONG                   blocks;     /* the card's size in 512-byte blocks */
    ULONG                   changes;    /* TD_CHANGENUM */
    struct List             changeints; /* TD_ADDCHANGEINT requests (no hot plugging yet) */
};

#endif /* SDSPI_INTERN_H */
