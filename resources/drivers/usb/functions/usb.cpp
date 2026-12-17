#include "../driver.hpp"

#include "../controllers/controllers.hpp"
#include "usb_internal.hpp"

#include "drivers/pci/driver.hpp"
#include "drivers/mouse/driver.hpp"

namespace Usb
{
    namespace
    {
        constexpr size_t MAX_USB_DEVICES = 16;
        constexpr size_t MAX_HID_ENDPOINTS_PER_DEVICE = 4;
        constexpr size_t MAX_HID_SLOTS = 8;
        constexpr size_t CONFIGURATION_BUFFER_SIZE = 1024;
        constexpr size_t REPORT_BUFFER_SIZE = 64;

        struct HidEndpointState
        {
            BootHidEndpoint endpoint;
            uint8_t device_slot;
            uint64_t last_poll_tick;
        };

        struct DeviceState
        {
            bool active;
            bool address_may_be_set;
            bool address_assigned;
            bool enumerated;
            Pci::DeviceInfo controller;
            uint8_t port;
            Speed speed;
            uint8_t address;
            uint16_t endpoint_zero_packet_size;
            uint8_t hid_endpoint_count;
            HidEndpointState hid_endpoints[MAX_HID_ENDPOINTS_PER_DEVICE];
        };

        static Pci::DeviceInfo active_controllers[Usb::Internal::MAX_CONTROLLERS] = {};
        static size_t active_controller_count = 0;
        static DeviceState devices[MAX_USB_DEVICES] = {};
        static uint8_t next_address = 1;

        static bool same_controller(const Pci::DeviceInfo& left,
                                    const Pci::DeviceInfo& right)
        {
            return left.bus == right.bus && left.slot == right.slot &&
                   left.function == right.function;
        }

        static bool controller_is_active(const Pci::DeviceInfo& controller)
        {
            for (size_t i = 0; i < active_controller_count; ++i)
            {
                if (same_controller(active_controllers[i], controller))
                {
                    return true;
                }
            }
            return false;
        }

        static bool control_transfer(const Pci::DeviceInfo& controller, uint8_t port,
                                     uint8_t address, Speed speed, uint16_t max_packet_size,
                                     const SetupPacket& setup, uint8_t* data,
                                     size_t length, uint64_t timeout_ms)
        {
            switch (controller.prog_if)
            {
                case 0x00:
                    return Uhci::control_transfer(controller, port, address, speed,
                                                  max_packet_size, setup, data, length,
                                                  timeout_ms);
                case 0x10:
                    return Ohci::control_transfer(controller, port, address, speed,
                                                  max_packet_size, setup, data, length,
                                                  timeout_ms);
                case 0x20:
                    return Ehci::control_transfer(controller, port, address, speed,
                                                  max_packet_size, setup, data, length,
                                                  timeout_ms);
                case 0x30:
                    return Xhci::control_transfer(controller, port, address, speed,
                                                  max_packet_size, setup, data, length,
                                                  timeout_ms);
                default:
                    return false;
            }
        }

        static bool interrupt_in(const Pci::DeviceInfo& controller, uint8_t port,
                                 uint8_t address, Speed speed, uint16_t max_packet_size,
                                 const BootHidEndpoint& endpoint, uint8_t* data,
                                 size_t capacity, size_t& actual_length,
                                 uint64_t timeout_ms)
        {
            switch (controller.prog_if)
            {
                case 0x00:
                    return Uhci::interrupt_in(controller, port, address, speed,
                                              endpoint.endpoint_address, max_packet_size,
                                              endpoint.interval, data, capacity,
                                              actual_length, timeout_ms);
                case 0x10:
                    return Ohci::interrupt_in(controller, port, address, speed,
                                              endpoint.endpoint_address, max_packet_size,
                                              endpoint.interval, data, capacity,
                                              actual_length, timeout_ms);
                case 0x20:
                    return Ehci::interrupt_in(controller, port, address, speed,
                                              endpoint.endpoint_address, max_packet_size,
                                              endpoint.interval, data, capacity,
                                              actual_length, timeout_ms);
                case 0x30:
                    return Xhci::interrupt_in(controller, port, address, speed,
                                              endpoint.endpoint_address, max_packet_size,
                                              endpoint.interval, data, capacity,
                                              actual_length, timeout_ms);
                default:
                    return false;
            }
        }

