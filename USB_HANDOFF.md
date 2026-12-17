# USB implementation handoff

## Current state

The worktree contains an in-progress x86_64 USB implementation for UHCI, OHCI,
EHCI, and xHCI, plus shared enumeration and boot-HID keyboard/mouse handling.
The branch is dirty; preserve existing edits and do not reset or discard them.
The software is not complete or hardware-validated.

`make test-host` passed. `make kernel_64bit` and `make -j2 all` passed before
the latest partial MMIO-mapping edit; rerun them before relying on those
results. A QEMU boot was attempted with a UHCI keyboard and xHCI mouse. PCI
found UHCI and xHCI, and UHCI started, but the kernel page-faulted during
`Xhci::init` before xHCI startup or HID enumeration. No successful USB input
has been verified, and physical-PC testing has not been done.

## Immediate blocker

The QEMU serial log reported:

```text
[UHCI] Controller started; ports are being monitored
[PAGE FAULT] Address: 0xFFFF80C000000000
[PAGE FAULT] Error: 0x0000000000000008
[PAGE FAULT] RIP: 0xFFFFFFFF80052032
[VMM] Refusing to replace existing mapping at 0xFFFF80C000000000
```

`addr2line` resolved the RIP to `Xhci::init`, at the read of the controller
capability registers. The HCDs were using `HHDM + BAR` for MMIO; QEMU places
the xHCI BAR in a high physical region that is not safely accessible through
that mapping.

A partial fix now exists:

- `usb_internal.hpp` changes `mmio_address` to accept `(physical, length)` and
  maps pages in a dedicated virtual window with PCD/PWT flags.
- `Memory::vmm` now permits PCD/PWT mapping flags.
- The EHCI, OHCI, and xHCI call sites still use the old one-argument helper.
  Update them to request an adequately sized window (at least 64 KiB for
  xHCI), check for a null result, and handle mapping failures explicitly.
- Verify that the dedicated virtual window is unused and that mapping is
  correct for high BARs before assuming the fault is fixed.

## Next steps

1. Finish and compile-check the MMIO mapping change; confirm all three HCD
   call sites use the new helper and report errors instead of dereferencing
   null.
2. Run `make kernel_64bit`, `make test-host`, and `make -j2 all`.
3. Re-run the QEMU reproduction below. First confirm UHCI and xHCI both
   initialize without a page fault; then confirm the boot keyboard and mouse
   enumerate and produce input. Add EHCI/OHCI devices to the VM test if
   practical.
4. Review the HCD transfer paths and USB manager after QEMU starts. In
   particular verify setup/data/status sequencing, descriptor endpoint-zero
   packet sizes, short packets, DMA safety, ring/toggle handling, disconnect
   cleanup, and retry behavior.
5. Keep the documentation explicit that physical USB hardware is untested.
   Do not claim universal real-PC compatibility without real-device testing.

## QEMU reproduction

From the repository root, build the ISO and run:

```sh
make -j2 all
timeout 35s qemu-system-x86_64 \
  -cpu max -M pc,i8042=on -m 2G \
  -drive if=pflash,unit=0,format=raw,file=edk2-bins/code-x86_64.fd,readonly=on \
  -drive if=pflash,unit=1,format=raw,file=edk2-bins/vars-x86_64.fd \
  -cdrom NasuaOS.iso -boot d -display none -monitor none \
  -serial file:/tmp/nasua-usb-qemu.log -no-reboot -no-shutdown \
  -device piix3-usb-uhci,id=uhci -device usb-kbd,bus=uhci.0 \
  -device qemu-xhci,id=xhci -device usb-mouse,bus=xhci.0
```

The prior run ended with timeout exit status 124, as expected for a running
VM; inspect `/tmp/nasua-usb-qemu.log` for boot and USB-controller results.
