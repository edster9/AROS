/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: sdspi.device: the Mirage 2000's SD card.

    The card is spoken to in its native mode, over four data wires (it was SPI
    until the machine got a controller for this, hence the device's name). It's
    started again from the beginning, though the boot ROM has used it: CMD0,
    CMD8, ACMD41, CMD2 and CMD3 (it takes an address), CMD9 (its size), CMD7,
    ACMD6 (four wires), CMD6 (high speed). Then CMD18 and CMD25 move as many
    blocks as asked for, until CMD12. At start-up
    the whole card is offered to DOS as a disk with no file system of its own
    (MakeDosNode, AddBootNode), and dosboot's partition scan mounts the
    partitions on it (a FAT32 card formatted on a PC: fat-handler).

    Transfers run in the caller's task (DOS's handler), one at a time; there is
    no hot plugging yet: the card present at start-up is the card.
*/

#define DEBUG 0
#include <aros/debug.h>

#include <aros/symbolsets.h>
#include <exec/errors.h>
#include <exec/io.h>
#include <exec/memory.h>
#include <devices/newstyle.h>
#include <devices/trackdisk.h>
#include <dos/filehandler.h>
#include <libraries/expansion.h>
#include <proto/exec.h>
#include <proto/expansion.h>
#include <string.h>

#include "sdspi_intern.h"

#include LC_LIBDEFS_FILE

/* ---------------------------------------------------------------- */
/* The card                                                          */
/* ---------------------------------------------------------------- */

static inline void sd_put(ULONG reg, ULONG value)
{
    *(volatile ULONG *)(SDSPI_BASE + reg) = value;
}

static inline ULONG sd_get(ULONG reg)
{
    return *(volatile ULONG *)(SDSPI_BASE + reg);
}

/* A command. 0: answered (or it has no answer); else SDSPI_NONE, SDSPI_SUM. */
static ULONG sd_cmd(ULONG cmd, ULONG arg)
{
    ULONG s;

    sd_put(SDSPI_ARG, arg);
    sd_put(SDSPI_CMD, cmd);
    while ((s = sd_get(SDSPI_CMD)) & SDSPI_BUSY)
        ;
    return s & (SDSPI_NONE | SDSPI_SUM);
}

/* The 32 bits that an answer carries */
static ULONG sd_value(void)
{
    return (sd_get(SDSPI_ANSWER + 4) << 24) | (sd_get(SDSPI_ANSWER) >> 8);
}

/* The card holds a data wire low while it's busy; up to 250 ms when it writes.
   (Each look takes a quarter of a microsecond or so.) */
static BOOL sd_ready(void)
{
    ULONG i;

    for (i = 0; i < 4000000; i++)
        if (!(sd_get(SDSPI_DATA) & SDSPI_HOLD))
            return TRUE;
    return FALSE;
}

/* Wait for a block (or an error). TRUE: at least one is in the queue. */
static BOOL sd_block(void)
{
    ULONG i, state;

    for (i = 0; i < 1000000; i++)       /* (a card may take 100 ms) */
    {
        state = sd_get(SDSPI_DATA);
        if (state & (SDSPI_WAITING | SDSPI_ERROR))
            return (state & SDSPI_WAITING) != 0;
    }
    return FALSE;
}

/* The end of a transfer of many blocks. */
static BOOL sd_stop(void)
{
    BOOL ok;

    sd_put(SDSPI_DATA, 0);
    ok = sd_cmd(12 | SDSPI_REPLY, 0) == 0;
    return sd_ready() && ok;
}

