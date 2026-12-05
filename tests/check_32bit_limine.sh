#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
arm_kernel="$root/kernel_32bit/arm/bin/kernel"
riscv32_kernel="$root/kernel_32bit/risc-v/bin/kernel"
iso="$root/NasuaOS.iso"
tmp_dir="$(mktemp -d)"
trap 'rm -rf "$tmp_dir"' EXIT

arm_header="$(readelf -h "$arm_kernel")"
riscv32_header="$(readelf -h "$riscv32_kernel")"
grep -Eq 'Class:[[:space:]]+ELF32' <<<"$arm_header"
grep -Eq 'Machine:[[:space:]]+ARM' <<<"$arm_header"
grep -Eq 'Class:[[:space:]]+ELF32' <<<"$riscv32_header"
grep -Eq 'Machine:[[:space:]]+RISC-V' <<<"$riscv32_header"

python3 - "$arm_kernel" "$riscv32_kernel" <<'PY'
import subprocess
import sys

for path in sys.argv[1:]:
    output = subprocess.check_output(["readelf", "-lW", path], text=True)
    loads = []
    for line in output.splitlines():
        fields = line.split()
        if fields and fields[0] == "LOAD":
            loads.append(
                tuple(int(fields[index], 16) for index in (1, 2, 4, 5))
            )

    if not loads:
        raise SystemExit(f"{path}: ELF contains no PT_LOAD segments")
    for previous, current in zip(loads, loads[1:]):
        prev_offset, prev_vaddr, prev_filesz, prev_memsz = previous
        offset, vaddr, _, _ = current
        if prev_offset + prev_filesz > offset or prev_vaddr + prev_memsz > vaddr:
            raise SystemExit(
                f"{path}: PT_LOAD segments are out of order or overlap"
            )
PY

grep -Fq 'path: boot():/boot/kernel_32bit/arm/kernel' "$root/.config/limine.conf"
grep -Fq 'path: boot():/boot/kernel_32bit/risc-v/kernel' "$root/.config/limine.conf"

for efi in BOOTIA32.EFI BOOTX64.EFI BOOTAA64.EFI BOOTARM.EFI BOOTRISCV64.EFI BOOTRISCV32.EFI; do
    test -f "$root/iso_root/EFI/BOOT/$efi"
    xorriso -osirrox on -indev "$iso" \
        -extract "/EFI/BOOT/$efi" "$tmp_dir/$efi" >/dev/null 2>&1
    test -s "$tmp_dir/$efi"
    mcopy -i "$root/iso_root/boot/limine/limine-uefi-cd.bin" \
        "::/EFI/BOOT/$efi" "$tmp_dir/embedded-$efi"
    cmp "$root/iso_root/EFI/BOOT/$efi" "$tmp_dir/embedded-$efi"
done

file "$tmp_dir/BOOTIA32.EFI" | grep -Eq 'PE32 executable.*Intel i386'
file "$tmp_dir/BOOTX64.EFI" | grep -Eq 'PE32\+ executable.*x86-64'
file "$tmp_dir/BOOTAA64.EFI" | grep -Eq 'PE32\+ executable.*ARM64'
file "$tmp_dir/BOOTARM.EFI" | grep -Eq 'PE32 executable.*ARM'
file "$tmp_dir/BOOTRISCV64.EFI" | grep -Eq 'PE32\+ executable.*RISC-V 64-bit'
file "$tmp_dir/BOOTRISCV32.EFI" | grep -Eq 'PE32 executable.*RISC-V 32-bit'
printf 'All six EFI loaders and 32-bit kernels are present in %s\n' "$iso"
