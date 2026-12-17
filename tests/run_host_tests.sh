#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
scheduler_binary="$(mktemp "${TMPDIR:-/tmp}/nasua-scheduler-test.XXXXXX")"
memory_binary="$(mktemp "${TMPDIR:-/tmp}/nasua-memory-test.XXXXXX")"
png_binary="$(mktemp "${TMPDIR:-/tmp}/nasua-png-test.XXXXXX")"
logger_binary="$(mktemp "${TMPDIR:-/tmp}/nasua-logger-test.XXXXXX")"
usb_hid_binary="$(mktemp "${TMPDIR:-/tmp}/nasua-usb-hid-test.XXXXXX")"
trap 'rm -f "$scheduler_binary" "$memory_binary" "$png_binary" "$logger_binary" "$usb_hid_binary"' EXIT

printf '[host-tests] compiling scheduler regression tests with %s\n' "${CXX:-c++}"
"${CXX:-c++}" \
    -std=gnu++20 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -DSCHEDULER_TEST \
    -I"$repo_root/kernel_64bit/x86/src" \
    -I"$repo_root/resources" \
    "$repo_root/tests/scheduler_test.cpp" \
    "$repo_root/kernel_64bit/x86/src/system/scheduler/functions/scheduler.cpp" \
    "$repo_root/kernel_64bit/x86/src/system/scheduler/pr_map/pr_map.cpp" \
    -o "$scheduler_binary"

"$scheduler_binary"
printf '[host-tests] scheduler regression tests passed\n'

printf '[host-tests] compiling memory regression tests with %s\n' "${CXX:-c++}"
"${CXX:-c++}" \
    -std=gnu++20 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -DHEAP_TEST \
    -I"$repo_root/tests/host_include" \
    -I"$repo_root/kernel_64bit/x86/src" \
    -I"$repo_root/kernel_64bit/x86/limine-protocol/include" \
    -I"$repo_root/resources" \
    "$repo_root/tests/memory_test.cpp" \
    "$repo_root/resources/drivers/memory/functions/heap.cpp" \
    "$repo_root/resources/drivers/memory/functions/pmm.cpp" \
    -o "$memory_binary"

"$memory_binary"
printf '[host-tests] memory regression tests passed\n'

printf '[host-tests] compiling PNG decoder tests with %s\n' "${CXX:-c++}"
"${CXX:-c++}" \
    -std=gnu++20 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -I"$repo_root/resources" \
    "$repo_root/tests/png_test.cpp" \
    "$repo_root/resources/libs/png/png.cpp" \
    -o "$png_binary"

"$png_binary" "$repo_root/documentation/images/background_dark.png"
printf '[host-tests] PNG decoder tests passed\n'

printf '[host-tests] compiling logger regression tests with %s\n' "${CXX:-c++}"
"${CXX:-c++}" \
    -std=gnu++20 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -I"$repo_root/kernel_64bit/x86/src" \
    -I"$repo_root/resources" \
    "$repo_root/tests/logger_test.cpp" \
    "$repo_root/kernel_64bit/x86/src/system/sysfunc/logger/logger.cpp" \
    -o "$logger_binary"

"$logger_binary"
printf '[host-tests] logger regression tests passed\n'

printf '[host-tests] compiling USB HID input tests with %s\n' "${CXX:-c++}"
"${CXX:-c++}" \
    -std=gnu++20 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -I"$repo_root/resources" \
    "$repo_root/tests/usb_hid_test.cpp" \
    "$repo_root/resources/drivers/usb/functions/usb_descriptors.cpp" \
    "$repo_root/resources/drivers/usb/functions/usb_hid.cpp" \
    -o "$usb_hid_binary"

"$usb_hid_binary"
printf '[host-tests] USB HID input tests passed\n'
