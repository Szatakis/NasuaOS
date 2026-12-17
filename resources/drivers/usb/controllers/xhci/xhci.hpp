#ifndef XHCI_H
#define XHCI_H

#include "drivers/pci/driver.hpp"
#include "../../functions/usb.hpp"

namespace Xhci
{
    bool init(const Pci::DeviceInfo& device);
    void poll();
    bool control_transfer(const Pci::DeviceInfo& device, uint8_t port, uint8_t address,
                          Usb::Speed speed, uint16_t max_packet_size,
                          const Usb::SetupPacket& setup, uint8_t* data,
                          size_t length, uint64_t timeout_ms);
    bool interrupt_in(const Pci::DeviceInfo& device, uint8_t port, uint8_t address,
                      Usb::Speed speed, uint8_t endpoint, uint16_t max_packet_size,
                      uint8_t interval, uint8_t* data, size_t capacity,
                      size_t& actual_length, uint64_t timeout_ms);
}

#endif // XHCI_H