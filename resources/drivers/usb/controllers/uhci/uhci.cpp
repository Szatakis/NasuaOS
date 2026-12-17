#include "uhci.hpp"

#if defined(__x86_64__)
#include "../../driver.hpp"
#include "../../functions/usb_internal.hpp"
#endif

namespace Uhci
{
#if defined(__x86_64__)
    struct Controller
    {
        Pci::DeviceInfo pci_device;
        uint16_t io_base;
        uint64_t frame_list_phys;
        volatile uint32_t* frame_list;
        uint16_t ports[2];
        bool connected[2];
        bool notified[2];
        uint8_t interrupt_toggle[2][128][16];
        uint8_t port_phase[2];
        uint64_t phase_start[2];
    };

    struct alignas(16) QueueHead
    {
        volatile uint32_t horizontal;
        volatile uint32_t element;
        uint32_t reserved[2];
    };

    struct alignas(16) TransferDescriptor
    {
        volatile uint32_t link;
        volatile uint32_t status;
        volatile uint32_t token;
        volatile uint32_t buffer;
    };

    static Controller controllers[Usb::Internal::MAX_CONTROLLERS] = {};
    static int controller_count = 0;
    static constexpr uint32_t TD_ACTIVE = 1u << 23;
    static constexpr uint32_t TD_IOC = 1u << 24;
    static constexpr uint32_t TD_LOW_SPEED = 1u << 26;
    static constexpr uint32_t TD_ERROR_COUNT = 3u << 27;
    static constexpr uint32_t LINK_TERMINATE = 1u;
    static constexpr uint32_t LINK_QUEUE_HEAD = 2u;

