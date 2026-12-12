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
| memory | 128 MB at 0x8000_0000 | fast RAM from 0x1000 up to the Kickstart image (a 128 MB machine) |

Two images are built:

- `core-tests.elf` (`make kernel-mirage2000-riscv-tests`): the kernel alone; it runs the kernel self-tests
  (scheduler, FPU across task switches, `Disable()`, cache clearing, pre-emption) and reports on the UART.
- `core.elf` (`make kernel-mirage2000-riscv`): the kernel with DOS, `timer.device`, the shell and its ROM
  commands and the rest of what DOS needs, linked into one image, Amiga-ROM style. With no disk, DOS boots from
  `ECON:` (the emergency console, on the UART) to the shell.

The linker script keeps each module's code and constants together, as on an Amiga ROM: exec's romtag scan jumps
from each module to the end it names, and a module whose second romtag sits in its constants (dosboot) would
otherwise make the scan skip the modules linked after it.

## Building

```sh
configure --target=mirage2000-riscv --with-aros-toolchain-install=<dir>   # builds the GCC 16.2 toolchain once
make crosstools
make kernel-mirage2000-riscv kernel-mirage2000-riscv-tests
```

The Mirage 2000 project wraps `core.elf` into its Kickstart format and boots it on its lab bench (a simulation of
the whole machine) with `make test-aros`.

## Status (December 2026)

The kernel self-tests pass, and DOS boots to a shell on the serial port. Next: a display driver for Iris, the
Mirage 2000's display chip (8-bit palette and 16-bit modes, a hardware cursor), input, and an SD card driver.

Changes outside this directory: a `mirage2000` case in `configure.in` and `configure`, and `ACTION_COPY_DIR` in
`arch/all-native/econsole` (needed to boot to the shell from `ECON:`; useful to any port that does).
