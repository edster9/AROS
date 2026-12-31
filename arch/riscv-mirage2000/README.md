# AROS on the Mirage 2000

The `mirage2000-riscv` target runs AROS on the **Mirage 2000**, a home-built computer in the spirit of the Amiga,
designed in Verilog on a Sipeed Tang Console (a Gowin GW5AST-138 FPGA). The CPU is the hard **Andes A25**
(RV32IMAFDC) in Gowin's AE350 subsystem; the custom chips around it (Iris, the display chip, and the others to
come) are the project's own.

The Mirage 2000 project: <https://github.com/edster9/mirage2000> (its notes on this port:
`docs/os/aros-study.md`).

## What this port does

It is `riscv-virt` (QEMU's virt machine) adapted to the Mirage 2000 board. The RISC-V kernel core
(`riscv-native`, `riscv-all`) is used unchanged.

| | riscv-virt | riscv-mirage2000 |
|---|---|---|
| started by | QEMU (`-bios none`) | the Mirage 2000's boot ROM, as a Kickstart image (a 32-byte header with the Amiga's checksum, loaded to 0x0780_0000) |
| time | the CLINT, `rdtime` | the AE350's machine timer (PLMT, 0xE600_0000, 10 MHz), through `RVI_ReadTime`: the A25 has no `time` CSR |
| console | a 16550 at 0x1000_0000 | the Mirage 2000's UART at 0xEF01_0000 |
| memory | 128 MB at 0x8000_0000 | fast RAM from 0x1000 up to the Kickstart image (a 128 MB machine); its lowest 8 MB answer MEMF_CHIP |
| display | none | Iris, the Mirage 2000's display chip: `irisgfx.hidd` (`hidd/iris`) |
| storage | none | the SD card, through its SPI port: `sdspi.device` (`devs/sdspi`); partition.library and fat-handler in the image |
| input | none | the keyboard and the mouse on Ida, the Mirage 2000's I/O chip: `idakbd.hidd`, `idamouse.hidd` (`hidd/idakbd`, `hidd/idamouse`) |

Several images are built, each with its own kernel command line (a `--defsym` picks one of the strings in
`kernel/kernel_startup.c`):

- `core.elf` (`make kernel-mirage2000-riscv`): the Kickstart. The kernel with DOS, `timer.device`, the shell and
  its ROM commands, and the display (graphics, layers, intuition, keymap, the console, input, gameport and
  keyboard devices, `con-handler`, the HIDD classes and `irisgfx.hidd`), linked into one image, Amiga-ROM style.
  With no disk, DOS opens its boot console in a window on Iris's 960 x 540 screen, with the shell's prompt.
- `core-shell.elf` (the same target): the same image with `econsole` on its command line: with no disk, DOS
  boots from `ECON:` (the emergency console, on the UART) to the shell.
- `core-remote.elf` (the same target): the normal boot plus a second shell on the UART (`serialshell`), and Ctrl-P
  there sends a picture of the screen (`sw/tools/boardshell.py` in the Mirage 2000 repository makes a PNG of it).
- `core-prof.elf` (the same target): the normal boot with a sampling profiler that reports on the UART.
- `core-tests.elf` (`make kernel-mirage2000-riscv-tests`): the kernel alone; it runs the kernel self-tests
  (scheduler, FPU across task switches, `Disable()`, cache clearing, pre-emption) and reports on the UART.

The linker script keeps each module's code and constants together, as on an Amiga ROM: exec's romtag scan jumps
from each module to the end it names, and a module whose second romtag sits in its constants (dosboot) would
otherwise make the scan skip the modules linked after it. And as for the Amiga ROM, each module's own symbols are
made local before the link (input.device and the input HIDD class share the name `Input`), except exec's, the
kernel's and expansion's.

## The display driver: irisgfx.hidd

