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

/* The next console character, or -1 if none is pending */
int krnUartGetC(void)
{
    uint32_t d = *uart_reg(UART_DATA);      /* one read: the byte, or "empty" */

    return (d & DATA_EMPTY) ? -1 : (int)(d & 0xff);
}

void krnUartPutStr(const char *s)
{
    while (*s)
        krnUartPutC(*s++);
}

static void put_hex(uint32_t val, int digits)
{
    static const char hexchars[] = "0123456789abcdef";
    int i;

    for (i = digits - 1; i >= 0; i--)
        krnUartPutC(hexchars[(val >> (i * 4)) & 0xF]);
}

void krnUartPutHex(uint32_t val)
{
    krnUartPutStr("0x");
    put_hex(val, 8);
}

void krnUartPutHex64(uint64_t val)
{
    krnUartPutStr("0x");
    put_hex((uint32_t)(val >> 32), 8);
    krnUartPutC('_');
    put_hex((uint32_t)val, 8);
}

void krnUartPutHex8(unsigned char val)
{
    put_hex(val, 2);
}

void krnUartPutDec(uint32_t val)
{
    char buf[11];
    int i = 10;

    buf[i] = '\0';
    do
    {
        buf[--i] = '0' + (val % 10);
        val /= 10;
    } while (val && i > 0);

    krnUartPutStr(&buf[i]);
}
