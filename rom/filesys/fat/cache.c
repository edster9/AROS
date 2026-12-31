/*
    Copyright (C) 2010-2026, The AROS Development Team. All rights reserved.

    Disk cache.
 */

/*
 * This is an LRU copyback cache.
 *
 * The cache consists of a fixed number of cache blocks, each of which can
 * hold a contiguous range of disk blocks (each range is of a fixed
 * length). Each range is addressed by its base block number, calculated by
 * applying a mask to the requested block number.
 *
 * Each cache block contains two Exec list nodes, so it can be part of two
 * lists simultaneously. The first node links a block into a hash table
 * list, while the second links it into either the free list or the dirty
 * list. Initially, all cache blocks are present in the free list, and are
 * absent from the hash table.
 *
 * When a disk block is requested by the client, the range that contains
 * that disk block is calculated. The range is then sought by looking up
 * the hash table. Each position in the hash table holds a list containing
 * all cache blocks (henceforth referred to as a block: individual disk
 * blocks are not used internally) that map to that hash location. Each
 * list in the hash table is typically very short, so look-up time is
 * quick.
 *
 * If the requested range is not in the hash table, a cache block is
 * removed from the head of the free list and from any hash table list it
 * is in, and added to the hash table at its new location.
 *
 * A range is read in pieces, as they are asked for: an icon or a directory
 * costs a few KB, not the whole range. Reading in order is noticed by the
 * pieces already there just before the one wanted (in this range and at the
 * end of the one before it on disk): as many again are read in one request,
 * so that a long file soon comes a whole range at a time.
 *
 * Two elements are returned to the client when a requested block is found:
 * an opaque cache block handle, and a pointer to the data buffer.
 *
 * When a range is freed, it remains in the hash table so that it can be
 * found quickly if needed again. Unless dirty, it is also added to the
 * tail of the free list through its second list node. The block then
 * remains in the hash table until reused for a different range.
 *
 * If a disk block is marked dirty by the client, the piece of the range it
 * is in is marked dirty, and the range is added to the tail of the dirty
 * list through the cache block's second node. The dirty list is flushed
 * periodically (currently once per second), and additionally whenever the
 * free list becomes empty. Only dirty pieces are written.
 *
 */

#include <dos/dos.h>

#include <proto/exec.h>
#include <proto/dos.h>
#include <clib/alib_protos.h>

#include "cache.h"

/* Clean shutdown bit tracking (validate.c) */
struct Globals;
void MarkVolumeDirty(struct Globals *glob);

#define SysBase (c->sys_base)
#define DOSBase (c->dos_base)

/* 64 KB ranges: smaller requests cost an SD card a third of its read speed */
#define RANGE_BYTES 65536
#define RANGE_SIZE (1 << c->range_shift)
#define RANGE_MASK (RANGE_SIZE - 1)
#define PIECE_BYTES (c->block_size << c->piece_shift)

/* Every open file holds a range, so a small cache gets smaller ranges
 * rather than fewer of them */
#define MIN_RANGES 16
#define MIN_CACHE_BYTES (256 * 1024)
#define MAX_CACHE_BYTES (4 << 20)

/* Dirty ranges that follow each other on disk are written together, as one
 * request of up to this many ranges, buffered in at most 1/8 of the cache */
#define FLUSH_RANGES 8

#define NODE2(A) \
   ((struct BlockRange *)(((A) != NULL) ? \
   (((BYTE *)(A)) - (IPTR)&((struct BlockRange *)NULL)->node2) : NULL))

/* A client's handle points at the piece's own index in its range's array */
#define HANDLE_PIECE(H) (*(UBYTE *)(H))
#define HANDLE_RANGE(H) ((struct BlockRange *)((UBYTE *)(H) \
    - HANDLE_PIECE(H) - (IPTR)((struct BlockRange *)NULL)->piece))


/* Ranges to cache for a volume: 1/1024 of its size (the size of its FAT at
 * 4 KB clusters), from 256 KB up to 4 MB. A power of two, as the hash
 * table needs */
