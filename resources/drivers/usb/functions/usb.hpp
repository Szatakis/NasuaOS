#ifndef USB_D_H
#define USB_D_H

#include <stddef.h>
#include <stdint.h>

#include "drivers/pci/driver.hpp"

namespace Usb
{
    enum class Speed : uint8_t
    {
        low,
        full,
        high,
        super
    };

    struct SetupPacket
    {
        uint8_t request_type;
        uint8_t request;
        uint16_t value;
        uint16_t index;
        uint16_t length;
    };
    static_assert(sizeof(SetupPacket) == 8, "USB setup packets are exactly 8 bytes");

    struct BootHidEndpoint
    {
        uint8_t interface_number;
        uint8_t protocol;
        uint8_t endpoint_address;
        uint16_t max_packet_size;
        uint8_t interval;
    };

    void init();
    void poll();
    bool find_boot_hid_endpoints(const uint8_t* configuration, size_t length,
                                 BootHidEndpoint* endpoints, size_t capacity,
                                 size_t& endpoint_count);
    bool notify_port_change(const Pci::DeviceInfo& controller, uint8_t port,
                            Speed speed, bool connected);
    bool handle_boot_keyboard_report(uint8_t device_slot, const uint8_t* report,
                                     size_t length);
    bool handle_boot_mouse_report(uint8_t device_slot, const uint8_t* report,
                                  size_t length);
    void reset_hid_state(uint8_t device_slot);
}

#endif // USB_D_H