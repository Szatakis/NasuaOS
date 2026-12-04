#!/usr/bin/env bash
set -eo pipefail

repo_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
firmware_dir="$repo_root/edk2-bins/aarch32"
source_dir="$repo_root/edk2-bins/edk2-arm32"
firmware="$firmware_dir/QEMU_EFI.fd"
edk2_tag=edk2-stable202508
edk2_commit=d46aa46c8361194521391aa581593e556c707c6e

if [[ -s "$firmware" && "$firmware" -nt "$0" ]]; then
    exit 0
fi

for tool in git make python3 gcc g++ arm-none-eabi-gcc iasl; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'Missing required tool: %s\n' "$tool" >&2
        exit 1
    fi
done

if [[ ! -r /usr/include/uuid/uuid.h ]]; then
    echo "Missing UUID development headers (install uuid-dev)." >&2
    exit 1
fi

if [[ ! -d "$source_dir/.git" ]]; then
    if [[ -e "$source_dir" ]]; then
        printf 'EDK2 source path exists but is not a Git checkout: %s\n' "$source_dir" >&2
        exit 1
    fi
    git clone --depth 1 --no-recurse-submodules --branch "$edk2_tag" \
        https://github.com/tianocore/edk2.git "$source_dir"
fi

actual_commit=$(git -C "$source_dir" rev-parse HEAD)
if [[ "$actual_commit" != "$edk2_commit" ]]; then
    printf 'Unexpected EDK2 revision in %s (expected %s, got %s).\n' \
        "$source_dir" "$edk2_commit" "$actual_commit" >&2
    exit 1
fi

git -C "$source_dir" submodule update --init

jobs=${EDK2_JOBS:-2}
export WORKSPACE="$source_dir"
export EDK_TOOLS_PATH="$source_dir/BaseTools"
export PYTHON_COMMAND="${PYTHON_COMMAND:-python3}"
export GCC5_ARM_PREFIX="${GCC5_ARM_PREFIX:-arm-none-eabi-}"

make -C "$source_dir/BaseTools" -j"$jobs" \
    EXTRA_OPTFLAGS=-Wno-error=discarded-qualifiers

(
    cd "$source_dir"
    source edksetup.sh
    build -a ARM -t GCC5 -p ArmVirtPkg/ArmVirtQemu.dsc \
        -b RELEASE -n "$jobs"
)

built_firmware="$source_dir/Build/ArmVirtQemu-ARM/RELEASE_GCC5/FV/QEMU_EFI.fd"
if [[ ! -s "$built_firmware" ]]; then
    printf 'EDK2 completed without producing firmware: %s\n' "$built_firmware" >&2
    exit 1
fi

mkdir -p "$firmware_dir"
tmp_firmware="$firmware.tmp.$$"
trap 'rm -f "$tmp_firmware"' EXIT
install -m 0644 "$built_firmware" "$tmp_firmware"
mv -f "$tmp_firmware" "$firmware"
