#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
arm_kernel="$root/kernel_32bit/arm/bin/kernel"
riscv32_kernel="$root/kernel_32bit/risc-v/bin/kernel"
arm_manager="$root/utilities/boot_options/boot_mgr_32/bin-aarch32/boot_mgr"
riscv32_manager="$root/utilities/boot_options/boot_mgr_32/bin-riscv32/boot_mgr"
iso="$root/NasuaOS.iso"
tmp_dir="$(mktemp -d)"
trap 'rm -rf "$tmp_dir"' EXIT

arm_header="$(readelf -h "$arm_kernel")"
riscv32_header="$(readelf -h "$riscv32_kernel")"
arm_manager_header="$(readelf -h "$arm_manager")"
riscv32_manager_header="$(readelf -h "$riscv32_manager")"
grep -Eq 'Class:[[:space:]]+ELF32' <<<"$arm_header"
grep -Eq 'Machine:[[:space:]]+ARM' <<<"$arm_header"
grep -Eq 'Class:[[:space:]]+ELF32' <<<"$riscv32_header"
grep -Eq 'Machine:[[:space:]]+RISC-V' <<<"$riscv32_header"
grep -Eq 'Class:[[:space:]]+ELF32' <<<"$arm_manager_header"
grep -Eq 'Machine:[[:space:]]+ARM' <<<"$arm_manager_header"
grep -Eq 'Class:[[:space:]]+ELF32' <<<"$riscv32_manager_header"
grep -Eq 'Machine:[[:space:]]+RISC-V' <<<"$riscv32_manager_header"

python3 - "$arm_kernel" "$riscv32_kernel" "$arm_manager" "$riscv32_manager" <<'PY'
import subprocess
import sys

def load_ranges(path):
    output = subprocess.check_output(["readelf", "-lW", path], text=True)
    loads = []
    for line in output.splitlines():
        fields = line.split()
        if fields and fields[0] == "LOAD":
            loads.append(tuple(int(fields[index], 16) for index in (2, 3, 4, 5)))
    if not loads:
        raise SystemExit(f"{path}: ELF contains no PT_LOAD segments")
    return loads


for path in sys.argv[1:]:
    loads = load_ranges(path)
    if "boot_mgr" not in path:
        for previous, current in zip(loads, loads[1:]):
            _, prev_vaddr, _, prev_memsz = previous
            _, vaddr, _, _ = current
            if prev_vaddr + prev_memsz > vaddr:
                raise SystemExit(
                    f"{path}: PT_LOAD segments are out of order or overlap"
                )

for kernel, manager in ((sys.argv[1], sys.argv[3]), (sys.argv[2], sys.argv[4])):
    kernel_ranges = load_ranges(kernel)
    manager_ranges = load_ranges(manager)
    for _, kernel_start, _, kernel_size in kernel_ranges:
        for _, manager_start, _, manager_size in manager_ranges:
            if (kernel_start < manager_start + manager_size and
                    manager_start < kernel_start + kernel_size):
                raise SystemExit(
                    f"{manager}: PT_LOAD range overlaps {kernel}"
                )
PY

grep -Fq 'path: boot():/boot/utils/boot_mgr_arm32' "$root/.config/limine.conf"
grep -Fq 'module_path: boot():/boot/kernel_32bit/arm/kernel' "$root/.config/limine.conf"
grep -Fq 'path: boot():/boot/utils/boot_mgr_riscv32' "$root/.config/limine.conf"
grep -Fq 'module_path: boot():/boot/kernel_32bit/risc-v/kernel' "$root/.config/limine.conf"
! grep -Eq 'limine-(aarch32|riscv32)\.conf|AARCH32_LIMINE_CONFIG|RISCV32_LIMINE_CONFIG' \
    "$root/GNUmakefile"
test "$(find "$root/.config" -maxdepth 1 -name 'limine*.conf' | wc -l)" -eq 1
test "$(find "$root/.config" -name 'limine.conf.template' | wc -l)" -eq 1
test -s "$root/iso_root/boot/utils/boot_mgr_arm32"
test -s "$root/iso_root/boot/utils/boot_mgr_riscv32"

for manager in boot_mgr_arm32 boot_mgr_riscv32; do
    xorriso -osirrox on -indev "$iso" \
        -extract "/boot/utils/$manager" "$tmp_dir/$manager" >/dev/null 2>&1
    cmp "$root/iso_root/boot/utils/$manager" "$tmp_dir/$manager"
done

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
