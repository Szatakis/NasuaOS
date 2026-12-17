# NasuaOS Roadmap

This roadmap tracks features that are planned or incomplete. Checked items are
implemented; unchecked items are not complete.

## Kernel

- [x] Multitasking
- [x] Multithreading
- [x] Custom process scheduler
- [x] Dynamic memory management
- [x] Virtual memory and paging
- [x] User mode and kernel mode (ring 0 kernel, ring 3 for selected applications)
- [x] Process and priority management
- [x] Interrupt system
- [x] SMP (support for multiple CPU cores)
- [x] Kernel logger
- [x] Kernel panic screen
- [x] Safe mode
- [x] Service system
- [x] Boot manager

## GUI and Desktop

- [x] Notification system
- [x] Notification panel opened from the clock, with a notification list and
  quick-setting buttons (some actions may still be visual placeholders)
- [ ] Context menus in File Explorer, Terminal, and on the desktop: copy, paste,
  create files and folders, rename, delete, and properties
- [ ] System clipboard shared by Terminal and SuaEdit
- [ ] Trash with restore and empty operations instead of immediate deletion
- [ ] Taskbar and Alt+Tab window switching
- [x] Desktop icons loaded from `/home/<user>/desktop`, with open, open with,
  rename, delete, create, and properties actions

## Built-in Applications

- [x] Calculator running in ring 3 through the restricted GUI API
- [x] GUI timer events for ring-3 applications
- [x] Snake running in ring 3 through the restricted GUI API and timers
- [x] Run applications in ring 3; prevent applications from bypassing ring-3
  isolation

## Drivers and Hardware

- [ ] USB 1.0
- [ ] USB 1.1
- [ ] USB 2.0
- [ ] USB 3.0
- [ ] USB HID support for keyboards and mice
- [x] Audio drivers
- [x] AC'97
- [x] Intel HDA
- [x] PCI and PCIe
- [ ] AHCI / SATA
- [ ] NVMe
- [x] Virtio GPU
- [x] Virtio network
- [ ] Ethernet drivers
- [x] DHCP
- [x] TCP/IP
- [x] DNS
- [ ] IPv4 and IPv6 support

## Security

- [x] Permission system
- [x] Process isolation with separate address spaces for ring-3 processes
- [x] Process memory protection with user/kernel page permissions and NX
- [x] x86_64 privilege rings: ring 0 for the kernel and ring 3 for selected
  applications; rings 1 and 2 are unused

## Architecture and Development

- [x] Build progress indicators (for example, `[1/120]`)
- [x] AArch64 support
- [ ] AArch32 support
- [x] RISC-V 64-bit support 
- [ ] RISC-V 32-bit support
- [ ] Automated test coverage
- [ ] System debugging tools
- [ ] Recovery mode

## Possible Future Additions
- [ ] Inter-process communication (IPC) for isolated applications
- [ ] System monitor for running processes and resource usage
- [ ] Filesystem check and repair tools
- [ ] Graceful system shutdown and reboot
- [ ] Persistent per-user settings and application configuration

# USB host-controller and HID support

## Problem and approach

An x86_64 USB implementation is in progress: controller discovery,
bounded transfer code, shared enumeration, and boot-HID keyboard/mouse handlers
exist, but end-to-end input has not been verified in QEMU or on physical PCs.
A QEMU run starts UHCI, EHCI, and xHCI and enumerates an emulated boot
keyboard and boot mouse, but real keyboard/mouse input is not yet confirmed.
Finish transfer polling and retain physical-PC compatibility claims only after
hardware testing.

The initial scope is x86_64 PCs and HID keyboards and mice. It does not promise
support for every USB device class or every vendor-specific device, and a
physical-PC compatibility claim must be limited to hardware actually tested.

## Todos

1. [x] Inspect and extend PCI/controller resource discovery for correct per-device
   initialization across all four host-controller types.
2. [ ] Implement and validate UHCI, OHCI, EHCI, and xHCI initialization, transfer scheduling,
   port handling, and safe timeout/error reporting with hardware-appropriate
   DMA and timing.
3. [ ] Verify shared USB enumeration and boot-HID keyboard/mouse input, and
   ensure it does not regress PS/2.
4. [ ] Pass host/build/QEMU checks and update documentation; physical USB
   hardware validation remains outstanding.

## Notes

- The detailed next-agent status, QEMU failure, partial MMIO fix, and exact
  reproduction command are recorded below and in [USB_HANDOFF.md](./USB_HANDOFF.md).
- The worktree is dirty. Preserve all existing changes; do not reset or discard
  edits while working on the USB code.
- The host tests passed, and the x86_64 kernel/ISO built before the latest
  partial MMIO-mapping edit. Re-run all validation after completing that fix.
- The latest QEMU run found UHCI, EHCI, and xHCI. UHCI, EHCI, and xHCI all
  started, `USB` reported three active host controllers, and QEMU enumerated
  both a boot keyboard and a boot mouse. No real-PC behavior has been verified.
- USB reports have been wired to the existing keyboard and mouse paths.
  Verify PS/2 fallback and input-state cleanup on disconnect during QEMU tests.
- Controller reset, BIOS/OS ownership, port reset, transfer completion, and
  debounce timing are protocol-specific; recheck them against the actual
  timer/DMA contracts while reviewing the HCD transfer paths.

## USB implementation handoff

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

### Immediate blocker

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

### Next steps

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

### QEMU reproduction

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