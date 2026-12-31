#ifndef SDSPI_INTERN_H
#define SDSPI_INTERN_H

/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: sdspi.device: the Mirage 2000's SD card.
*/

#include <exec/devices.h>
#include <exec/lists.h>
#include <exec/semaphores.h>

/*
 * The SD card's controller (the Mirage 2000 project's rtl/io/sdhost.v, which
 * explains all of it, and sw/include/mirage2000.h). It speaks the card's own
 * language, over one command wire and four data wires, and makes and checks
 * all checksums; whole blocks go through its queue (4 of them fit).
 */
#define SDSPI_BASE      0xEF030000UL
#define SDSPI_CMD       0x00    /* write: a command, with SDSPI_REPLY, _LONG; read: _BUSY, _NONE, _SUM */
#define SDSPI_ARG       0x04    /* its argument */
#define SDSPI_ANSWER    0x08    /* its answer: 4 longs, the last bits of it in the first */
#define SDSPI_CTRL      0x18    /* bits 7:0 DIVIDER, 10:8 SAMPLE, _WIDE, _CLOCK; read: _PRESENT */
#define SDSPI_DATA      0x1C    /* write: _READ, _WRITE, _SMALL or 0; read: the state, and its name */
#define SDSPI_QUEUE     0x20    /* the next 4 bytes of the blocks */

#define SDSPI_REPLY     (1UL << 6)
#define SDSPI_LONG      (1UL << 7)
#define SDSPI_BUSY      (1UL << 31)
#define SDSPI_NONE      (1UL << 0)  /* no answer came */
#define SDSPI_SUM       (1UL << 1)  /* its checksum was wrong */

#define SDSPI_DIVIDER   0xFFUL      /* SCK = clock / (2 x (DIVIDER + 1)) */
#define SDSPI_SAMPLE(n) ((ULONG)(n) << 8)   /* when to look at the card's wires */
#define SDSPI_WIDE      (1UL << 11) /* four data wires */
#define SDSPI_CLOCK     (1UL << 12) /* SCK runs all the time */
#define SDSPI_PRESENT   (1UL << 31) /* a card in the slot */

#define SDSPI_READ      (1UL << 0)
#define SDSPI_WRITE     (1UL << 1)
#define SDSPI_SMALL     (1UL << 2)  /* blocks of 64 bytes */
#define SDSPI_ERROR     (1UL << 1)  /* it stopped: a wrong checksum, a block refused */
#define SDSPI_HOLD      (1UL << 2)  /* the card is busy */
#define SDSPI_WRITTEN   (1UL << 3)  /* all that was given has been written */
#define SDSPI_WAITING   (7UL << 4)  /* whole blocks in the queue */
#define SDSPI_TROUBLE   0xE4380000UL    /* the card's status: the bits that mean a transfer failed */
#define SDSPI_NAME      0x5344UL    /* bits 31:16: "SD" */

/* Speeds, from a master clock of 148.5 MHz, and when to look at the wires: the
   card sends after SCK falls, but in high-speed mode after it rises */
#define SDSPI_SLOW      (185 | SDSPI_SAMPLE(1) | SDSPI_CLOCK)   /* 400 kHz: cards start slowly */
#define SDSPI_NORMAL    (2 | SDSPI_SAMPLE(2) | SDSPI_CLOCK)     /* 25 MHz */
#define SDSPI_HIGH      (2 | SDSPI_SAMPLE(5) | SDSPI_CLOCK)     /* 25 MHz, in high-speed mode */
#define SDSPI_TOP       (1 | SDSPI_CLOCK)                       /* 37 MHz: SAMPLE is found by trying */

#define SDSPI_BLOCK     512

struct SDSPIBase
{
    struct Device           dev;
    struct SignalSemaphore  lock;       /* one transfer at a time */
    BOOL                    present;    /* a card answered at start-up */
    ULONG                   ctrl;       /* CTRL: the speed this card turned out to manage */
    ULONG                   safe;       /* ... and the slower one that always works */
    ULONG                   rca;        /* the card's address (bits 31..16) */
    BOOL                    blockaddr;  /* SDHC/SDXC: addressed in blocks; SDSC: in bytes */
    ULONG                   blocks;     /* the card's size in 512-byte blocks */
    ULONG                   changes;    /* TD_CHANGENUM */
    struct List             changeints; /* TD_ADDCHANGEINT requests (no hot plugging yet) */
};

#endif /* SDSPI_INTERN_H */
