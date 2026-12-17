#include "usb.hpp"

namespace Usb
{
    namespace
    {
        struct Interface
        {
            uint8_t number;
            uint8_t protocol;
            bool boot_hid;
            bool has_interrupt_in;
            uint8_t endpoint_address;
            uint16_t max_packet_size;
            uint8_t interval;
        };
    }

    bool find_boot_hid_endpoints(const uint8_t* configuration, size_t length,
                                 BootHidEndpoint* endpoints, size_t capacity,
                                 size_t& endpoint_count)
    {
        endpoint_count = 0;
        if (configuration == nullptr || endpoints == nullptr || capacity == 0 ||
            length < 9 || configuration[0] < 9 || configuration[1] != 2)
        {
            return false;
        }

        const size_t total_length =
            static_cast<size_t>(configuration[2]) |
            (static_cast<size_t>(configuration[3]) << 8);
        if (total_length < configuration[0] || total_length > length)
        {
            return false;
        }

        Interface current = {};
        bool have_interface = false;
        for (size_t offset = 0; offset < total_length;)
        {
            const uint8_t descriptor_length = configuration[offset];
            if (descriptor_length < 2 || descriptor_length > total_length - offset)
            {
                return false;
            }

            const uint8_t descriptor_type = configuration[offset + 1];
            if (descriptor_type == 4)
            {
                if (descriptor_length < 9)
                {
                    return false;
                }

                if (have_interface && current.boot_hid && current.has_interrupt_in)
                {
                    if (endpoint_count >= capacity)
                    {
                        return false;
                    }
                    endpoints[endpoint_count++] = {
                        current.number,
                        current.protocol,
                        current.endpoint_address,
                        current.max_packet_size,
                        current.interval
                    };
                }

                const bool boot_protocol = configuration[offset + 6] == 1;
                const uint8_t protocol = configuration[offset + 7];
                current = {
                    configuration[offset + 2],
                    protocol,
                    configuration[offset + 5] == 3 && boot_protocol &&
                        (protocol == 1 || protocol == 2),
                    false,
                    0,
                    0,
                    0
                };
                have_interface = configuration[offset + 3] == 0;
            }
            else if (descriptor_type == 5 && have_interface && current.boot_hid)
            {
                if (descriptor_length < 7)
                {
                    return false;
                }

                const uint8_t address = configuration[offset + 2];
                const uint8_t attributes = configuration[offset + 3];
                const uint16_t packet_size =
                    static_cast<uint16_t>(configuration[offset + 4]) |
                    (static_cast<uint16_t>(configuration[offset + 5]) << 8);
                const uint16_t max_packet = packet_size & 0x07FF;
                if ((address & 0x80) != 0 && (attributes & 0x03) == 3 &&
                    max_packet != 0 && configuration[offset + 6] != 0 &&
                    !current.has_interrupt_in)
                {
                    current.has_interrupt_in = true;
                    current.endpoint_address = address;
                    current.max_packet_size = max_packet;
                    current.interval = configuration[offset + 6];
                }
            }

            offset += descriptor_length;
        }

        if (have_interface && current.boot_hid && current.has_interrupt_in)
        {
            if (endpoint_count >= capacity)
            {
                return false;
            }
            endpoints[endpoint_count++] = {
                current.number,
                current.protocol,
                current.endpoint_address,
                current.max_packet_size,
                current.interval
            };
        }

        return true;
    }
}
