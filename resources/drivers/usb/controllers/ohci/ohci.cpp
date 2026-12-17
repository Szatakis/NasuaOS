#include "ohci.hpp"

#if defined(__x86_64__)
#include "../../driver.hpp"
#include "../../functions/usb_internal.hpp"
#endif

namespace Ohci
{
#if defined(__x86_64__)
    struct Controller
    {
        Pci::DeviceInfo pci_device;
        volatile uint8_t* registers;
        uint64_t hcca_phys;
        uint8_t port_count;
        uint32_t ports[15];
        bool connected[15];
        bool notified[15];
        uint8_t interrupt_toggle[15][128][16];
        uint8_t port_phase[15];
        uint64_t phase_start[15];
    };

    struct alignas(16) EndpointDescriptor
    {
        volatile uint32_t flags;
        volatile uint32_t tail_pointer;
        volatile uint32_t head_pointer;
        volatile uint32_t next;
    };

    struct alignas(16) TransferDescriptor
    {
        volatile uint32_t flags;
        volatile uint32_t current_buffer;
        volatile uint32_t next;
        volatile uint32_t buffer_end;
    };

    static Controller controllers[Usb::Internal::MAX_CONTROLLERS] = {};
    static int controller_count = 0;
    static constexpr uint32_t TD_CC_NOT_ACCESSED = 0xFu << 28;
    static constexpr uint32_t TD_DI_NEVER = 7u << 21;
    static constexpr uint32_t ED_LOW_SPEED = 1u << 13;

    static inline uint32_t read32(volatile uint8_t* base, uint32_t offset)
    {
        return *reinterpret_cast<volatile uint32_t*>(base + offset);
    }

    static inline void write32(volatile uint8_t* base, uint32_t offset, uint32_t value)
    {
        *reinterpret_cast<volatile uint32_t*>(base + offset) = value;
    }

    static bool same_controller(const Pci::DeviceInfo& left,
                                const Pci::DeviceInfo& right)
    {
        return left.bus == right.bus && left.slot == right.slot &&
               left.function == right.function;
    }

    static Controller* find_controller(const Pci::DeviceInfo& device, uint8_t port)
    {
        if (port == 0)
        {
            return nullptr;
        }
        for (int i = 0; i < controller_count; ++i)
        {
            if (same_controller(controllers[i].pci_device, device) &&
                port <= controllers[i].port_count)
            {
                return &controllers[i];
            }
        }
        return nullptr;
    }

