# Building NasuaOS

This guide explains how to build NasuaOS from source.

## Requirements

Install the following tools before building:

- Git
- Curl
- GCC
- G++
- CMake
- Xorriso
- Clang
- LLD
- NASM
- Mtools
- Python 3
- UnZip
- XZ-Utils
- Make
- QEMU *(optional, recommended for testing)*

## Clone the Repository

```bash
git clone https://github.com/Szatakis/NasuaOS.git
cd NasuaOS
```

## Build

Compile the operating system:

```bash
make all
```

## Build and Run

The ISO built by `make all` contains the kernels and Limine entries for all
supported architectures. Select an explicit run target for the machine you
want to emulate; bare `make run` intentionally does not choose an architecture.

```bash
make run-x86_64
```

For RISC-V32, the pinned U-Boot build initializes QEMU RAMFB and exposes it
through EFI GOP before handing off to Limine, so the boot menu uses the
graphical display.

# Platform Setup

## Ubuntu / Debian

Install the required packages:

```bash
sudo apt update

sudo apt install git curl make gcc g++ cmake xorriso clang lld nasm mtools \
    python3 python3-pyelftools unzip xz-utils qemu-system-x86 qemu-system-arm \
    qemu-system-misc acpica-tools gcc-arm-none-eabi uuid-dev pkg-config bison \
    flex device-tree-compiler gcc-riscv64-unknown-elf \
    binutils-riscv64-linux-gnu libgnutls28-dev libssl-dev
```

This package set includes the build and emulator dependencies for the
standard multi-architecture ISO and the AArch32/RISC-V32 Limine run targets.
The run targets download prebuilt QEMU firmware from NasuaOS-Bootloader.
Rebuilding that firmware from source is optional; use
`make aarch32-uefi-firmware` or `make riscv32-uefi-firmware` and install the
corresponding cross-compilers and firmware build dependencies.

Clone the repository:

```bash
git clone https://github.com/Szatakis/NasuaOS.git
cd NasuaOS
```

Build the project:

Building NasuaOS

To build the complete NasuaOS ISO image, run:

```bash
make all
```

For a cleaner build output with synchronized target logs and less terminal noise, use:

```bash
make --output-sync=target --silent
```

Run a specific architecture:

```bash
make run-x86_64
```

## Windows (WSL / WSL2)

### 1. Install WSL

Install WSL with either:

- Ubuntu
- Debian

### 2. Install Dependencies

### 3. Instal QEMU on windows (optional)

Inside your Linux distribution, follow the **Ubuntu / Debian** instructions above.

---

# Build Targets

| Command | Description |
|---------|-------------|
| `make all` | Build NasuaOS |
| `make run-x86_64` | Build and run the multi-architecture ISO in x86-64 QEMU |
| `make run-aarch32` | Run the multi-architecture ISO on AArch32 QEMU |
| `make run-riscv32` | Run the multi-architecture ISO on RISC-V32 QEMU |
| `make compress` | Compress the ISO to `NasuaOS-x86_64.iso.xz` (requires `xz`) |
| `make clean` | Remove build artifacts |

`make run` is intentionally rejected: choose the architecture-specific target.

# Troubleshooting

### `make: command not found`

Install Make:

```bash
sudo apt install make
```

### `nasm: command not found`

```bash
sudo apt install nasm
```

### `clang: command not found`

```bash
sudo apt install clang lld
```

### `xorriso: command not found`

```bash
sudo apt install xorriso
```