Iris sends 1920 x 1080 and scales the screen up by whole numbers, so the driver offers the sizes that fill it:
1920 x 1080, 960 x 540 (the default: the desktop), 640 x 360, 480 x 270, 384 x 216 and 320 x 180, each with
8-bit pixels (a palette of 256) and 16-bit ones (RGB 5:6:5, `RGB16_LE`). A screen's bitmap is allocated in chip
RAM (0xE800_0000, where Iris reads), and showing or dragging a screen only reprograms Iris: nothing is copied.
The mouse pointer is Iris's hardware cursor (a "3 plus 1" sprite, up to 32 x 32, scaled like the screen).

## The SD card: sdspi.device

The card is spoken to in SPI mode through the Mirage 2000's SPI controller (0xEF03_0000), as its boot ROM does:
`CMD0`, `CMD8`, `ACMD41`, `CMD58` to start, `CMD9` for the size, `CMD17` and `CMD24` one block at a time. The
device answers the trackdisk commands (the 64-bit ones too) for one unit; at start-up it offers the whole card to
DOS as a node without a handler, and dosboot's partition scan mounts its partitions (a FAT32 card made on a PC:
fat-handler). A card with `AROS.boot` (containing `riscv`) is bootable: the Mirage 2000 project builds one with
AROS's commands and libraries (`make aros` there).

## The keyboard and the mouse: idakbd.hidd, idamouse.hidd

Ida (0xEF05_0000) takes key events (USB codes, pressed or released) into a queue of 16 and counts the mouse's
moves in two 16-bit counters (the Amiga's JOY0DAT idea). Both drivers are adapted from the Amiga's
(`arch/m68k-amiga/hidd/keyboard`, `mouse`) and read Ida 100 times a second from exec's VBLANK interrupt (the
kernel's tick raises `INTB_VERTB`). USB codes become Amiga raw keys through the table of Poseidon's boot keyboard
class; Caps Lock toggles, as an Amiga's locks. Ida also takes a tablet's absolute place on the picture (USB
tablets and touchscreens are absolute): the mouse driver sends it as an absolute event (extended events without
`vHidd_Mouse_Relative`), divided by Iris's current scale, so the pointer goes exactly there.

## Iris's chip RAM

Chip RAM is 512 KB of block RAM for now (the 960 x 540 8-bit screen takes 518,400 bytes of it) and the driver
keeps it for screens; exec's MEMF_CHIP requests are answered from the lowest 8 MB of fast RAM until the
Mirage 2000's SDRAM becomes chip RAM.

## Building

```sh
configure --target=mirage2000-riscv --with-aros-toolchain-install=<dir>   # builds the GCC 16.2 toolchain once
make crosstools
make kernel-mirage2000-riscv kernel-mirage2000-riscv-tests
```

The Mirage 2000 project wraps `core.elf` into its Kickstart format and boots it on its lab bench (a simulation of
the whole machine) with `make test-aros`.

## Status (December 2026)

The kernel self-tests pass; DOS boots to a shell on the serial port (`core-shell`) or, with the display driver
for Iris, to its boot console in a window on the screen (`core`). With an SD card in the slot, AROS boots from it
(`sdspi.device`), loads its commands and libraries from it and runs its Startup-Sequence; you type into its
window on Ida's keyboard and move the pointer with Ida's mouse. **The Workbench** (December 13): AROS's whole
system (`workbench-complete`, `compiler-posixc`, `compiler-stdcio`) on its own card boots to Wanderer's desktop at
960 x 540 in 256 colours; drawers open, windows drag. Without the theme for now: AROS's themed decorations are
true-colour only, and Intuition doesn't fall back to its plain look on an 8-bit screen (the screen fails to open).
Since December 14 the Mirage 2000's chip RAM is 32 MB (the SDRAM module behind Mira, its memory controller): AROS
uses it as MEMF_CHIP, Iris's driver offers 8-, 16- and 32-bit screens, and the Workbench runs in true colour, with
its theme. The Mirage 2000 project now pauses until its board (the Tang Console) arrives.

Changes outside this directory: a `mirage2000` case in `configure.in` and `configure`, and `ACTION_COPY_DIR` in
`arch/all-native/econsole` (needed to boot to the shell from `ECON:`; useful to any port that does; merged
upstream as #2706).