    static bool issue_td(Controller& controller, EndpointDescriptor& ed,
                         TransferDescriptor& td, uint64_t ed_phys,
                         uint64_t td_phys, uint64_t dummy_phys,
                         uint8_t address, uint8_t endpoint, uint8_t direction,
                         bool toggle, uint64_t buffer_phys, uint16_t length,
                         uint16_t max_packet_size, bool low_speed, bool periodic,
                         uint8_t interval,
                         uint64_t timeout_ms, size_t& actual_length)
    {
        (void)interval;
        volatile uint32_t* hcca =
            reinterpret_cast<volatile uint32_t*>(
                Memory::paging::get_hhdm_offset() + controller.hcca_phys);
        const uint32_t old_frame = hcca[32];
        ed.flags = (address & 0x7F) |
                   (static_cast<uint32_t>(endpoint & 0x0F) << 7) |
                   (low_speed ? ED_LOW_SPEED : 0) |
                   (static_cast<uint32_t>(max_packet_size & 0x7FF) << 16);
        ed.tail_pointer = static_cast<uint32_t>(dummy_phys);
        ed.head_pointer = static_cast<uint32_t>(td_phys);
        ed.next = 0;
        td.flags = TD_CC_NOT_ACCESSED | TD_DI_NEVER |
                   (static_cast<uint32_t>(toggle ? 1 : 0) << 24) |
                   (static_cast<uint32_t>(direction & 3) << 19);
        td.current_buffer = length == 0 ? 0 : static_cast<uint32_t>(buffer_phys);
        td.next = static_cast<uint32_t>(dummy_phys);
        td.buffer_end = length == 0 ? 0
                                    : static_cast<uint32_t>(buffer_phys + length - 1);
        Usb::Internal::dma_write_barrier();

        if (periodic)
        {
            volatile uint32_t* interrupt_table = hcca;
            for (uint8_t slot = 0; slot < 32; ++slot)
            {
                interrupt_table[slot] = static_cast<uint32_t>(ed_phys);
            }
            const uint32_t control = read32(controller.registers, 0x04);
            write32(controller.registers, 0x04, control | (1u << 2));
        }
        else
        {
            write32(controller.registers, 0x20, static_cast<uint32_t>(ed_phys));
            const uint32_t control = read32(controller.registers, 0x04);
            write32(controller.registers, 0x04, control | (1u << 4));
            write32(controller.registers, 0x08, 1u << 1);
        }

        const bool completed = Usb::Internal::wait_until(
            [&td]() { return (td.flags >> 28) != 0xF; }, timeout_ms);
        Usb::Internal::dma_read_barrier();
        const uint32_t td_flags = td.flags;
        const uint32_t cbp = td.current_buffer;

        uint32_t control = read32(controller.registers, 0x04);
        if (periodic)
        {
            write32(controller.registers, 0x04, control & ~(1u << 2));
            volatile uint32_t* interrupt_table = hcca;
            for (uint8_t slot = 0; slot < 32; ++slot)
            {
                interrupt_table[slot] = 0;
            }
        }
        else
        {
            write32(controller.registers, 0x04, control & ~(1u << 4));
            write32(controller.registers, 0x20, 0);
        }
        Usb::Internal::dma_write_barrier();
        Usb::Internal::wait_until([hcca, old_frame]() { return hcca[32] != old_frame; }, 20);

        if (!completed || ((td_flags >> 28) & 0xF) != 0)
        {
            return false;
        }
        if (length == 0 || cbp == 0)
        {
            actual_length = length;
        }
        else if (cbp >= buffer_phys && cbp <= buffer_phys + length)
        {
            actual_length = static_cast<size_t>(cbp - buffer_phys);
        }
        else
        {
            return false;
        }
        return actual_length <= length;
    }

    static bool alloc_buffer(size_t length, uint64_t& physical,
                             uint8_t*& virtual_address, size_t& page_count)
    {
        page_count = (length + Memory::PAGE_SIZE - 1) / Memory::PAGE_SIZE;
        if (page_count == 0)
        {
            page_count = 1;
        }
        physical = Memory::pmm::alloc_contiguous_pages(
            page_count, Usb::Internal::DMA_LIMIT_32);
        if (physical == 0)
        {
            return false;
        }
        virtual_address = reinterpret_cast<uint8_t*>(
            Memory::paging::get_hhdm_offset() + physical);
        Memory::memset(virtual_address, 0, page_count * Memory::PAGE_SIZE);
        return true;
    }

    static void free_buffer(uint64_t physical, size_t page_count)
    {
        for (size_t page = 0; page < page_count; ++page)
        {
            Memory::pmm::free_page(physical + page * Memory::PAGE_SIZE);
        }
    }

    static bool same_speed_supported(Usb::Speed speed)
    {
        return speed == Usb::Speed::low || speed == Usb::Speed::full;
    }