ULONG Cache_RangeCount(UQUAD volume_size, ULONG block_size,
    ULONG *range_shift)
{
    UQUAD budget = volume_size >> 10, range_size;
    ULONG count = MIN_RANGES, shift = 0;

    if(budget < MIN_CACHE_BYTES)
        budget = MIN_CACHE_BYTES;
    if(budget > MAX_CACHE_BYTES)
        budget = MAX_CACHE_BYTES;
    while(((UQUAD)block_size << (shift + 1)) <= RANGE_BYTES
        && ((UQUAD)block_size << (shift + 1)) * MIN_RANGES <= budget)
        shift++;
    range_size = (UQUAD)block_size << shift;
    while((UQUAD)count * 2 * range_size <= budget)
        count <<= 1;

    *range_shift = shift;
    return count;
}


APTR Cache_CreateCache(APTR priv, ULONG hash_size, ULONG block_count,
    ULONG block_size, ULONG range_shift, struct ExecBase *sys_base,
    struct DosLibrary *dos_base)
{
    struct Cache _c, *c = &_c;
    ULONG i, j;
    BOOL success = TRUE;
    struct BlockRange *b;

    /* Allocate cache structure */

    c->sys_base = sys_base;
    if((c = AllocVec(sizeof(struct Cache), MEMF_PUBLIC | MEMF_CLEAR)) == NULL)
        success = FALSE;

    if(success)
    {
        c->priv = priv;
        c->sys_base = sys_base;
        c->dos_base = dos_base;
        c->block_size = block_size;
        c->block_count = block_count;
        c->range_shift = range_shift;
        c->pieces = RANGE_PIECES;
        while(c->pieces > (1 << range_shift))
            c->pieces >>= 1;
        while((c->pieces << c->piece_shift) < (1 << range_shift))
            c->piece_shift++;
        c->hash_size = hash_size;

        /* Allocate hash table */

        c->hash_table = AllocVec(sizeof(struct MinList) * hash_size,
            MEMF_PUBLIC | MEMF_CLEAR);
        if(c->hash_table == NULL)
            success = FALSE;

        /* Initialise each hash location's list, and free and dirty lists */

        for(i = 0; i < hash_size && success; i++)
            NewList((struct List *)&c->hash_table[i]);
        NewList((struct List *)&c->free_list);
        NewList((struct List *)&c->dirty_list);

        /* Allocate cache blocks and add them to the free list */

        c->blocks = AllocVec(sizeof(APTR) * block_count,
            MEMF_PUBLIC | MEMF_CLEAR);
        if(c->blocks == NULL)
            success = FALSE;

        for(i = 0; i < block_count && success; i++)
        {
            b = AllocVec(sizeof(struct BlockRange)
                + (c->block_size << c->range_shift), MEMF_PUBLIC);
            if(b != NULL)
            {
                b->use_count = 0;
                b->state = BS_EMPTY;
                b->num = 0;
                b->data = (UBYTE *)b + sizeof(struct BlockRange);
                b->valid = b->dirty = 0;
                for(j = 0; j < RANGE_PIECES; j++)
                    b->piece[j] = j;
                c->blocks[i] = b;
                AddTail((struct List *)&c->free_list,
                    (struct Node *)&b->node2);
            }
            else
                success = FALSE;
        }

        /* Optional: without it every range is written on its own */
        c->flush_ranges = (block_count / 8 < FLUSH_RANGES)
            ? block_count / 8 : FLUSH_RANGES;
        if(success && c->flush_ranges > 1)
            c->flush_buf = AllocVec((c->block_size << c->range_shift)
                * c->flush_ranges, MEMF_PUBLIC);
    }

    if(!success && c != NULL)
    {
        Cache_DestroyCache(c);
        c = NULL;
    }

    return c;
}


VOID Cache_DestroyCache(APTR cache)
{
    struct Cache *c = cache;
    ULONG i;

    Cache_Flush(c);

    for(i = 0; c->blocks != NULL && i < c->block_count; i++)
        FreeVec(c->blocks[i]);
    FreeVec(c->flush_buf);
    FreeVec(c->blocks);
    FreeVec(c->hash_table);
    FreeVec(c);
}


/* The range starting at block num, if it is in the cache */
static struct BlockRange *FindRange(struct Cache *c, ULONG num)
{
    struct BlockRange *b;

