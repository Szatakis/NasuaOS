#pragma once

#include <stdint.h>

namespace Pci
{
    extern bool found_uhci;
    extern bool found_ohci;
    extern bool found_ehci;
    extern bool found_xhci;
    extern bool found_unknown_usb;

    // One entry per PCI function found during scan(). bar[] holds the raw
    // 32-bit BAR registers (offsets 0x10..0x24); drivers decode them.
    struct DeviceInfo
    {
        uint8_t bus;
        uint8_t slot;
        uint8_t function;
        uint16_t vendor;
        uint16_t device;
        uint8_t class_code;
        uint8_t subclass;
        uint8_t prog_if;
        uint8_t revision;
        uint32_t bar[6];
    };

    uint32_t config_read32(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset);
    uint16_t config_read16(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset);
    uint8_t config_read8(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset);

    void config_write32(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint32_t value);
    void config_write16(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint16_t value);
    void config_write8(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint8_t value);

    // Device table filled by scan().
    int device_count();
    const DeviceInfo* device(int index);

    // Enable I/O space, memory space and bus mastering for a device.
    void enable_device(const DeviceInfo& info);

    void init();
    void scan();
}