    bool init(const Pci::DeviceInfo& device)
    {
        if (controller_count >= Usb::Internal::MAX_CONTROLLERS)
        {
            Uart::puts("[OHCI] Controller limit reached\n");
            return false;
        }

        uint64_t mmio_phys = 0;
        for (int i = 0; i < 6; ++i)
        {
            const uint64_t bar = device.bar[i];
            if (bar != 0 && (bar & 1) == 0)
            {
                mmio_phys = bar & ~0xFULL;
                break;
            }
        }
        if (mmio_phys == 0)
        {
            Uart::puts("[OHCI] Missing or invalid MMIO BAR\n");
            return false;
        }

        Pci::enable_device(device);
        volatile uint8_t* registers =
            Usb::Internal::mmio_address(mmio_phys, 0x10000);
        if (registers == nullptr)
        {
            Uart::puts("[OHCI] Could not map MMIO registers\n");
            return false;
        }
        if (read32(registers, 0x00) == 0xFFFFFFFF)
        {
            Uart::puts("[OHCI] MMIO registers are not accessible\n");
            return false;
        }

        uint64_t hcca_phys = 0;
        void* hcca = nullptr;
        if (!Usb::Internal::allocate_dma_page(hcca_phys, hcca))
        {
            Uart::puts("[OHCI] Could not allocate a 32-bit HCCA\n");
            return false;
        }

        write32(registers, 0x04, 0);
        write32(registers, 0x08, 0x00000001);
        if (!Usb::Internal::wait_until(
                [registers]() { return (read32(registers, 0x08) & 1) == 0; }, 100))
        {
            Memory::pmm::free_page(hcca_phys);
            Uart::puts("[OHCI] Host-controller reset timed out\n");
            return false;
        }

        write32(registers, 0x10, 0xFFFFFFFF);
        write32(registers, 0x0C, 0xFFFFFFFF);
        write32(registers, 0x18, static_cast<uint32_t>(hcca_phys));

        constexpr uint32_t frame_interval = 0x2EDF;
        const uint32_t largest_packet = ((frame_interval - 210) * 6 / 7) << 16;
        write32(registers, 0x34, frame_interval | largest_packet);
        write32(registers, 0x40, frame_interval * 9 / 10);

        Controller& controller = controllers[controller_count];
        controller.pci_device = device;
        controller.registers = registers;
        controller.hcca_phys = hcca_phys;
        const uint8_t ports = static_cast<uint8_t>(read32(registers, 0x48) & 0xFF);
        controller.port_count = ports > 15 ? 15 : ports;
        volatile uint32_t* root_ports =
            reinterpret_cast<volatile uint32_t*>(registers + 0x54);
        for (uint8_t port = 0; port < controller.port_count; ++port)
        {
            const uint32_t status = root_ports[port];
            controller.ports[port] = 0x54 + static_cast<uint32_t>(port) * 4;
            controller.connected[port] = (status & 1) != 0;
            controller.notified[port] = false;
            controller.port_phase[port] = controller.connected[port] ? 1 : 0;
            controller.phase_start[port] = Timer::pit_get_ticks();
            const uint32_t changes = status & 0x001F0000;
            if (changes != 0)
            {
                root_ports[port] = changes;
            }
        }

        write32(registers, 0x50, 1u << 16);
        Usb::Internal::dma_write_barrier();
        write32(registers, 0x04, 2u << 6);
        if (!Usb::Internal::wait_for_ticks(20))
        {
            write32(registers, 0x04, 0);
            Memory::pmm::free_page(hcca_phys);
            Uart::puts("[OHCI] Operational-state wait timed out\n");
            return false;
        }

        ++controller_count;
        Uart::puts("[OHCI] Controller started; ports are being monitored\n");
        return true;
    }

    void poll()
    {
        for (int i = 0; i < controller_count; ++i)
        {
            Controller& controller = controllers[i];
            volatile uint32_t* registers =
                reinterpret_cast<volatile uint32_t*>(controller.registers);
            for (uint8_t port = 0; port < controller.port_count; ++port)
            {
                const uint32_t status = registers[controller.ports[port] / 4];
                const bool connected = (status & 1) != 0;
                const uint32_t changes = status & 0x001F0000;
                if (changes != 0)
                {
                    registers[controller.ports[port] / 4] = changes;
                }
                if (connected != controller.connected[port])
                {
                    if (!connected)
                    {
                        Usb::notify_port_change(controller.pci_device,
                                                static_cast<uint8_t>(port + 1),
                                                (status & (1u << 9)) != 0
                                                    ? Usb::Speed::low
                                                    : Usb::Speed::full,
                                                false);
                        controller.notified[port] = false;
                        Memory::memset(controller.interrupt_toggle[port], 0,
                                       sizeof(controller.interrupt_toggle[port]));
                    }
                    controller.connected[port] = connected;
                    controller.port_phase[port] = connected ? 1 : 0;
                    controller.phase_start[port] = Timer::pit_get_ticks();
                    Uart::puts(connected ? "[OHCI] USB device connected\n"
                                         : "[OHCI] USB device disconnected\n");
                }

                if (!connected)
                {
                    continue;
                }

                const uint64_t now = Timer::pit_get_ticks();
                if (controller.port_phase[port] == 1 &&
                    now - controller.phase_start[port] >= 10)
                {
                    const uint32_t current = registers[controller.ports[port] / 4];
                    if ((current & 1) != 0)
                    {
                        registers[controller.ports[port] / 4] = 1u << 4;
                        controller.port_phase[port] = 2;
                        controller.phase_start[port] = now;
                    }
                }
                else if (controller.port_phase[port] == 2 &&
                         (status & (1u << 4)) == 0)
                {
                    controller.port_phase[port] = 3;
                    controller.phase_start[port] = now;
                }
                else if (controller.port_phase[port] == 3 &&
                         now - controller.phase_start[port] >= 1)
                {
                    controller.port_phase[port] = 4;
                    const uint32_t stable =
                        registers[controller.ports[port] / 4];
                    if ((stable & 0x0003) == 0x0003)
                    {
                        const Usb::Speed speed = (stable & (1u << 9)) != 0
                                                     ? Usb::Speed::low
                                                     : Usb::Speed::full;
                        if (Usb::notify_port_change(controller.pci_device,
                                                    static_cast<uint8_t>(port + 1),
                                                    speed, true))
                        {
                            controller.notified[port] = true;
                        }
                        else
                        {
                            controller.port_phase[port] = 5;
                            controller.phase_start[port] = now;
                        }
                    }
                }
                else if (controller.port_phase[port] == 5 &&
                         now - controller.phase_start[port] >= 10)
                {
                    const uint32_t stable =
                        registers[controller.ports[port] / 4];
                    if ((stable & 0x0003) == 0x0003)
                    {
                        const Usb::Speed speed = (stable & (1u << 9)) != 0
                                                     ? Usb::Speed::low
                                                     : Usb::Speed::full;
                        if (Usb::notify_port_change(controller.pci_device,
                                                    static_cast<uint8_t>(port + 1),
                                                    speed, true))
                        {
                            controller.notified[port] = true;
                            controller.port_phase[port] = 4;
                        }
                        else
                        {
                            controller.phase_start[port] = now;
                        }
                    }
                }
            }
        }
    }

