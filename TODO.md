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

The x86_64 kernel detects UHCI, OHCI, EHCI, and xHCI PCI functions, but the
controller initializers currently only print status messages. Add practical
USB host-controller support and USB HID keyboard/mouse input, using the
existing PCI, timer, memory/DMA, keyboard, and mouse infrastructure. Preserve
PS/2 input and use USB protocol-defined waits and bounded timeouts rather than
assuming a particular machine's timing.

The initial scope is x86_64 PCs and HID keyboards and mice. It does not promise
support for every USB device class or every vendor-specific device, and a
physical-PC compatibility claim must be limited to hardware actually tested.

## Todos

1. Inspect and extend PCI/controller resource discovery for correct per-device
   initialization across all four host-controller types.
2. Implement UHCI, OHCI, EHCI, and xHCI initialization, transfer scheduling,
   port handling, and safe timeout/error reporting with hardware-appropriate
   DMA and timing.
3. Add shared USB enumeration and boot-HID keyboard/mouse handling, then route
   reports into existing input behavior without regressing PS/2.
4. Add focused host/build checks and directly related documentation; validate
   available QEMU configurations and record any real-hardware validation gap.

## Notes

- Existing controller files are stubs; `Pci::DeviceInfo` already records the
  PCI identity and raw BARs, while PCI scan currently aggregates only
  controller-type booleans.
- Existing keyboard and mouse drivers are PS/2-oriented. USB input needs a
  clean report-to-input path that does not confuse HID usages with PS/2
  scancodes or prevent PS/2 fallback.
- Controller reset, BIOS/OS ownership, port reset, transfer completion, and
  debounce timing are protocol-specific; use bounded waits and the kernel's
  actual time/DMA facilities after verifying their contracts.