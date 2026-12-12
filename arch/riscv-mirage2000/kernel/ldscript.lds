/*
    Modified for the Mirage 2000 (riscv-mirage2000, from riscv-virt), 2026-12-12.
    Linker script for the mirage2000-riscv kickstart (core.elf).

    The Mirage 2000's boot ROM loads a KICK image to 0x07800000: a 32-byte
    header (added by the Mirage 2000's tools), then this image at 0x07800020.
    (riscv-virt's note:) QEMU's virt machine with -bios none jumps to 0x80000000 in M-mode, so
    _start (.aros.init) must come first there. Adapted from
    arch/riscv64-sbi/kernel/ldscript.lds: no PE/COFF tail, 32-bit
    ctor/dtor terminators, no MMU page alignment.
*/

OUTPUT_ARCH(riscv)
ENTRY(_start)

SECTIONS
{
    . = 0x07800020;

    /*
     * Each module's code AND constants together, module after module, as on an
     * Amiga ROM (one input-section list: GNU ld keeps every file's matching
     * sections together, in link order). exec finds the modules by scanning for
     * romtags and jumps from each to the end it names (rt_EndSkip); a module
     * with a second romtag in its constants (dosboot's "DOSBoot cleanup") names
     * that one, so with all constants after all code the jump skipped every
     * module in between. (Mirage 2000 change; riscv-virt had one module.)
     */
    .text : {
        __text_start = .;
        KEEP(*(SORT_NONE(.aros.init*)))
        *(.text* .rodata* .srodata* .gnu.linkonce.t.* .gnu.linkonce.r.*)
        *(.eh_frame_hdr)
        *(.eh_frame)
        . = ALIGN(16);
        __text_end = .;
        __rodata_start = .;
        __rodata_end = .;
    }
    .data : {
        __data_start = .;
        *(.data*)                   /* wildcard for "gcc -fdata-sections" */
        *(.gnu.linkonce.d.*)
        . = ALIGN(16);
        start_ctors = .; *(SORT(.ctor*)) LONG(0)
        start_dtors = .; *(SORT(.dtor*)) LONG(0)
    }

    .sdata : {
        __global_pointer$ = . + 0x800;
        *(.sdata*)
    }

    .bss : {
        . = ALIGN(16);
        __bss_start = .;
        *(.sbss*)
        *(.bss*)                    /* wildcard for "gcc -fdata-sections" */
        *(.gnu.linkonce.b.*)
        *(COMMON)
        . = ALIGN(16);
        __bss_end = .;
    }

    . = ALIGN(4096);
    __kernel_end = .;
}