        static int find_device(const Pci::DeviceInfo& controller, uint8_t port)
        {
            for (size_t i = 0; i < MAX_USB_DEVICES; ++i)
            {
                if (devices[i].active && devices[i].port == port &&
                    same_controller(devices[i].controller, controller))
                {
                    return static_cast<int>(i);
                }
            }
            return -1;
        }

        static bool address_in_use(uint8_t address)
        {
            for (const DeviceState& device : devices)
            {
                if (device.active && device.address == address)
                {
                    return true;
                }
            }
            return false;
        }

        static uint8_t allocate_address()
        {
            for (uint16_t attempts = 0; attempts < 127; ++attempts)
            {
                const uint8_t candidate = next_address;
                next_address = next_address == 127 ? 1 : static_cast<uint8_t>(next_address + 1);
                if (!address_in_use(candidate))
                {
                    return candidate;
                }
            }
            return 0;
        }

        static int allocate_hid_slot()
        {
            bool used[MAX_HID_SLOTS] = {};
            for (const DeviceState& device : devices)
            {
                if (!device.active)
                {
                    continue;
                }
                for (uint8_t i = 0; i < device.hid_endpoint_count; ++i)
                {
                    used[device.hid_endpoints[i].device_slot] = true;
                }
            }
            for (size_t i = 0; i < MAX_HID_SLOTS; ++i)
            {
                if (!used[i])
                {
                    return static_cast<int>(i);
                }
            }
            return -1;
        }

        static bool request_descriptor(DeviceState& device, uint8_t address,
                                       uint16_t descriptor, uint8_t* output,
                                       uint16_t length, uint16_t packet_size)
        {
            const SetupPacket setup = {0x80, 6, descriptor, 0, length};
            return control_transfer(device.controller, device.port, address, device.speed,
                                    packet_size, setup, output, length, 500);
        }