/* Blocks from the card, as many as arrive well. dst == NULL: they're only counted. */
static ULONG sd_read(struct SDSPIBase *base, ULONG block, UBYTE *dst, ULONG count)
{
    ULONG got = 0, i;

    sd_put(SDSPI_DATA, SDSPI_READ);     /* listening before the card is asked */
    if (sd_cmd(18 | SDSPI_REPLY, base->blockaddr ? block : block * SDSPI_BLOCK) == 0)
        for (; got < count && sd_block(); got++)
        {
            if (!dst)
            {
                for (i = 0; i < SDSPI_BLOCK / 4; i++)
                    sd_get(SDSPI_QUEUE);
                continue;
            }
            if (((IPTR)dst & 3) == 0)
            {
                ULONG *d = (ULONG *)dst;

                for (i = 0; i < SDSPI_BLOCK / 4; i++)
                    d[i] = sd_get(SDSPI_QUEUE);
            }
            else
                for (i = 0; i < SDSPI_BLOCK; i += 4)
                {
                    ULONG w = sd_get(SDSPI_QUEUE);

                    dst[i] = w;
                    dst[i + 1] = w >> 8;
                    dst[i + 2] = w >> 16;
                    dst[i + 3] = w >> 24;
                }
            dst += SDSPI_BLOCK;
        }
    sd_stop();
    return got;
}

/* Blocks to the card. TRUE: it took every one of them, and has written them. */
static BOOL sd_write(struct SDSPIBase *base, ULONG block, const UBYTE *src, ULONG count)
{
    ULONG done, i, state = 0;

    if (sd_cmd(25 | SDSPI_REPLY, base->blockaddr ? block : block * SDSPI_BLOCK) != 0)
    {
        sd_stop();                      /* (it may have understood after all) */
        return FALSE;
    }
    sd_put(SDSPI_DATA, SDSPI_WRITE);
    for (done = 0; done < count; done++)
    {
        for (i = 0; i < 4000000; i++)   /* room for one more? */
        {
            state = sd_get(SDSPI_DATA);
            if ((state & SDSPI_ERROR) || (state & SDSPI_WAITING) < (4UL << 4))
                break;
        }
        if ((state & SDSPI_ERROR) || i == 4000000)
            break;
        if (((IPTR)src & 3) == 0)
        {
            const ULONG *s = (const ULONG *)src;

            for (i = 0; i < SDSPI_BLOCK / 4; i++)
                sd_put(SDSPI_QUEUE, s[i]);
        }
        else
            for (i = 0; i < SDSPI_BLOCK; i += 4)
                sd_put(SDSPI_QUEUE, src[i] | ((ULONG)src[i + 1] << 8) |
                                    ((ULONG)src[i + 2] << 16) | ((ULONG)src[i + 3] << 24));
        src += SDSPI_BLOCK;
    }
    if (done == count)
        for (i = 0; i < 4000000; i++)
        {
            state = sd_get(SDSPI_DATA);
            if (state & (SDSPI_ERROR | SDSPI_WRITTEN))
                break;
        }
    if (!sd_stop() || done < count || (state & (SDSPI_ERROR | SDSPI_WRITTEN)) != SDSPI_WRITTEN)
        return FALSE;
    /* It took them all, but did it store them? (Its status: protected, worn out, ...) */
    return sd_cmd(13 | SDSPI_REPLY, base->rca) == 0 && !(sd_value() & SDSPI_TROUBLE);
}

/* CMD6: high speed, if the card can. Its answer is a block of 64 bytes. */
static BOOL sd_high_speed(void)
{
    ULONG w[16], i;
    BOOL ok = FALSE;

    sd_put(SDSPI_DATA, SDSPI_READ | SDSPI_SMALL);
    if (sd_cmd(6 | SDSPI_REPLY, 0x80FFFFF1) == 0 && sd_block())
    {
        for (i = 0; i < 16; i++)
            w[i] = sd_get(SDSPI_QUEUE);
        ok = (w[4] & 0x0F) == 1;        /* byte 16: what group 1 is set to now */
    }
    sd_put(SDSPI_DATA, 0);
    return ok;
}

/*
 * 37 MHz: a bit is on the wire for four of the controller's clocks, and it takes
 * about as long to get here. So try each moment to look at the wires, with blocks
 * whose checksums tell, and take the middle of those that work.
 */
