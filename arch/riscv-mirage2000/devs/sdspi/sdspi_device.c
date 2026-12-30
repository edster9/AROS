/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: sdspi.device: the Mirage 2000's SD card, through its SPI port.

    The card is spoken to in SPI mode, as the Mirage 2000's boot ROM does
    (sw/boot/boot.c there): CMD0, CMD8, ACMD41 and CMD58 to start it, CMD9
    for its size, CMD17 and CMD24 for one 512-byte block at a time. At start-up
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
/* SPI and the card                                                  */
/* ---------------------------------------------------------------- */

static inline void spi_write(ULONG reg, ULONG value)
{
    *(volatile ULONG *)(SDSPI_BASE + reg) = value;
}

static inline ULONG spi_read(ULONG reg)
{
    return *(volatile ULONG *)(SDSPI_BASE + reg);
}

/* Send a byte, and take the one that came back at the same time. */
static UBYTE xfer(UBYTE out)
{
    ULONG d;

    spi_write(SDSPI_DATA, out);
    while ((d = spi_read(SDSPI_DATA)) & SDSPI_BUSY)
        ;
    return d & 0xFF;
}

/* A command; its first answer byte (R1: 0 = all right, bit 0 = still idle). */
static UBYTE sd_cmd(UBYTE cmd, ULONG arg, UBYTE crc)
{
    UBYTE r = 0xFF;
    int i;

    xfer(0xFF);                     /* a byte of quiet before each command */
    xfer(0x40 | cmd);
    xfer(arg >> 24);
    xfer(arg >> 16);
    xfer(arg >> 8);
    xfer(arg);
    xfer(crc);                      /* only CMD0 and CMD8 check it in SPI mode */
    for (i = 0; i < 16 && (r & 0x80); i++)
        r = xfer(0xFF);
    return r;
}

/* Wait for a data block's start token ($FE); FALSE on an error token or none. */
static BOOL sd_token(void)
{
    ULONG i;
    UBYTE t = 0xFF;

    for (i = 0; i < 200000 && t == 0xFF; i++)
        t = xfer(0xFF);
    return t == 0xFE;
}

/* Wake the card and bring it to full speed. Its size from the CSD. */
static BOOL sd_start(struct SDSPIBase *base)
{
    UBYTE r7[4], ocr[4], csd[16];
    UBYTE r;
    ULONG i;

    if (!(spi_read(SDSPI_CTRL) & SDSPI_PRESENT))
    {
        D(bug("[sdspi] no card\n"));
        return FALSE;
    }

    spi_write(SDSPI_DIVIDER, SDSPI_DIV_SLOW);
    spi_write(SDSPI_CTRL, 0);
    for (i = 0; i < 10; i++)        /* 80 clocks with the card not selected: wake up */
        xfer(0xFF);
    spi_write(SDSPI_CTRL, SDSPI_CS);

    if (sd_cmd(0, 0, 0x95) != 0x01)
    {
        bug("[sdspi] the card doesn't answer CMD0\n");
        goto fail;
    }
    if (sd_cmd(8, 0x1AA, 0x87) != 0x01)
    {
        bug("[sdspi] an SD 1.x card: not supported\n");
        goto fail;
    }
    for (i = 0; i < 4; i++)
        r7[i] = xfer(0xFF);
    if (r7[3] != 0xAA)
        goto fail;

    for (i = 0, r = 0x01; i < 100000 && r != 0x00; i++)
    {
        sd_cmd(55, 0, 0x01);
        r = sd_cmd(41, 0x40000000, 0x01);   /* we take high-capacity cards */
    }
    if (r != 0x00)
    {
        bug("[sdspi] the card doesn't finish starting (ACMD41)\n");
        goto fail;
    }

    if (sd_cmd(58, 0, 0x01) != 0x00)
        goto fail;
    for (i = 0; i < 4; i++)
        ocr[i] = xfer(0xFF);
    base->blockaddr = (ocr[0] & 0x40) != 0;     /* CCS: SDHC or SDXC */
    if (!base->blockaddr && sd_cmd(16, SDSPI_BLOCK, 0x01) != 0x00)
        goto fail;

    spi_write(SDSPI_DIVIDER, SDSPI_DIV_FAST);

    /* The size: CSD version 2 (SDHC, SDXC): (C_SIZE + 1) x 512 KB;
       version 1: (C_SIZE + 1) x 2^(C_SIZE_MULT + 2) x 2^READ_BL_LEN bytes */
    if (sd_cmd(9, 0, 0x01) != 0x00 || !sd_token())
        goto fail;
    for (i = 0; i < 16; i++)
        csd[i] = xfer(0xFF);
    xfer(0xFF);                     /* the CRC */
    xfer(0xFF);
    if ((csd[0] >> 6) == 1)
    {
        ULONG c_size = ((ULONG)(csd[7] & 0x3F) << 16) | ((ULONG)csd[8] << 8) | csd[9];

        base->blocks = (c_size + 1) * 1024;
    }
    else
    {
        ULONG c_size = ((ULONG)(csd[6] & 0x03) << 10) | ((ULONG)csd[7] << 2) | (csd[8] >> 6);
        ULONG mult = ((csd[9] & 0x03) << 1) | (csd[10] >> 7);
        ULONG bl_len = csd[5] & 0x0F;

        base->blocks = ((c_size + 1) << (mult + 2)) << bl_len >> 9;
    }

    spi_write(SDSPI_CTRL, 0);
    xfer(0xFF);                     /* lets the card let go of MISO */
    return base->blocks != 0;

fail:
    spi_write(SDSPI_CTRL, 0);
    xfer(0xFF);
    return FALSE;
}