        static bool enumerate_device(DeviceState& device)
        {
            uint8_t descriptor[18] = {};
            uint16_t max_packet_size = device.endpoint_zero_packet_size;
            uint16_t initial_max_packet_size = 8;
            if (device.speed == Speed::high)
            {
                initial_max_packet_size = 64;
            }
            else if (device.speed == Speed::super)
            {
                initial_max_packet_size = 512;
            }
            if (!device.address_assigned &&
                !request_descriptor(device, 0, 0x0100, descriptor, 8,
                                    initial_max_packet_size))
            {
                Uart::puts("[USB] Failed to read the initial device descriptor\n");
                return false;
            }

            if (!device.address_assigned &&
                (descriptor[0] < 8 || descriptor[1] != 1))
            {
                Uart::puts("[USB] Invalid initial device descriptor\n");
                return false;
            }

            if (!device.address_assigned)
            {
                const uint8_t descriptor_packet_size = descriptor[7];
                max_packet_size = descriptor_packet_size;
                if (device.speed == Speed::high)
                {
                    max_packet_size = 64;
                }
                else if (device.speed == Speed::super)
                {
                    if (descriptor_packet_size != 9)
                    {
                        Uart::puts("[USB] Invalid SuperSpeed endpoint-zero packet size\n");
                        return false;
                    }
                    max_packet_size = 512;
                }
                else if (device.speed == Speed::low && descriptor_packet_size != 8)
                {
                    Uart::puts("[USB] Invalid low-speed endpoint-zero packet size\n");
                    return false;
                }
                else if (device.speed == Speed::full &&
                         descriptor_packet_size != 8 && descriptor_packet_size != 16 &&
                         descriptor_packet_size != 32 && descriptor_packet_size != 64)
                {
                    Uart::puts("[USB] Invalid full-speed endpoint-zero packet size\n");
                    return false;
                }

                if (max_packet_size == 0 || max_packet_size > 512)
                {
                    Uart::puts("[USB] Invalid endpoint-zero packet size\n");
                    return false;
                }

                const uint8_t address = device.address;
                const SetupPacket set_address = {0, 5, address, 0, 0};
                device.address_may_be_set = true;
                if (!control_transfer(device.controller, device.port, 0, device.speed,
                                      max_packet_size, set_address, nullptr, 0, 500))
                {
                    Uart::puts("[USB] SET_ADDRESS failed; retaining address until disconnect\n");
                    return false;
                }
                device.address_assigned = true;
                device.endpoint_zero_packet_size = max_packet_size;
                Timer::sleep(2);
            }
            else if (max_packet_size == 0 || max_packet_size > 512)
            {
                Uart::puts("[USB] Invalid endpoint-zero packet size\n");
                return false;
            }

            const uint8_t address = device.address;

            if (!request_descriptor(device, address, 0x0100, descriptor,
                                    sizeof(descriptor), max_packet_size))
            {
                Uart::puts("[USB] Failed to read the full device descriptor\n");
                return false;
            }
            if (descriptor[0] < sizeof(descriptor) || descriptor[1] != 1)
            {
                Uart::puts("[USB] Invalid device descriptor\n");
                return false;
            }

            uint8_t configuration[CONFIGURATION_BUFFER_SIZE] = {};
            if (!request_descriptor(device, address, 0x0200, configuration, 9,
                                    max_packet_size) ||
                configuration[0] < 9 || configuration[1] != 2)
            {
                Uart::puts("[USB] Failed to read the configuration header\n");
                return false;
            }

            const size_t total_length = static_cast<size_t>(configuration[2]) |
                                        (static_cast<size_t>(configuration[3]) << 8);
            if (total_length < 9 || total_length > sizeof(configuration))
            {
                Uart::puts("[USB] Configuration descriptor exceeds supported bounds\n");
                return false;
            }
            if (!request_descriptor(device, address, 0x0200, configuration,
                                    static_cast<uint16_t>(total_length), max_packet_size))
            {
                Uart::puts("[USB] Failed to read the full configuration descriptor\n");
                return false;
            }

            BootHidEndpoint endpoints[MAX_HID_ENDPOINTS_PER_DEVICE] = {};
            size_t endpoint_count = 0;
            if (!find_boot_hid_endpoints(configuration, total_length, endpoints,
                                         MAX_HID_ENDPOINTS_PER_DEVICE, endpoint_count))
            {
                Uart::puts("[USB] Invalid or unsupported HID interface descriptors\n");
                return false;
            }

            const uint8_t configuration_value = configuration[5];
            if (configuration_value == 0)
            {
                Uart::puts("[USB] Invalid configuration value\n");
                return false;
            }
            const SetupPacket set_configuration = {0, 9, configuration_value, 0, 0};
            if (!control_transfer(device.controller, device.port, address, device.speed,
                                 max_packet_size, set_configuration, nullptr, 0, 500))
            {
                Uart::puts("[USB] SET_CONFIGURATION failed\n");
                return false;
            }

            for (size_t i = 0; i < endpoint_count; ++i)
            {
                const SetupPacket set_protocol = {
                    0x21, 0x0B, 0, endpoints[i].interface_number, 0
                };
                if (!control_transfer(device.controller, device.port, address, device.speed,
                                      max_packet_size, set_protocol, nullptr, 0, 500))
                {
                    Uart::puts("[USB] HID SET_PROTOCOL failed; skipping interface\n");
                    continue;
                }

                const int hid_slot = allocate_hid_slot();
                if (hid_slot < 0 ||
                    device.hid_endpoint_count >= MAX_HID_ENDPOINTS_PER_DEVICE)
                {
                    Uart::puts("[USB] HID interface limit reached\n");
                    break;
                }

                HidEndpointState& endpoint =
                    device.hid_endpoints[device.hid_endpoint_count++];
                endpoint.endpoint = endpoints[i];
                endpoint.device_slot = static_cast<uint8_t>(hid_slot);
                endpoint.last_poll_tick = 0;
                Uart::puts(endpoints[i].protocol == 1
                               ? "[USB] Boot keyboard configured\n"
                               : "[USB] Boot mouse configured\n");
            }

            device.enumerated = true;
            return true;
        }

        static void release_device(DeviceState& device)
        {
            bool had_mouse = false;
            for (uint8_t i = 0; i < device.hid_endpoint_count; ++i)
            {
                reset_hid_state(device.hid_endpoints[i].device_slot);
                had_mouse |= device.hid_endpoints[i].endpoint.protocol == 2;
            }
            if (had_mouse)
            {
                Mouse::reset_usb_state();
            }
            device = {};
        }

        static uint64_t interval_ticks(const DeviceState& device,
                                       const BootHidEndpoint& endpoint)
        {
            uint64_t interval_ms = 1;
            if (device.speed == Speed::high || device.speed == Speed::super)
            {
                const uint8_t exponent = endpoint.interval > 16 ? 15 :
                    static_cast<uint8_t>(endpoint.interval - 1);
                const uint64_t microframes = 1ULL << exponent;
                interval_ms = (microframes + 7) / 8;
            }
            else
            {
                interval_ms = endpoint.interval;
            }
            const uint64_t ticks = (interval_ms + 9) / 10;
            return ticks == 0 ? 1 : ticks;
        }
    }