    ForeachNode(&c->hash_table[(num >> c->range_shift) & (c->hash_size - 1)], b)
    {
        if(b->num == num)
            return b;
    }

    return NULL;
}


/* Read a piece of a range that isn't there yet, and more of the range if the
 * pieces before it say that the disk is being read in order */
static LONG FillRange(struct Cache *c, struct BlockRange *b, ULONG piece)
{
    struct BlockRange *before;
    ULONG count, limit, p;
    LONG error;

    for(count = 0; count < piece && (b->valid & (1 << (piece - 1 - count)));)
        count++;
    if(count == piece && b->num >= RANGE_SIZE
        && (before = FindRange(c, b->num - RANGE_SIZE)) != NULL)
    {
        for(p = c->pieces; p-- > 0 && (before->valid & (1 << p));)
            count++;
    }
    if(count == 0)
        count = 1;

    /* Never over a piece that is there: it may have been changed */
    for(limit = 1; limit < count && piece + limit < c->pieces
        && !(b->valid & (1 << (piece + limit)));)
        limit++;
    count = limit;

    error = AccessDisk(FALSE, b->num + (piece << c->piece_shift),
        count << c->piece_shift, c->block_size,
        b->data + piece * PIECE_BYTES, c->priv);
    if(error == 0)
        b->valid |= ((1 << count) - 1) << piece;

    return error;
}


APTR Cache_GetBlock(APTR cache, ULONG blockNum, UBYTE **data)
{
    struct Cache *c = cache;
    struct BlockRange *b;
    LONG error = 0;
    ULONG offset, piece;
    struct MinNode *n;

    /* Change block number to the start block of a range and get the block's
     * place within the range */

    offset = blockNum & RANGE_MASK;
    piece = offset >> c->piece_shift;
    blockNum &= ~RANGE_MASK;

    /* Check existing valid blocks first */

    b = FindRange(c, blockNum);

    if(b != NULL)
    {
        /* Block found, so increment its usage count and remove it from the
         * free list */

        if(b->use_count++ == 0)
        {
            if(b->state != BS_DIRTY)
                Remove((struct Node *)&b->node2);
        }
    }
    else
    {
        /* Get a free buffer to read block from disk */

        n = (struct MinNode *)RemHead((struct List *)&c->free_list);
        if(n == NULL)
        {
            /* No free blocks, so flush dirty list to try and free up some
             * more blocks, then try again */

            Cache_Flush(c);

            n = (struct MinNode *)RemHead((struct List *)&c->free_list);
        }

        b = NODE2(n);
        if(b != NULL)
        {
            /* Remove block from its old position in the hash, and add it at
             * the new location, with nothing read yet */

            if(b->state == BS_VALID)
                Remove((struct Node *)b);
            AddHead((struct List *)&c->hash_table[(blockNum >> c->range_shift)
                & (c->hash_size - 1)], (struct Node *)&b->node1);
            b->num = blockNum;
            b->state = BS_VALID;
            b->valid = b->dirty = 0;
            b->use_count = 1;
        }
        else
            error = ERROR_NO_FREE_STORE;
    }

    /* Read the piece the block is in, if it isn't there */

    if(b != NULL && !(b->valid & (1 << piece))
        && FillRange(c, b, piece) != 0)
    {
        /* Read failed, so give the range back. If there is nothing in it, it
         * is the first to be used again */

        if(--b->use_count == 0 && b->state != BS_DIRTY)
        {
            if(b->valid == 0)
            {
                Remove((struct Node *)b);
                b->state = BS_EMPTY;
                AddHead((struct List *)&c->free_list,
                    (struct Node *)&b->node2);
            }
            else
                AddTail((struct List *)&c->free_list,
                    (struct Node *)&b->node2);
        }
        b = NULL;
        error = ERROR_UNKNOWN;
    }

    /* Set data pointer and error, and return cache block handle */

    *data = b ? (b->data + offset * c->block_size) : NULL;
    SetIoErr(error);

    return b ? &b->piece[piece] : NULL;
}


