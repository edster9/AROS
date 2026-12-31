/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.
    Modified for the Mirage 2000 (riscv-mirage2000, from riscv-virt), 2026-12-12.

    Desc: Polled console for the mirage2000-riscv target, on the Mirage
          2000's own UART (0xEF01_0000, 32-bit registers).

    Every debug path ends here: bug() and KrnPutChar() through krnPutC()
    (kernel_debug.c), exec's RawPutChar() through KrnPutChar(), alerts
    through krnPutC(). Adapted from arch/riscv64-sbi/kernel/
    kernel_console.c (SBI calls replaced by the UART, 32-bit helpers).
*/

#include <inttypes.h>

#include <asm/cpu.h>

#include "kernel_intern.h"

/*
 * The Mirage 2000's UART (rtl/io/uart.v in the Mirage 2000 repository):
 *   +0x00 DATA    write: queue a byte; read: bits 7..0 the oldest received byte,
 *                 bit 31 = 1 if there was none
 *   +0x04 STATUS  bit 1 TX_READY: room to queue a byte
 */
#define UART_DATA       0x00
#define UART_STATUS     0x04
#define ST_TX_READY     0x02
#define DATA_EMPTY      0x80000000UL

static inline volatile uint32_t *uart_reg(int r)
{
    return (volatile uint32_t *)(M2K_UART_BASE + r);
}

static void uart_tx(char c)
{
    while (!(*uart_reg(UART_STATUS) & ST_TX_READY))
        ;
    *uart_reg(UART_DATA) = (uint8_t)c;
}

void krnUartPutC(char c)
{
    if (c == '\n')
        uart_tx('\r');
    uart_tx(c);
}

/*
 * The screen Iris shows, out of the serial port (sw/tools/boardshell.py in the
 * Mirage 2000 repository asks for it and makes a PNG of it): a line of text a
 * line of the screen, base64 of runs of pixels. A run starts with a byte, its
 * kind in bits 7:6 and its length - 1 below: 0 as the line above, 1 the same
 * in 64s, 2 as the pixel before, 3 new pixels (3 bytes each follow). The
 * machine stands still meanwhile: 960 x 540 takes up to 3 minutes.
 */
static uint32_t photoBits, photoCount;

static void krnPhotoByte(uint32_t b)
{
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int i;

    photoBits = photoBits << 8 | (b & 0xff);
    if (++photoCount == 3)
    {
        for (i = 18; i >= 0; i -= 6)
            uart_tx(b64[photoBits >> i & 63]);
        photoBits = photoCount = 0;
    }
}

static uint32_t krnPhotoPixel(const uint8_t *line, uint32_t mode, uint32_t x)
{
    if (mode == 5)
        return ((const uint32_t *)line)[x] & 0xffffff;
    if (mode == 4)
    {
        uint32_t c = ((const uint16_t *)line)[x];

        return (c >> 11) * 0x21 >> 2 << 16 | (c >> 5 & 63) * 0x41 >> 4 << 8 | (c & 31) * 0x21 >> 2;
    }
    return 0;
}

static void krnPhoto(void)
{
    volatile uint32_t *iris = (volatile uint32_t *)0xEF040000UL;
    uint32_t base = iris[1], stride = iris[2], size = iris[3], mode = iris[0] >> 4 & 7;
    uint32_t w = size & 0xfff, h = size >> 16 & 0x7ff, x, y, i, n, status;
    const uint8_t *line = (const uint8_t *)((base >> 31) ? (base & 0x0ffffffcUL) : 0xE8000000UL + (base & 0x01fffffcUL));

#define PIXEL(x)    krnPhotoPixel(line, mode, (x))
#define ABOVE(x)    (y ? krnPhotoPixel(line - stride, mode, (x)) : 0)
    status = csr_read(RV_CSR_STATUS);
    csr_clear(RV_CSR_STATUS, RV_STATUS_IE);
    for (i = 0; i < 100; i++)       /* the board's monitor may be in the middle of a line */
        uart_tx('\n');
    krnUartPutStr("[photo] ");
    krnUartPutDec(w);
    krnUartPutStr(" ");
    krnUartPutDec(h);
    krnUartPutStr("\n");
    photoBits = photoCount = 0;
    for (y = 0; y < h; y++, line += stride)
    {
        for (x = 0; x < w; x += n)
        {
            for (n = 0; x + n < w && PIXEL(x + n) == ABOVE(x + n); n++)
                ;
            if (n >= 64)
            {
                n = n / 64 > 64 ? 64 : n / 64;
                krnPhotoByte(0x40 | (n - 1));
                n *= 64;
                continue;
            }
            if (n)
            {
                krnPhotoByte(n - 1);
                continue;
            }
            if (x)
                for (; n < 64 && x + n < w && PIXEL(x + n) == PIXEL(x - 1); n++)
                    ;
            if (n)
            {
                krnPhotoByte(0x80 | (n - 1));
                continue;
            }
            for (n = 1; n < 64 && x + n < w && PIXEL(x + n) != ABOVE(x + n) && PIXEL(x + n) != PIXEL(x + n - 1); n++)
                ;
            krnPhotoByte(0xc0 | (n - 1));
            for (i = 0; i < n; i++)
            {
                uint32_t p = PIXEL(x + i);

                krnPhotoByte(p >> 16);
                krnPhotoByte(p >> 8);
                krnPhotoByte(p);
            }
        }
        while (photoCount)
            krnPhotoByte(0);        /* the reader stops at the line's width */
        krnUartPutC('\n');
    }
    krnUartPutStr("[photo] end\n");
    if (status & RV_STATUS_IE)
        csr_set(RV_CSR_STATUS, RV_STATUS_IE);
#undef PIXEL
#undef ABOVE
}

/* The next console character, or -1 if none is pending */
int krnUartGetC(void)
{
    uint32_t d = *uart_reg(UART_DATA);      /* one read: the byte, or "empty" */

    if (d & DATA_EMPTY)
        return -1;
    if ((d & 0xff) == 0x10)                 /* Ctrl-P: a picture of the screen */
    {
        krnPhoto();
        return -1;
    }
    return (int)(d & 0xff);
}