    bool control_transfer(const Pci::DeviceInfo& device, uint8_t port, uint8_t address,
                          Usb::Speed speed, uint16_t max_packet_size,
                          const Usb::SetupPacket& setup, uint8_t* data,
                          size_t length, uint64_t timeout_ms)
    {
        Controller* controller = find_controller(device, port);
        if (controller == nullptr || !same_speed_supported(speed) ||
            max_packet_size == 0 || max_packet_size > 64 ||
            (speed == Usb::Speed::low && max_packet_size > 8) ||
            length > setup.length || (length != 0 && data == nullptr))
        {
            return false;
        }
        const uint32_t port_status = read32(controller->registers,
                                            controller->ports[port - 1]);
        if ((port_status & 0x0003) != 0x0003)
        {
            return false;
        }

        const size_t total_size = length > sizeof(setup) ? length : sizeof(setup);
        uint64_t buffer_phys = 0;
        uint8_t* buffer = nullptr;
        size_t buffer_pages = 0;
        if (!alloc_buffer(total_size, buffer_phys, buffer, buffer_pages))
        {
            return false;
        }
        uint64_t descriptors_phys = 0;
        void* descriptors_memory = nullptr;
        if (!Usb::Internal::allocate_dma_page(descriptors_phys, descriptors_memory))
        {
            free_buffer(buffer_phys, buffer_pages);
            return false;
        }
        auto* ed = static_cast<EndpointDescriptor*>(descriptors_memory);
        auto* td = reinterpret_cast<TransferDescriptor*>(
            static_cast<uint8_t*>(descriptors_memory) + 16);
        const uint64_t td_phys = descriptors_phys + 16;
        const uint64_t dummy_phys = descriptors_phys + 32;

        Memory::memcpy(buffer, &setup, sizeof(setup));
        size_t actual = 0;
        bool success = issue_td(*controller, *ed, *td, descriptors_phys,
                                td_phys, dummy_phys, address, 0, 0, false,
                                buffer_phys, sizeof(setup), max_packet_size,
                                speed == Usb::Speed::low,
                                false, 1, timeout_ms, actual) &&
                       actual == sizeof(setup);
        bool toggle = true;
        size_t offset = 0;
        const bool input = (setup.request_type & 0x80) != 0;
        while (success && offset < length)
        {
            const uint16_t packet = static_cast<uint16_t>(
                length - offset < max_packet_size ? length - offset : max_packet_size);
            if (!input)
            {
                Memory::memcpy(buffer + offset, data + offset, packet);
            }
            success = issue_td(*controller, *ed, *td, descriptors_phys,
                               td_phys, dummy_phys, address, 0,
                               input ? 2 : 1, toggle, buffer_phys + offset,
                               packet, max_packet_size, speed == Usb::Speed::low,
                               false, 1,
                               timeout_ms, actual);
            if (!success || (!input && actual != packet) || actual > packet)
            {
                success = false;
                break;
            }
            if (input && actual != 0)
            {
                Memory::memcpy(data + offset, buffer + offset, actual);
            }
            toggle = !toggle;
            offset += actual;
            if (input && actual < packet)
            {
                break;
            }
        }

        if (success)
        {
            const bool status_in = length == 0 || !input;
            success = issue_td(*controller, *ed, *td, descriptors_phys,
                               td_phys, dummy_phys, address, 0,
                               status_in ? 2 : 1, true, 0, 0,
                               max_packet_size, speed == Usb::Speed::low,
                               false, 1,
                               timeout_ms, actual) &&
                      actual == 0;
        }

        Memory::pmm::free_page(descriptors_phys);
        free_buffer(buffer_phys, buffer_pages);
        return success;
    }