static BOOL sd_find_sample(struct SDSPIBase *base)
{
    ULONG good = 0, s, run = 0, longest = 0, best = 0;

    for (s = 0; s < 8; s++)
    {
        sd_put(SDSPI_CTRL, SDSPI_TOP | SDSPI_SAMPLE(s) | SDSPI_WIDE);
        if (sd_read(base, 0, NULL, 16) == 16)
            good |= 1UL << s;
        sd_put(SDSPI_CTRL, base->safe); /* whatever happened: quiet again */
        sd_cmd(12 | SDSPI_REPLY, 0);    /* (no answer if it has stopped already) */
        sd_ready();
    }
    for (s = 0; s < 8; s++)
    {
        run = (good & (1UL << s)) ? run + 1 : 0;
        if (run > longest)
        {
            longest = run;
            best = s - run / 2;
        }
    }
    bug("[sdspi] 37 MHz: moments that work %02lx, taking %lu\n", good, best);
    if (longest < 2)
        return FALSE;
    base->ctrl = SDSPI_TOP | SDSPI_SAMPLE(best) | SDSPI_WIDE;
    return TRUE;
}

/* Wake the card and bring it to full speed. Its size from the CSD. */
static BOOL sd_start(struct SDSPIBase *base)
{
    ULONG csd[4];
    ULONG ocr = 0, i;

    if ((sd_get(SDSPI_DATA) >> 16) != SDSPI_NAME)
    {
        bug("[sdspi] this machine's SD card controller is an older one\n");
        return FALSE;
    }
    if (!(sd_get(SDSPI_CTRL) & SDSPI_PRESENT))
    {
        D(bug("[sdspi] no card\n"));
        return FALSE;
    }

    sd_put(SDSPI_DATA, 0);
    sd_put(SDSPI_CTRL, SDSPI_SLOW);
    for (i = 0; i < 8000; i++)          /* 74 clocks or more to wake it: 185 microseconds */
        sd_get(SDSPI_DATA);

    sd_cmd(0, 0);                       /* "start again": it has no answer */
    if (sd_cmd(8 | SDSPI_REPLY, 0x1AA) != 0 || (sd_value() & 0xFFF) != 0x1AA)
    {
        bug("[sdspi] no card, or an SD 1.x one (not supported)\n");
        goto fail;
    }
    for (i = 0; i < 5000 && !(ocr >> 31); i++)      /* (up to a second) */
    {
        if (sd_cmd(55 | SDSPI_REPLY, 0) != 0)
            continue;
        /* we take high-capacity cards. (This answer has no checksum.) */
        if (!(sd_cmd(41 | SDSPI_REPLY, 0x40FF8000) & SDSPI_NONE))
            ocr = sd_value();
    }
    if (!(ocr >> 31))
    {
        bug("[sdspi] the card doesn't finish starting (ACMD41)\n");
        goto fail;
    }
    base->blockaddr = (ocr >> 30) & 1;              /* CCS: SDHC or SDXC */

    if (sd_cmd(2 | SDSPI_REPLY | SDSPI_LONG, 0) != 0 || sd_cmd(3 | SDSPI_REPLY, 0) != 0)
        goto fail;
    base->rca = sd_value() & 0xFFFF0000;

    /* The size: CSD version 2 (SDHC, SDXC): (C_SIZE + 1) x 512 KB;
       version 1: (C_SIZE + 1) x 2^(C_SIZE_MULT + 2) x 2^READ_BL_LEN bytes.
       (csd[n]: its bits 32n + 31 .. 32n) */
    if (sd_cmd(9 | SDSPI_REPLY | SDSPI_LONG, base->rca) != 0)
        goto fail;
    for (i = 0; i < 4; i++)
        csd[i] = sd_get(SDSPI_ANSWER + 4 * i);
    if ((csd[3] >> 30) == 1)
        base->blocks = ((((csd[2] & 0x3F) << 16) | (csd[1] >> 16)) + 1) * 1024;
    else
    {
        ULONG c_size = ((csd[2] & 0x3FF) << 2) | (csd[1] >> 30);
        ULONG mult = (csd[1] >> 15) & 7;
        ULONG bl_len = (csd[2] >> 16) & 0x0F;

        base->blocks = ((c_size + 1) << (mult + 2)) << bl_len >> 9;
    }

    if (sd_cmd(7 | SDSPI_REPLY, base->rca) != 0 || !sd_ready())
        goto fail;
    if (!base->blockaddr && sd_cmd(16 | SDSPI_REPLY, SDSPI_BLOCK) != 0)
        goto fail;
    if (sd_cmd(55 | SDSPI_REPLY, base->rca) != 0 || sd_cmd(6 | SDSPI_REPLY, 2) != 0)
        goto fail;
    base->ctrl = base->safe = SDSPI_NORMAL | SDSPI_WIDE;
    sd_put(SDSPI_CTRL, base->ctrl);
    if (sd_high_speed())
    {
        base->ctrl = base->safe = SDSPI_HIGH | SDSPI_WIDE;
        sd_put(SDSPI_CTRL, base->ctrl);
        sd_find_sample(base);
        sd_put(SDSPI_CTRL, base->ctrl);
    }
    return base->blocks != 0;

fail:
    sd_put(SDSPI_CTRL, 185);            /* its clock stops */
    return FALSE;
}