    static bool wait_command(uint16_t base, uint16_t mask, uint16_t expected,
                             uint64_t timeout_ms)
    {
        return Usb::Internal::wait_until(
            [base, mask, expected]() { return (inw(base) & mask) == expected; },
            timeout_ms);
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
            if (same_controller(controllers[i].pci_device, device) && port <= 2)
            {
                return &controllers[i];
            }
        }
        return nullptr;
    }

    static bool transfer_token(Controller& controller, QueueHead& queue,
                               TransferDescriptor& td, uint64_t td_phys,
                               uint64_t queue_phys, uint64_t buffer_phys,
                               uint8_t address, uint8_t endpoint, uint8_t pid,
                               bool toggle, uint16_t packet_length, bool low_speed,
                               uint16_t frame_interval, uint64_t timeout_ms,
                               size_t& actual_length)
    {
        td.link = LINK_TERMINATE;
        td.status = TD_ACTIVE | TD_IOC | TD_ERROR_COUNT |
                    (low_speed ? TD_LOW_SPEED : 0);
        const uint16_t encoded_length = packet_length == 0
                                            ? 0x07FF
                                            : static_cast<uint16_t>(packet_length - 1);
        td.token = static_cast<uint32_t>(pid) |
                   (static_cast<uint32_t>(address & 0x7F) << 8) |
                   (static_cast<uint32_t>(endpoint & 0x0F) << 15) |
                   (static_cast<uint32_t>(toggle) << 19) |
                   (static_cast<uint32_t>(encoded_length) << 21);
        td.buffer = packet_length == 0 ? 0 : static_cast<uint32_t>(buffer_phys);
        queue.horizontal = LINK_TERMINATE;
        queue.element = static_cast<uint32_t>(td_phys);
        Usb::Internal::dma_write_barrier();

        const uint16_t interval = frame_interval == 0 ? 1 : frame_interval;
        const uint16_t current_frame = inw(controller.io_base + 6) & 0x03FF;
        const uint16_t target_frame = static_cast<uint16_t>(
            (current_frame + interval) & 0x03FF);
        for (uint32_t frame = 0; frame < 1024; ++frame)
        {
            controller.frame_list[frame] =
                interval == 1 || frame == target_frame
                    ? static_cast<uint32_t>(queue_phys) | LINK_QUEUE_HEAD
                    : LINK_TERMINATE;
        }
        Usb::Internal::dma_write_barrier();

        const bool completed = Usb::Internal::wait_until(
            [&td]() { return (td.status & TD_ACTIVE) == 0; }, timeout_ms);
        Usb::Internal::dma_read_barrier();
        const uint32_t status = td.status;

        for (uint32_t frame = 0; frame < 1024; ++frame)
        {
            controller.frame_list[frame] = LINK_TERMINATE;
        }
        queue.element = LINK_TERMINATE;
        Usb::Internal::dma_write_barrier();
        Usb::Internal::wait_for_ticks(10);

        if (!completed || (status & 0x007F0000u) != 0)
        {
            return false;
        }
        actual_length = packet_length == 0
                            ? 0
                            : static_cast<size_t>((status & 0x07FFu) + 1);
        return actual_length <= packet_length;
    }

    static bool perform_transfer(Controller& controller, QueueHead& queue,
                                 TransferDescriptor& td, uint64_t queue_phys,
                                 uint64_t td_phys, uint8_t address,
                                 uint8_t endpoint, uint8_t pid, bool toggle,
                                 uint64_t buffer_phys,
                                 uint16_t length, uint16_t max_packet_size,
                                 bool low_speed, uint16_t interval,
                                 uint64_t timeout_ms,
                                 size_t& actual_length)
    {
        (void)max_packet_size;
        return transfer_token(
            controller, queue, td, td_phys, queue_phys, buffer_phys,
            address, endpoint, pid, toggle, length, low_speed,
            interval, timeout_ms, actual_length);
    }

    bool init(const Pci::DeviceInfo& device)
    {
        if (controller_count >= Usb::Internal::MAX_CONTROLLERS)
        {
            Uart::puts("[UHCI] Controller limit reached\n");
            return false;
        }

        uint16_t io_base = 0;
        for (int i = 0; i < 6; ++i)
        {
            const uint64_t bar = device.bar[i];
            if ((bar & 1) != 0)
            {
                io_base = static_cast<uint16_t>(bar & ~0x3ULL);
                break;
            }
        }
        if (io_base == 0 || io_base > 0xFF00)
        {
            Uart::puts("[UHCI] Missing or invalid I/O BAR\n");
            return false;
        }

        Pci::enable_device(device);

        void* frame_list_memory = nullptr;
        uint64_t allocated_frame_list_phys = 0;
        if (!Usb::Internal::allocate_dma_page(allocated_frame_list_phys, frame_list_memory))
        {
            Uart::puts("[UHCI] Could not allocate a 32-bit frame list\n");
            return false;
        }

        auto* frame_list = static_cast<volatile uint32_t*>(frame_list_memory);
        for (uint32_t i = 0; i < 1024; ++i)
        {
            frame_list[i] = 1;
        }

        outw(io_base, 0);
        if (!wait_command(io_base + 2, 0x0020, 0x0020, 100))
        {
            Memory::pmm::free_page(allocated_frame_list_phys);
            Uart::puts("[UHCI] Controller did not halt\n");
            return false;
        }

        outw(io_base, 0x0004);
        if (!Usb::Internal::wait_for_ticks(50))
        {
            Memory::pmm::free_page(allocated_frame_list_phys);
            Uart::puts("[UHCI] Global reset wait timed out\n");
            return false;
        }
        outw(io_base, 0);

        outw(io_base, 0x0002);
        if (!wait_command(io_base, 0x0002, 0, 100))
        {
            Memory::pmm::free_page(allocated_frame_list_phys);
            Uart::puts("[UHCI] Host-controller reset timed out\n");
            return false;
        }

        outw(io_base + 2, 0x003F);
        outw(io_base + 6, 0);
        outl(io_base + 8, static_cast<uint32_t>(allocated_frame_list_phys));
        outb(io_base + 12, 0x40);
        outw(io_base + 4, 0);

        Controller& controller = controllers[controller_count];
        controller.pci_device = device;
        controller.io_base = io_base;
        controller.frame_list_phys = allocated_frame_list_phys;
        controller.frame_list = frame_list;
        for (uint8_t port = 0; port < 2; ++port)
        {
            const uint16_t value = inw(io_base + 0x10 + port * 2);
            controller.ports[port] = static_cast<uint16_t>(io_base + 0x10 + port * 2);
            controller.connected[port] = (value & 1) != 0;
            controller.notified[port] = false;
            controller.port_phase[port] = controller.connected[port] ? 1 : 0;
            controller.phase_start[port] = Timer::pit_get_ticks();
            outw(controller.ports[port],
                 (value & ((1u << 2) | (1u << 9))) | (value & 0x002A));
        }

        Usb::Internal::dma_write_barrier();
        outw(io_base, 0x00C1);
        if (!wait_command(io_base + 2, 0x0020, 0, 100))
        {
            outw(io_base, 0);
            if (wait_command(io_base + 2, 0x0020, 0x0020, 100))
            {
                Memory::pmm::free_page(allocated_frame_list_phys);
            }
            Uart::puts("[UHCI] Controller failed to enter the running state\n");
            return false;
        }

        ++controller_count;
        Uart::puts("[UHCI] Controller started; ports are being monitored\n");
        return true;
    }

    void poll()
    {
        for (int i = 0; i < controller_count; ++i)
        {
            Controller& controller = controllers[i];
            for (uint8_t port = 0; port < 2; ++port)
            {
                const uint16_t status = inw(controller.ports[port]);
                const bool connected = (status & 1) != 0;
                if ((status & 0x0002) != 0)
                {
                    outw(controller.ports[port],
                         (status & ((1u << 2) | (1u << 9))) | (status & 0x002A));
                }
                if (connected != controller.connected[port])
                {
                    if (!connected)
                    {
                        Usb::notify_port_change(controller.pci_device,
                                                static_cast<uint8_t>(port + 1),
                                                (inw(controller.ports[port]) & (1u << 8))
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
                    Uart::puts(connected ? "[UHCI] USB device connected\n"
                                         : "[UHCI] USB device disconnected\n");
                }

                if (!connected)
                {
                    continue;
                }

                const uint64_t now = Timer::pit_get_ticks();
                if (controller.port_phase[port] == 1 &&
                    now - controller.phase_start[port] >= 10)
                {
                    const uint16_t current = inw(controller.ports[port]);
                    if ((current & 1) != 0)
                    {
                        outw(controller.ports[port],
                             (current & ((1u << 2) | 0x002A)) | (1u << 9));
                        controller.port_phase[port] = 2;
                        controller.phase_start[port] = now;
                    }
                }
                else if (controller.port_phase[port] == 2 &&
                         now - controller.phase_start[port] >= 5)
                {
                    const uint16_t current = inw(controller.ports[port]);
                    outw(controller.ports[port],
                         (current & ((1u << 2) | 0x002A)) & ~(1u << 9));
                    controller.port_phase[port] = 3;
                    controller.phase_start[port] = now;
                }
                else if (controller.port_phase[port] == 3 &&
                         now - controller.phase_start[port] >= 1)
                {
                    controller.port_phase[port] = 4;
                    const uint16_t stable = inw(controller.ports[port]);
                    if ((stable & 0x0005) == 0x0005)
                    {
                        const Usb::Speed speed = (stable & (1u << 8)) != 0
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
                    const uint16_t stable = inw(controller.ports[port]);
                    if ((stable & 0x0005) == 0x0005)
                    {
                        const Usb::Speed speed = (stable & (1u << 8)) != 0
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
        if (controller == nullptr || speed == Usb::Speed::high ||
            speed == Usb::Speed::super || max_packet_size == 0 ||
            max_packet_size > 64 || length > setup.length ||
            (speed == Usb::Speed::low && max_packet_size > 8) ||
            (length != 0 && data == nullptr))
        {
            return false;
        }
        const uint16_t port_status = inw(controller->ports[port - 1]);
        if ((port_status & 0x0005) != 0x0005)
        {
            return false;
        }

        const size_t payload_size = length > sizeof(setup) ? length : sizeof(setup);
        const size_t page_count =
            (payload_size + Memory::PAGE_SIZE - 1) / Memory::PAGE_SIZE;
        const uint64_t buffer_phys =
            Memory::pmm::alloc_contiguous_pages(page_count, Usb::Internal::DMA_LIMIT_32);
        if (buffer_phys == 0)
        {
            return false;
        }
        auto* buffer = reinterpret_cast<uint8_t*>(
            Memory::paging::get_hhdm_offset() + buffer_phys);

        uint64_t queue_phys = 0;
        void* queue_memory = nullptr;
        if (!Usb::Internal::allocate_dma_page(queue_phys, queue_memory))
        {
            for (size_t page = 0; page < page_count; ++page)
            {
                Memory::pmm::free_page(buffer_phys + page * Memory::PAGE_SIZE);
            }
            return false;
        }

        auto* queue = static_cast<QueueHead*>(queue_memory);
        auto* td = reinterpret_cast<TransferDescriptor*>(
            static_cast<uint8_t*>(queue_memory) + sizeof(QueueHead));
        const uint64_t td_phys = queue_phys + sizeof(QueueHead);
        Memory::memcpy(buffer, &setup, sizeof(setup));
        size_t actual = 0;
        bool success = perform_transfer(*controller, *queue, *td, queue_phys,
                                        td_phys, address, 0, 0x2D, false,
                                        buffer_phys, sizeof(setup),
                                        max_packet_size, speed == Usb::Speed::low,
                                        1,
                                        timeout_ms, actual) &&
                       actual == sizeof(setup);
        bool toggle = true;
        size_t offset = 0;
        while (success && offset < length)
        {
            const uint16_t packet = static_cast<uint16_t>(
                length - offset < max_packet_size ? length - offset : max_packet_size);
            const bool input = (setup.request_type & 0x80) != 0;
            if (!input)
            {
                Memory::memcpy(buffer + offset, data + offset, packet);
            }
            success = perform_transfer(*controller, *queue, *td, queue_phys,
                                       td_phys, address, 0,
                                       input ? 0x69 : 0xE1, toggle,
                                       buffer_phys + offset,
                                       packet, max_packet_size,
                                       speed == Usb::Speed::low, 1,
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
            const bool status_in = length == 0 || (setup.request_type & 0x80) == 0;
            success = perform_transfer(*controller, *queue, *td, queue_phys,
                                       td_phys, address, 0,
                                       status_in ? 0x69 : 0xE1, true,
                                       buffer_phys, 0, max_packet_size,
                                       speed == Usb::Speed::low, 1,
                                       timeout_ms, actual) &&
                      actual == 0;
        }

        Memory::pmm::free_page(queue_phys);
        for (size_t page = 0; page < page_count; ++page)
        {
            Memory::pmm::free_page(buffer_phys + page * Memory::PAGE_SIZE);
        }
        return success;
    }

    bool interrupt_in(const Pci::DeviceInfo& device, uint8_t port, uint8_t address,
                      Usb::Speed speed, uint8_t endpoint, uint16_t max_packet_size,
                      uint8_t interval, uint8_t* data, size_t capacity,
                      size_t& actual_length, uint64_t timeout_ms)
    {
        actual_length = 0;
        Controller* controller = find_controller(device, port);
        if (controller == nullptr || speed == Usb::Speed::high ||
            speed == Usb::Speed::super || (endpoint & 0x80) == 0 ||
            max_packet_size == 0 || max_packet_size > 64 ||
            (speed == Usb::Speed::low && max_packet_size > 8) ||
            capacity < max_packet_size || data == nullptr)
        {
            return false;
        }
        const uint16_t port_status = inw(controller->ports[port - 1]);
        if ((port_status & 0x0005) != 0x0005)
        {
            return false;
        }

        const uint64_t buffer_phys = Memory::pmm::alloc_page_below(
            Usb::Internal::DMA_LIMIT_32);
        if (buffer_phys == 0)
        {
            return false;
        }
        auto* buffer = reinterpret_cast<uint8_t*>(
            Memory::paging::get_hhdm_offset() + buffer_phys);
        Memory::memset(buffer, 0, Memory::PAGE_SIZE);
        uint64_t queue_phys = 0;
        void* queue_memory = nullptr;
        if (!Usb::Internal::allocate_dma_page(queue_phys, queue_memory))
        {
            Memory::pmm::free_page(buffer_phys);
            return false;
        }
        auto* queue = static_cast<QueueHead*>(queue_memory);
        auto* td = reinterpret_cast<TransferDescriptor*>(
            static_cast<uint8_t*>(queue_memory) + sizeof(QueueHead));
        const uint16_t packet = max_packet_size;
        const bool toggle = controller->interrupt_toggle[port - 1][address & 0x7F]
                                                        [endpoint & 0x0F] != 0;
        const bool success = transfer_token(
            *controller, *queue, *td, queue_phys + sizeof(QueueHead),
            queue_phys, buffer_phys, address, endpoint & 0x0F, 0x69, toggle,
            packet, speed == Usb::Speed::low, 1, timeout_ms,
            actual_length);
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
        Memory::pmm::free_page(queue_phys);
        Memory::pmm::free_page(buffer_phys);
        (void)interval;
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