    bool interrupt_in(const Pci::DeviceInfo& device, uint8_t port, uint8_t address,
                      Usb::Speed speed, uint8_t endpoint, uint16_t max_packet_size,
                      uint8_t interval, uint8_t* data, size_t capacity,
                      size_t& actual_length, uint64_t timeout_ms)
    {
        actual_length = 0;
        Controller* controller = find_controller(device, port);
        if (controller == nullptr || !same_speed_supported(speed) ||
            (endpoint & 0x80) == 0 || max_packet_size == 0 ||
            max_packet_size > 64 ||
            (speed == Usb::Speed::low && max_packet_size > 8) ||
            capacity < max_packet_size || data == nullptr)
        {
            return false;
        }
        const uint32_t port_status = read32(controller->registers,
                                            controller->ports[port - 1]);
        if ((port_status & 0x0003) != 0x0003)
        {
            return false;
        }

        uint64_t buffer_phys = 0;
        uint8_t* buffer = nullptr;
        size_t buffer_pages = 0;
        if (!alloc_buffer(max_packet_size, buffer_phys, buffer, buffer_pages))
        {
            return false;
        }
        uint64_t descriptors_phys = 0;
        void* descriptors_memory = nullptr;
        if (!Usb::Internal::allocate_dma_page(descriptors_phys, descriptors_memory))
        {
            free_buffer(buffer_phys, buffer_pages);
            return false;
        }
        auto* ed = static_cast<EndpointDescriptor*>(descriptors_memory);
        auto* td = reinterpret_cast<TransferDescriptor*>(
            static_cast<uint8_t*>(descriptors_memory) + 16);
        const uint8_t interval_frames = interval == 0 ? 1 : interval;
        const bool toggle =
            controller->interrupt_toggle[port - 1][address & 0x7F]
                                        [endpoint & 0x0F] != 0;
        const bool success = issue_td(
            *controller, *ed, *td, descriptors_phys, descriptors_phys + 16,
            descriptors_phys + 32, address, endpoint & 0x0F, 2, toggle,
            buffer_phys, max_packet_size, max_packet_size, speed == Usb::Speed::low,
            true, interval_frames, timeout_ms, actual_length);
        if (success && actual_length <= capacity)
        {
            Memory::memcpy(data, buffer, actual_length);
            controller->interrupt_toggle[port - 1][address & 0x7F]
                                        [endpoint & 0x0F] = toggle ? 0 : 1;
        }
        else
        {
            actual_length = 0;
        }
        Memory::pmm::free_page(descriptors_phys);
        free_buffer(buffer_phys, buffer_pages);
        return success;
    }
#else
    bool init(const Pci::DeviceInfo&)
    {
        return false;
    }

    void poll() {}

    bool control_transfer(const Pci::DeviceInfo&, uint8_t, uint8_t,
                          Usb::Speed, uint16_t, const Usb::SetupPacket&,
                          uint8_t*, size_t, uint64_t)
    {
        return false;
    }

    bool interrupt_in(const Pci::DeviceInfo&, uint8_t, uint8_t, Usb::Speed,
                      uint8_t, uint16_t, uint8_t, uint8_t*, size_t,
                      size_t& actual_length, uint64_t)
    {
        actual_length = 0;
        return false;
    }
#endif
}