/* ---------------------------------------------------------------- */
/* The device                                                        */
/* ---------------------------------------------------------------- */

/* Offer the whole card to DOS: a disk without a file system, whose
   partitions dosboot's scan mounts. */
static void AddCard(struct SDSPIBase *base)
{
    struct Library *ExpansionBase = OpenLibrary("expansion.library", 41);
    IPTR pp[4 + DE_BOOTBLOCKS + 1];
    struct DeviceNode *devnode;

    if (!ExpansionBase)
        return;

    memset(pp, 0, sizeof(pp));
    pp[0] = (IPTR)"SD0";
    pp[1] = (IPTR)MOD_NAME_STRING;
    pp[2] = 0;                                  /* unit */
    pp[3] = 0;                                  /* flags */
    pp[DE_TABLESIZE    + 4] = DE_BOOTBLOCKS;
    pp[DE_SIZEBLOCK    + 4] = SDSPI_BLOCK / 4;  /* in longwords */
    pp[DE_NUMHEADS     + 4] = 1;
    pp[DE_SECSPERBLOCK + 4] = 1;
    pp[DE_BLKSPERTRACK + 4] = 1;
    pp[DE_RESERVEDBLKS + 4] = 2;
    pp[DE_LOWCYL       + 4] = 0;
    pp[DE_HIGHCYL      + 4] = base->blocks - 1;
    pp[DE_NUMBUFFERS   + 4] = 10;
    pp[DE_BUFMEMTYPE   + 4] = MEMF_PUBLIC;
    pp[DE_MAXTRANSFER  + 4] = 0x00200000;
    pp[DE_MASK         + 4] = 0xFFFFFFFE;
    pp[DE_BOOTPRI      + 4] = 0;
    pp[DE_DOSTYPE      + 4] = 0;
    pp[DE_BOOTBLOCKS   + 4] = 2;

    devnode = MakeDosNode(pp);
    if (devnode)
    {
        AddBootNode(0, 0, devnode, NULL);
        bug("[sdspi] SD card: %lu MB (%s), %s MHz x 4\n", base->blocks / 2048,
            base->blockaddr ? "SDHC/SDXC" : "SDSC",
            (base->ctrl & SDSPI_DIVIDER) == 1 ? "37" : "25");
    }
    CloseLibrary(ExpansionBase);
}

static int GM_UNIQUENAME(Init)(LIBBASETYPEPTR LIBBASE)
{
    InitSemaphore(&LIBBASE->lock);
    NEWLIST(&LIBBASE->changeints);

    LIBBASE->present = sd_start(LIBBASE);
    if (LIBBASE->present)
        AddCard(LIBBASE);
    return TRUE;
}

