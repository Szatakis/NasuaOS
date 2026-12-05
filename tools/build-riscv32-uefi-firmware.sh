#!/usr/bin/env bash
set -euo pipefail

repo_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
firmware_dir="$repo_root/edk2-bins/riscv32"
source_dir="$repo_root/edk2-bins/u-boot-riscv32"
firmware="$firmware_dir/u-boot.bin"
ramfb_patch="$repo_root/tools/patches/riscv32-ramfb.patch"
uboot_tag=v2025.10
uboot_commit=e50b1e8715011def8aff1588081a2649a2c6cd47

if [[ -s "$firmware" && "$firmware" -nt "$0" &&
      "$firmware" -nt "$ramfb_patch" ]]; then
    exit 0
fi

for tool in git make gcc g++ python3 pkg-config riscv64-unknown-elf-gcc \
    riscv64-linux-gnu-ld bison flex dtc; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'Missing required tool: %s\n' "$tool" >&2
        exit 1
    fi
done

if ! python3 -c 'import elftools' >/dev/null 2>&1; then
    echo "Missing Python module pyelftools (install python3-pyelftools)." >&2
    exit 1
fi

if ! pkg-config --exists gnutls; then
    echo "Missing GnuTLS development files (install libgnutls28-dev)." >&2
    exit 1
fi

if ! pkg-config --exists openssl; then
    echo "Missing OpenSSL development files (install libssl-dev)." >&2
    exit 1
fi

if [[ ! -d "$source_dir/.git" ]]; then
    if [[ -e "$source_dir" ]]; then
        printf 'U-Boot source path exists but is not a Git checkout: %s\n' "$source_dir" >&2
        exit 1
    fi
    git clone --depth 1 --no-recurse-submodules --branch "$uboot_tag" \
        https://github.com/u-boot/u-boot.git "$source_dir"
fi

actual_commit=$(git -C "$source_dir" rev-parse HEAD)
if [[ "$actual_commit" != "$uboot_commit" ]]; then
    printf 'Unexpected U-Boot revision in %s (expected %s, got %s).\n' \
        "$source_dir" "$uboot_commit" "$actual_commit" >&2
    exit 1
fi

if git -C "$source_dir" apply --reverse --check "$ramfb_patch" >/dev/null 2>&1; then
    :
elif git -C "$source_dir" apply --check "$ramfb_patch"; then
    git -C "$source_dir" apply "$ramfb_patch"
else
    printf 'RAMFB patch does not apply to the pinned U-Boot source: %s\n' \
        "$ramfb_patch" >&2
    exit 1
fi

jobs=${UBOOT_JOBS:-2}
make -C "$source_dir" qemu-riscv32_smode_defconfig
make -C "$source_dir" -j"$jobs" \
    CROSS_COMPILE=riscv64-unknown-elf- \
    LD=riscv64-linux-gnu-ld

built_firmware="$source_dir/u-boot.bin"
if [[ ! -s "$built_firmware" ]]; then
    printf 'U-Boot completed without producing firmware: %s\n' "$built_firmware" >&2
    exit 1
fi

mkdir -p "$firmware_dir"
tmp_firmware="$firmware.tmp.$$"
trap 'rm -f "$tmp_firmware"' EXIT
install -m 0644 "$built_firmware" "$tmp_firmware"
mv -f "$tmp_firmware" "$firmware"