static BOOL sd_read(struct SDSPIBase *base, ULONG block, UBYTE *dst)
{
    BOOL ok = FALSE;
    ULONG i;

    spi_write(SDSPI_CTRL, SDSPI_CS);
    if (sd_cmd(17, base->blockaddr ? block : block * SDSPI_BLOCK, 0x01) == 0x00 && sd_token())
    {
        for (i = 0; i < SDSPI_BLOCK; i++)
            dst[i] = xfer(0xFF);
        xfer(0xFF);                 /* the CRC (not checked) */
        xfer(0xFF);
        ok = TRUE;
    }
    spi_write(SDSPI_CTRL, 0);
    xfer(0xFF);
    return ok;
}

/* Older hardware has no block collector: its STREAM register always reads 0 */
static BOOL sd_has_collector(void)
{
    BOOL there;

    spi_write(SDSPI_CTRL, 0);           /* the card isn't listening */
    spi_write(SDSPI_STREAM, SDSPI_RUN);
    there = (spi_read(SDSPI_STREAM) & SDSPI_RUN) != 0;
    spi_write(SDSPI_STREAM, 0);
    while (spi_read(SDSPI_DATA) & SDSPI_BUSY)
        ;
    return there;
}

/*
 * Many blocks with one command (CMD18): the controller takes them in and checks
 * their checksums, 4 bytes come out at a time. Returns how many blocks arrived.
 */