static int GM_UNIQUENAME(Open)(LIBBASETYPEPTR LIBBASE, struct IOExtTD *iotd, ULONG unitnum, ULONG flags)
{
    if (unitnum != 0)
    {
        iotd->iotd_Req.io_Error = IOERR_OPENFAIL;
        return FALSE;
    }
    iotd->iotd_Req.io_Unit = (struct Unit *)LIBBASE;    /* one unit: the slot */
    iotd->iotd_Req.io_Error = 0;
    return TRUE;
}

ADD2INITLIB(GM_UNIQUENAME(Init), 0)
ADD2OPENDEV(GM_UNIQUENAME(Open), 0)

/* Read or write io_Length bytes at a byte offset. */
static BYTE Transfer(struct SDSPIBase *base, struct IOExtTD *iotd, UQUAD offset, BOOL write)
{
    UBYTE *buf = iotd->iotd_Req.io_Data;
    ULONG len = iotd->iotd_Req.io_Length;
    ULONG block, done, tries;

    iotd->iotd_Req.io_Actual = 0;
    if (!base->present)
        return TDERR_DiskChanged;
    if ((offset | len) & (SDSPI_BLOCK - 1))
        return IOERR_BADLENGTH;
    if (offset / SDSPI_BLOCK + len / SDSPI_BLOCK > base->blocks)
        return TDERR_SeekError;

    block = offset / SDSPI_BLOCK;
    ObtainSemaphore(&base->lock);
    done = 0;
    /* What didn't go well is done again, the later times at the speed that always works */
    for (tries = 0; tries < 6 && done < len; tries++)
    {
        ULONG count = (len - done) / SDSPI_BLOCK;

        if (tries == 3)
            sd_put(SDSPI_CTRL, base->safe);
        if (write)
        {
            if (sd_write(base, block, buf + done, count))
                done = len;
        }
        else
        {
            ULONG got = sd_read(base, block, buf + done, count);

            block += got;
            done += got * SDSPI_BLOCK;
        }
        if (done < len)
            bug("[sdspi] %s at block %lu didn't go well: again\n", write ? "writing" : "reading", block);
    }
    if (tries > 3)
        sd_put(SDSPI_CTRL, base->ctrl);
    if (done < len)
    {
        ReleaseSemaphore(&base->lock);
        iotd->iotd_Req.io_Actual = done;
        return write ? TDERR_WriteProt : TDERR_NotSpecified;
    }
    ReleaseSemaphore(&base->lock);
    iotd->iotd_Req.io_Actual = len;
    return 0;
}

static const UWORD SupportedCommands[] =
{
    CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR,
    TD_MOTOR, TD_SEEK, TD_FORMAT, TD_REMOVE, TD_CHANGENUM, TD_CHANGESTATE,
    TD_PROTSTATUS, TD_GETDRIVETYPE, TD_ADDCHANGEINT, TD_REMCHANGEINT, TD_GETGEOMETRY,
    TD_READ64, TD_WRITE64, TD_FORMAT64,
    NSCMD_DEVICEQUERY, NSCMD_TD_READ64, NSCMD_TD_WRITE64, NSCMD_TD_FORMAT64,
    0
};

AROS_LH1(void, BeginIO,
    AROS_LHA(struct IOExtTD *, iotd, A1),
    struct SDSPIBase *, LIBBASE, 5, SDSPI)
{
    AROS_LIBFUNC_INIT

    UQUAD offset = iotd->iotd_Req.io_Offset;
    BYTE err = 0;

    iotd->iotd_Req.io_Message.mn_Node.ln_Type = NT_MESSAGE;

