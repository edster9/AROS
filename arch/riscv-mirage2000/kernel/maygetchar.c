/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.
    Modified for the Mirage 2000 (riscv-mirage2000, from riscv-virt), 2026-12-12.

    Desc: KrnMayGetChar() for the mirage2000-riscv target, from the UART.
*/

#include <aros/kernel.h>
#include <aros/libcall.h>

#include <kernel_base.h>

#include "kernel_intern.h"

#include <proto/kernel.h>

/* See rom/kernel/maygetchar.c for documentation */

AROS_LH0(int, KrnMayGetChar,
         struct KernelBase *, KernelBase, 26, Kernel)
{
    AROS_LIBFUNC_INIT

    return krnUartGetC();

    AROS_LIBFUNC_EXIT
}