static ULONG sd_read_many(struct SDSPIBase *base, ULONG block, UBYTE *dst, ULONG count)
{
    ULONG got = 0, state, i;

    spi_write(SDSPI_CTRL, SDSPI_CS);
    if (sd_cmd(18, base->blockaddr ? block : block * SDSPI_BLOCK, 0x01) == 0x00)
    {
        spi_write(SDSPI_STREAM, SDSPI_RUN);
        while (got < count)
        {
            /* (a card may take 100 ms; each look takes a quarter of a microsecond or so) */
            for (i = 0; i < 1000000; i++)
            {
                state = spi_read(SDSPI_STREAM);
                if (state & (SDSPI_WAITING | SDSPI_ERROR))
                    break;
            }
            if (!(state & SDSPI_WAITING))
                break;
            if (((IPTR)dst & 3) == 0)
            {
                ULONG *d = (ULONG *)dst;

                for (i = 0; i < SDSPI_BLOCK / 4; i++)
                    d[i] = spi_read(SDSPI_WORD);
            }
            else
                for (i = 0; i < SDSPI_BLOCK; i += 4)
                {
                    ULONG w = spi_read(SDSPI_WORD);

                    dst[i] = w;
                    dst[i + 1] = w >> 8;
                    dst[i + 2] = w >> 16;
                    dst[i + 3] = w >> 24;
                }
            dst += SDSPI_BLOCK;
            got++;
        }
        spi_write(SDSPI_STREAM, 0);
        while (spi_read(SDSPI_DATA) & SDSPI_BUSY)
            ;

        /* "Stop": the byte after the command means nothing; then the card's answer,
           and it may be busy for a moment (it holds the line low) */
        xfer(0xFF);
        xfer(0x40 | 12);
        for (i = 0; i < 4; i++)
            xfer(0);
        xfer(0x01);
        xfer(0xFF);
        for (i = 0; i < 16 && (xfer(0xFF) & 0x80); i++)
            ;
        for (i = 0; i < 1000000 && xfer(0xFF) != 0xFF; i++)
            ;
    }
    spi_write(SDSPI_CTRL, 0);
    xfer(0xFF);
    return got;
}

static BOOL sd_write(struct SDSPIBase *base, ULONG block, const UBYTE *src)
{
    BOOL ok = FALSE;
    ULONG i;

    spi_write(SDSPI_CTRL, SDSPI_CS);
    if (sd_cmd(24, base->blockaddr ? block : block * SDSPI_BLOCK, 0x01) == 0x00)
    {
        xfer(0xFF);
        xfer(0xFE);                 /* the start token */
        for (i = 0; i < SDSPI_BLOCK; i++)
            xfer(src[i]);
        xfer(0xFF);                 /* a CRC the card doesn't check */
        xfer(0xFF);
        if ((xfer(0xFF) & 0x1F) == 0x05)    /* data accepted */
        {
            /* the card holds MISO low while it writes */
            for (i = 0; i < 1000000 && xfer(0xFF) != 0xFF; i++)
                ;
            ok = TRUE;
        }
    }
    spi_write(SDSPI_CTRL, 0);
    xfer(0xFF);
    return ok;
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
        bug("[sdspi] SD card: %lu MB (%s)\n", base->blocks / 2048,
            base->blockaddr ? "SDHC/SDXC" : "SDSC");
    }
    CloseLibrary(ExpansionBase);
}

static int GM_UNIQUENAME(Init)(LIBBASETYPEPTR LIBBASE)
{
    InitSemaphore(&LIBBASE->lock);
    NEWLIST(&LIBBASE->changeints);

    LIBBASE->present = sd_start(LIBBASE);
    LIBBASE->collector = LIBBASE->present && sd_has_collector();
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

/* Read or write io_Length bytes at a byte offset, 512 at a time. */
static BYTE Transfer(struct SDSPIBase *base, struct IOExtTD *iotd, UQUAD offset, BOOL write)
{
    UBYTE *buf = iotd->iotd_Req.io_Data;
    ULONG len = iotd->iotd_Req.io_Length;
    ULONG block, done;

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
    if (!write && base->collector)
    {
        ULONG tries;

        /* What a wrong checksum or a slow answer cut short is asked for again, a few
           times; then block by block below, which also finds the one that fails */
        for (tries = 0; tries < 4 && done < len; tries++)
        {
            ULONG got = sd_read_many(base, block, buf + done, (len - done) / SDSPI_BLOCK);

            block += got;
            done += got * SDSPI_BLOCK;
            if (done < len)
                bug("[sdspi] block %lu didn't arrive well: again\n", block);
        }
    }
    for (; done < len; done += SDSPI_BLOCK, block++)
    {
        if (!(write ? sd_write(base, block, buf + done) : sd_read(base, block, buf + done)))
        {
            ReleaseSemaphore(&base->lock);
            iotd->iotd_Req.io_Actual = done;
            D(bug("[sdspi] %s of block %lu failed\n", write ? "write" : "read", block));
            return write ? TDERR_WriteProt : TDERR_NotSpecified;
        }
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
