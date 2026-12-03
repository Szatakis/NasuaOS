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

These are suggestions for expanding the roadmap, not claims about existing
implementation gaps.

- [ ] Inter-process communication (IPC) for isolated applications
- [ ] System monitor for running processes and resource usage
- [ ] Filesystem check and repair tools
- [ ] Graceful system shutdown and reboot
- [ ] Persistent per-user settings and application configuration