VOID Cache_FreeBlock(APTR cache, APTR block)
{
    struct Cache *c = cache;
    struct BlockRange *b = HANDLE_RANGE(block);

    /* Decrement usage count */

    b->use_count--;

    /* Put an unused block at the end of the free list unless it's dirty */

    if(b->use_count == 0 && b->state != BS_DIRTY)
        AddTail((struct List *)&c->free_list, (struct Node *)&b->node2);

    return;
}


VOID Cache_MarkBlockDirty(APTR cache, APTR block)
{
    struct Cache *c = cache;
    struct BlockRange *b = HANDLE_RANGE(block);

    b->dirty |= 1 << HANDLE_PIECE(block);
    if(b->state != BS_DIRTY)
    {
        b->state = BS_DIRTY;
        AddTail((struct List *)&c->dirty_list, (struct Node *)&b->node2);
    }

    /* Let the volume note that it now has unwritten changes */
    MarkVolumeDirty((struct Globals *)c->priv);

    return;
}


/* Write dirty pieces of one range, or of several that follow each other on
 * disk, as one request: from piece `first` of the first range to before piece
 * `end` of the last. */
static LONG WritePieces(struct Cache *c, struct BlockRange **group,
    ULONG count, ULONG first, ULONG end)
{
    ULONG range_bytes = c->block_size << c->range_shift, i, bytes, at = 0;
    UBYTE *data = group[0]->data + first * PIECE_BYTES;

    if(count > 1)
    {
        for(i = 0; i < count; i++)
        {
            data = group[i]->data;
            bytes = (i == count - 1) ? end * PIECE_BYTES : range_bytes;
            if(i == 0)
            {
                data += first * PIECE_BYTES;
                bytes -= first * PIECE_BYTES;
            }
            CopyMem(data, c->flush_buf + at, bytes);
            at += bytes;
        }
        data = c->flush_buf;
    }

    return AccessDisk(TRUE, group[0]->num + (first << c->piece_shift),
        (((count - 1) * c->pieces) + end - first) << c->piece_shift,
        c->block_size, data, c->priv);
}


BOOL Cache_Flush(APTR cache)
{
    struct Cache *c = cache;
    LONG error = 0;
    struct MinNode *n;
    struct BlockRange *b, *next, *group[FLUSH_RANGES];
    ULONG count, first, end, i;
    UWORD mask;

    /* A range leaves the list when all its dirty pieces are written. One that
     * fails stays at the head: the caller must be able to retry it. */
    while(error == 0 &&
        (n = (struct MinNode *)GetHead((struct List *)&c->dirty_list)) != NULL)
    {
        b = NODE2(n);

        /* The first run of dirty pieces */
        for(first = 0; first < c->pieces && !(b->dirty & (1 << first));)
            first++;
        for(end = first; end < c->pieces && (b->dirty & (1 << end));)
            end++;
        group[0] = b;
        count = 1;

        /* If it runs to the end of the range, take along the dirty pieces
         * that follow it on disk */
        while(end == c->pieces && c->flush_buf != NULL
            && count < c->flush_ranges
            && (next = FindRange(c, b->num + count * RANGE_SIZE)) != NULL
            && next->state == BS_DIRTY && (next->dirty & 1))
        {
            group[count++] = next;
            for(end = 0; end < c->pieces && (next->dirty & (1 << end));)
                end++;
        }

        if(end > first || count > 1)
            error = WritePieces(c, group, count, first, end);

        /* What was written is clean. Transfer ranges with nothing more to
         * write to the free list if unused */
        for(i = 0; i < count && error == 0; i++)
        {
            mask = (i == count - 1) ? (1UL << end) - 1 : (UWORD)~0;
            if(i == 0)
                mask &= ~((1UL << first) - 1);
            group[i]->dirty &= ~mask;
            if(group[i]->dirty == 0)
            {
                Remove((struct Node *)&group[i]->node2);
                group[i]->state = BS_VALID;
                if(group[i]->use_count == 0)
                    AddTail((struct List *)&c->free_list,
                        (struct Node *)&group[i]->node2);
            }
        }
    }

    if(error != 0)
        error = ERROR_UNKNOWN;
    SetIoErr(error);
    return error == 0;
}