    switch (iotd->iotd_Req.io_Command)
    {
    case TD_READ64:
    case NSCMD_TD_READ64:
        offset |= (UQUAD)iotd->iotd_Req.io_Actual << 32;
        /* fall through */
    case CMD_READ:
        err = Transfer(LIBBASE, iotd, offset, FALSE);
        break;

    case TD_WRITE64:
    case TD_FORMAT64:
    case NSCMD_TD_WRITE64:
    case NSCMD_TD_FORMAT64:
        offset |= (UQUAD)iotd->iotd_Req.io_Actual << 32;
        /* fall through */
    case CMD_WRITE:
    case TD_FORMAT:
        err = Transfer(LIBBASE, iotd, offset, TRUE);
        break;

    case TD_GETGEOMETRY:
        if (iotd->iotd_Req.io_Length < sizeof(struct DriveGeometry))
            err = IOERR_BADLENGTH;
        else
        {
            struct DriveGeometry *dg = (struct DriveGeometry *)iotd->iotd_Req.io_Data;

            memset(dg, 0, sizeof(*dg));
            dg->dg_SectorSize   = SDSPI_BLOCK;
            dg->dg_TotalSectors = LIBBASE->blocks;
            dg->dg_Cylinders    = LIBBASE->blocks;
            dg->dg_CylSectors   = 1;
            dg->dg_Heads        = 1;
            dg->dg_TrackSectors = 1;
            dg->dg_BufMemType   = MEMF_PUBLIC;
            dg->dg_DeviceType   = DG_DIRECT_ACCESS;
            dg->dg_Flags        = DGF_REMOVABLE;
            iotd->iotd_Req.io_Actual = sizeof(*dg);
        }
        break;

    case TD_CHANGESTATE:
        iotd->iotd_Req.io_Actual = LIBBASE->present ? 0 : 1;
        break;

    case TD_CHANGENUM:
        iotd->iotd_Req.io_Actual = LIBBASE->changes;
        break;

    case TD_PROTSTATUS:
        iotd->iotd_Req.io_Actual = 0;       /* not write-protected */
        break;

    case TD_GETDRIVETYPE:
        iotd->iotd_Req.io_Actual = DG_DIRECT_ACCESS;
        break;

    case TD_MOTOR:
        iotd->iotd_Req.io_Actual = 0;       /* "it was off": an SD card has no motor */
        break;

    case CMD_UPDATE:
    case CMD_CLEAR:
    case TD_SEEK:
    case TD_REMOVE:
        break;

    case TD_ADDCHANGEINT:
        /* Kept until TD_REMCHANGEINT (no card changes are seen yet) */
        Forbid();
        AddTail(&LIBBASE->changeints, &iotd->iotd_Req.io_Message.mn_Node);
        Permit();
        iotd->iotd_Req.io_Flags &= ~IOF_QUICK;
        return;

    case TD_REMCHANGEINT:
        Forbid();
        Remove(&iotd->iotd_Req.io_Message.mn_Node);
        Permit();
        break;

    case NSCMD_DEVICEQUERY:
        if (iotd->iotd_Req.io_Length < sizeof(struct NSDeviceQueryResult))
            err = IOERR_BADLENGTH;
        else
        {
            struct NSDeviceQueryResult *q = (struct NSDeviceQueryResult *)iotd->iotd_Req.io_Data;

            q->DevQueryFormat    = 0;
            q->SizeAvailable     = sizeof(struct NSDeviceQueryResult);
            q->DeviceType        = NSDEVTYPE_TRACKDISK;
            q->DeviceSubType     = 0;
            q->SupportedCommands = (UWORD *)SupportedCommands;
            iotd->iotd_Req.io_Actual = sizeof(struct NSDeviceQueryResult);
        }
        break;

    default:
        err = IOERR_NOCMD;
        break;
    }

    iotd->iotd_Req.io_Error = err;
    if (!(iotd->iotd_Req.io_Flags & IOF_QUICK))
        ReplyMsg(&iotd->iotd_Req.io_Message);

    AROS_LIBFUNC_EXIT
}

AROS_LH1(LONG, AbortIO,
    AROS_LHA(struct IOExtTD *, iotd, A1),
    struct SDSPIBase *, LIBBASE, 6, SDSPI)
{
    AROS_LIBFUNC_INIT

    /* Every transfer is finished by the time BeginIO() returns; only a change
       interrupt request waits, and TD_REMCHANGEINT is how it is taken back. */
    return IOERR_NOCMD;

    AROS_LIBFUNC_EXIT
}
