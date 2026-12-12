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