    void init()
    {
        for (int i = 0; i < Pci::device_count(); ++i)
        {
            const Pci::DeviceInfo* device = Pci::device(i);
            if (device == nullptr || device->class_code != 0x0C || device->subclass != 0x03)
            {
                continue;
            }
            if (active_controller_count >= Usb::Internal::MAX_CONTROLLERS)
            {
                Uart::puts("[USB] Controller table is full\n");
                break;
            }

            bool supported = true;
            bool initialized = false;
            switch (device->prog_if)
            {
                case 0x00:
                    initialized = Uhci::init(*device);
                    break;
                case 0x10:
                    initialized = Ohci::init(*device);
                    break;
                case 0x20:
                    initialized = Ehci::init(*device);
                    break;
                case 0x30:
                    initialized = Xhci::init(*device);
                    break;
                default:
                    supported = false;
                    Uart::puts("[USB] Unsupported host-controller programming interface\n");
                    break;
            }

            if (!initialized)
            {
                if (supported)
                {
                    Uart::puts("[USB] Host controller initialization failed\n");
                }
                continue;
            }
            active_controllers[active_controller_count++] = *device;
        }
        Uart::puts("[USB] Active host controllers: ");
        Uart::puthex(active_controller_count);
        Uart::puts("\n");
    }

    bool notify_port_change(const Pci::DeviceInfo& controller, uint8_t port,
                            Speed speed, bool connected)
    {
        if (!controller_is_active(controller) || port == 0)
        {
            return false;
        }

        const int existing = find_device(controller, port);
        if (!connected)
        {
            if (existing >= 0)
            {
                release_device(devices[existing]);
            }
            return true;
        }
        if (existing >= 0)
        {
            DeviceState& device = devices[existing];
            if (device.enumerated ||
                (device.address_may_be_set && !device.address_assigned))
            {
                return true;
            }
            return enumerate_device(device);
        }

        size_t free_slot = MAX_USB_DEVICES;
        for (size_t i = 0; i < MAX_USB_DEVICES; ++i)
        {
            if (!devices[i].active)
            {
                free_slot = i;
                break;
            }
        }
        const uint8_t address = allocate_address();
        if (free_slot == MAX_USB_DEVICES || address == 0)
        {
            Uart::puts("[USB] No device or address slots remain\n");
            return false;
        }

        DeviceState& device = devices[free_slot];
        device = {};
        device.active = true;
        device.controller = controller;
        device.port = port;
        device.speed = speed;
        device.address = address;
        if (!enumerate_device(device))
        {
            if (!device.address_may_be_set)
            {
                release_device(device);
            }
            return false;
        }
        return true;
    }

    void poll()
    {
        Uhci::poll();
        Ohci::poll();
        Ehci::poll();
        Xhci::poll();

        const uint64_t now = Timer::pit_get_ticks();
        for (DeviceState& device : devices)
        {
            if (!device.active)
            {
                continue;
            }
            for (uint8_t i = 0; i < device.hid_endpoint_count; ++i)
            {
                HidEndpointState& endpoint = device.hid_endpoints[i];
                const uint64_t interval = interval_ticks(device, endpoint.endpoint);
                if (now - endpoint.last_poll_tick < interval)
                {
                    continue;
                }
                endpoint.last_poll_tick = now;

                uint8_t report[REPORT_BUFFER_SIZE] = {};
                size_t actual_length = 0;
                if (!interrupt_in(device.controller, device.port, device.address,
                                  device.speed, endpoint.endpoint.max_packet_size,
                                  endpoint.endpoint, report, sizeof(report),
                                  actual_length, 10))
                {
                    continue;
                }

                if (endpoint.endpoint.protocol == 1)
                {
                    if (handle_boot_keyboard_report(endpoint.device_slot, report, actual_length))
                    {
                        Uart::puts("[USB HID] Keyboard report received\n");
                    }
                }
                else if (endpoint.endpoint.protocol == 2)
                {
                    if (handle_boot_mouse_report(endpoint.device_slot, report, actual_length))
                    {
                        Uart::puts("[USB HID] Mouse report received\n");
                    }
                }
            }
        }
    }
}
