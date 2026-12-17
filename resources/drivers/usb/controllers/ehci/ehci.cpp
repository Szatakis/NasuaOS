#include "ehci.hpp"

#if defined(__x86_64__)
#include "../../driver.hpp"
#include "../../functions/usb_internal.hpp"
#endif

namespace Ehci
{
#if defined(__x86_64__)
    struct Controller
    {
        Pci::DeviceInfo pci_device;
        volatile uint8_t* operational;
        uint64_t periodic_list_phys;
        uint64_t async_head_phys;
        uint8_t port_count;
        uint32_t ports[15];
        bool connected[15];
        bool notified[15];
        uint8_t interrupt_toggle[15][128][16];
        uint8_t port_phase[15];
        uint64_t phase_start[15];
    };

    struct alignas(32) TransferQueueHead
    {
        volatile uint32_t words[12];
    };

    struct alignas(32) TransferDescriptor
    {
        volatile uint32_t words[8];
    };

    static Controller controllers[Usb::Internal::MAX_CONTROLLERS] = {};
    static int controller_count = 0;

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

    static bool allocate_dma_buffer(size_t length, uint64_t& physical,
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

    static void free_dma_buffer(uint64_t physical, size_t page_count)
    {
        for (size_t page = 0; page < page_count; ++page)
        {
            Memory::pmm::free_page(physical + page * Memory::PAGE_SIZE);
        }
    }

    static void initialize_qtd(volatile uint32_t* qtd, uint64_t qtd_phys,
                               uint64_t next_phys, uint64_t alternate_phys,
                               uint64_t buffer_phys, uint16_t length,
                               uint8_t pid, bool toggle, bool interrupt_on_complete)
    {
        qtd[0] = next_phys == 0 ? 1u : static_cast<uint32_t>(next_phys);
        qtd[1] = alternate_phys == 0 ? 1u : static_cast<uint32_t>(alternate_phys);
        qtd[2] = (1u << 7) | (3u << 10) |
                 (static_cast<uint32_t>(pid & 3) << 8) |
                 (static_cast<uint32_t>(length & 0x7FFF) << 16) |
                 (static_cast<uint32_t>(toggle) << 31) |
                 (interrupt_on_complete ? 1u << 15 : 0);
        if (length != 0)
        {
            qtd[3] = static_cast<uint32_t>(buffer_phys);
            for (uint8_t page = 1; page < 5; ++page)
            {
                qtd[3 + page] = static_cast<uint32_t>(
                    (buffer_phys & ~0xFFFULL) + static_cast<uint64_t>(page) * 4096);
            }
        }
        else
        {
            for (uint8_t page = 0; page < 5; ++page)
            {
                qtd[3 + page] = 0;
            }
        }
        (void)qtd_phys;
    }

    static bool run_async(Controller& controller, volatile uint32_t* qh,
                         uint64_t qh_phys, volatile uint32_t* completion_qtd,
                         uint64_t timeout_ms, bool& safe_to_free)
    {
        safe_to_free = true;
        const uint64_t head_phys = controller.async_head_phys;
        auto* head = reinterpret_cast<volatile uint32_t*>(
            Memory::paging::get_hhdm_offset() + head_phys);
        uint32_t command = read32(controller.operational, 0x00);
        write32(controller.operational, 0x00, command & ~(1u << 5));
        if (!Usb::Internal::wait_until(
                [&controller]() {
                    return (read32(controller.operational, 0x04) & (1u << 15)) == 0;
                },
                100))
        {
            return false;
        }

        qh[0] = static_cast<uint32_t>(head_phys) | 2u;
        head[0] = static_cast<uint32_t>(qh_phys) | 2u;
        Usb::Internal::dma_write_barrier();
        command = read32(controller.operational, 0x00);
        write32(controller.operational, 0x00, command | (1u << 5));
        if (!Usb::Internal::wait_until(
                [&controller]() {
                    return (read32(controller.operational, 0x04) & (1u << 15)) != 0;
                },
                100))
        {
            write32(controller.operational, 0x00,
                    read32(controller.operational, 0x00) & ~(1u << 5));
            safe_to_free = Usb::Internal::wait_until(
                [&controller]() {
                    return (read32(controller.operational, 0x04) &
                            (1u << 15)) == 0;
                },
                100);
            if (safe_to_free)
            {
                head[0] = static_cast<uint32_t>(head_phys) | 2u;
            }
            return false;
        }

        const bool completed = Usb::Internal::wait_until(
            [completion_qtd, qh]() {
                return (completion_qtd[2] & (1u << 7)) == 0 ||
                       (qh[6] & (1u << 6)) != 0;
            },
            timeout_ms);
        Usb::Internal::dma_read_barrier();

        write32(controller.operational, 0x00,
                read32(controller.operational, 0x00) & ~(1u << 5));
        const bool stopped = Usb::Internal::wait_until(
            [&controller]() {
                return (read32(controller.operational, 0x04) & (1u << 15)) == 0;
            },
            100);
        safe_to_free = stopped;
        if (stopped)
        {
            head[0] = static_cast<uint32_t>(head_phys) | 2u;
            qh[0] = static_cast<uint32_t>(head_phys) | 2u;
            Usb::Internal::dma_write_barrier();
        }
        return completed && stopped;
    }

    static bool run_periodic(Controller& controller, volatile uint32_t* qh,
                             uint64_t qh_phys, volatile uint32_t* qtd,
                             uint64_t timeout_ms, bool& safe_to_free)
    {
        safe_to_free = false;
        auto* frame_list = reinterpret_cast<volatile uint32_t*>(
            Memory::paging::get_hhdm_offset() + controller.periodic_list_phys);
        for (uint16_t frame = 0; frame < 1024; ++frame)
        {
            frame_list[frame] = static_cast<uint32_t>(qh_phys) | 2u;
        }
        Usb::Internal::dma_write_barrier();
        uint32_t command = read32(controller.operational, 0x00);
        write32(controller.operational, 0x00, command | (1u << 4));
        const bool running = Usb::Internal::wait_until(
            [&controller]() {
                return (read32(controller.operational, 0x04) & (1u << 14)) != 0;
            },
            100);
        const bool completed = running && Usb::Internal::wait_until(
            [qh, qtd]() {
                return (qtd[2] & (1u << 7)) == 0 ||
                       (qh[6] & (1u << 6)) != 0;
            },
            timeout_ms);
        Usb::Internal::dma_read_barrier();
        write32(controller.operational, 0x00,
                read32(controller.operational, 0x00) & ~(1u << 4));
        const bool stopped = Usb::Internal::wait_until(
            [&controller]() {
                return (read32(controller.operational, 0x04) & (1u << 14)) == 0;
            },
            100);
        safe_to_free = stopped;
        if (stopped)
        {
            for (uint16_t frame = 0; frame < 1024; ++frame)
            {
                frame_list[frame] = 1;
            }
            Usb::Internal::dma_write_barrier();
        }
        return completed && stopped;
    }

    static bool claim_legacy_ownership(const Pci::DeviceInfo& device, uint32_t hcc_params)
    {
        uint8_t offset = static_cast<uint8_t>((hcc_params >> 8) & 0xFF);
        bool visited[64] = {};
        for (uint8_t count = 0; offset >= 0x40 && offset <= 0xFC && count < 64; ++count)
        {
            const uint8_t index = static_cast<uint8_t>((offset - 0x40) / 4);
            if (visited[index])
            {
                return false;
            }
            visited[index] = true;

            const uint32_t capability =
                Pci::config_read32(device.bus, device.slot, device.function, offset);
            const uint8_t next = static_cast<uint8_t>((capability >> 8) & 0xFF);
            if ((capability & 0xFF) == 1)
            {
                if (offset > 0xF8)
                {
                    return false;
                }
                const uint8_t control_offset = static_cast<uint8_t>(offset + 4);
                const uint32_t control = Pci::config_read32(
                    device.bus, device.slot, device.function, control_offset);
                Pci::config_write32(device.bus, device.slot, device.function,
                                    control_offset, control | (1u << 24));
                return Usb::Internal::wait_until(
                    [&device, control_offset]() {
                        return (Pci::config_read32(device.bus, device.slot,
                                                   device.function,
                                                   control_offset) &
                                (1u << 16)) == 0;
                    },
                    1000);
            }

            if (next == 0 || next < 0x40)
            {
                return true;
            }
            offset = next;
        }

        return offset == 0;
    }

    bool init(const Pci::DeviceInfo& device)
    {
        if (controller_count >= Usb::Internal::MAX_CONTROLLERS)
        {
            Uart::puts("[EHCI] Controller limit reached\n");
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
            Uart::puts("[EHCI] Missing or invalid MMIO BAR\n");
            return false;
        }

        Pci::enable_device(device);
        volatile uint8_t* registers =
            Usb::Internal::mmio_address(mmio_phys, 0x10000);
        if (registers == nullptr)
        {
            Uart::puts("[EHCI] Could not map MMIO registers\n");
            return false;
        }
        const uint8_t capability_length = registers[0];
        if (capability_length < 0x10 || capability_length > 0x40)
        {
            Uart::puts("[EHCI] Invalid capability-register length\n");
            return false;
        }
        const uint32_t hcs_params =
            *reinterpret_cast<volatile uint32_t*>(registers + 0x04);
        const uint32_t hcc_params =
            *reinterpret_cast<volatile uint32_t*>(registers + 0x08);
        if (hcs_params == 0xFFFFFFFF || hcc_params == 0xFFFFFFFF)
        {
            Uart::puts("[EHCI] MMIO registers are not accessible\n");
            return false;
        }

        if (!claim_legacy_ownership(device, hcc_params))
        {
            Uart::puts("[EHCI] BIOS ownership handoff timed out\n");
            return false;
        }

        volatile uint8_t* operational = registers + capability_length;
        write32(operational, 0x00, 0);
        if (!Usb::Internal::wait_until(
                [operational]() { return (read32(operational, 0x04) & (1u << 12)) != 0; },
                100))
        {
            Uart::puts("[EHCI] Controller did not halt\n");
            return false;
        }

        write32(operational, 0x00, 1u << 1);
        if (!Usb::Internal::wait_until(
                [operational]() { return (read32(operational, 0x00) & (1u << 1)) == 0; },
                100))
        {
            Uart::puts("[EHCI] Host-controller reset timed out\n");
            return false;
        }

        uint64_t periodic_phys = 0;
        void* periodic_memory = nullptr;
        uint64_t async_phys = 0;
        void* async_memory = nullptr;
        if (!Usb::Internal::allocate_dma_page(periodic_phys, periodic_memory) ||
            !Usb::Internal::allocate_dma_page(async_phys, async_memory))
        {
            if (periodic_phys != 0)
            {
                Memory::pmm::free_page(periodic_phys);
            }
            if (async_phys != 0)
            {
                Memory::pmm::free_page(async_phys);
            }
            Uart::puts("[EHCI] Could not allocate schedule structures\n");
            return false;
        }

        auto* periodic_list = static_cast<volatile uint32_t*>(periodic_memory);
        for (uint32_t i = 0; i < 1024; ++i)
        {
            periodic_list[i] = 1;
        }

        auto* async_head = static_cast<volatile uint32_t*>(async_memory);
        async_head[0] = static_cast<uint32_t>(async_phys | 0x2);
        async_head[1] = (1u << 15) | (1u << 14) | (64u << 16);
        async_head[2] = 0;
        async_head[3] = 0;
        async_head[4] = 1;
        for (uint32_t i = 5; i < 12; ++i)
        {
            async_head[i] = 0;
        }

        write32(operational, 0x10, 0);
        write32(operational, 0x14, static_cast<uint32_t>(periodic_phys));
        write32(operational, 0x18, static_cast<uint32_t>(async_phys));
        write32(operational, 0x08, (1u << 5) | (1u << 4) | 0x01u);
        write32(operational, 0x40, 1);

        Controller& controller = controllers[controller_count];
        controller.pci_device = device;
        controller.operational = operational;
        controller.periodic_list_phys = periodic_phys;
        controller.async_head_phys = async_phys;
        const uint8_t ports = static_cast<uint8_t>(hcs_params & 0x0F);
        controller.port_count = ports > 15 ? 15 : ports;
        for (uint8_t port = 0; port < controller.port_count; ++port)
        {
            const uint32_t offset = 0x44 + static_cast<uint32_t>(port) * 4;
            const uint32_t status = read32(operational, offset);
            controller.ports[port] = offset;
            controller.connected[port] = (status & 1) != 0;
            controller.notified[port] = false;
            controller.port_phase[port] = controller.connected[port] ? 1 : 0;
            controller.phase_start[port] = Timer::pit_get_ticks();
            if ((hcs_params & (1u << 4)) != 0 && (status & (1u << 12)) == 0)
            {
                write32(operational, offset,
                        (status & 0x0000F0C4) | (1u << 12));
            }
            if ((status & (1u << 1)) != 0)
            {
                write32(operational, offset, (status & 0x0000F0C4) | (1u << 1));
            }
        }

        Usb::Internal::dma_write_barrier();
        write32(operational, 0x00, (1u << 5) | (1u << 4) | 1u);
        if (!Usb::Internal::wait_until(
                [operational]() { return (read32(operational, 0x04) & (1u << 12)) == 0; },
                100))
        {
            write32(operational, 0x00, 0);
            if (Usb::Internal::wait_until(
                    [operational]() {
                        return (read32(operational, 0x04) & (1u << 12)) != 0;
                    },
                    100))
            {
                Memory::pmm::free_page(periodic_phys);
                Memory::pmm::free_page(async_phys);
            }
            Uart::puts("[EHCI] Controller failed to enter the running state\n");
            return false;
        }

        ++controller_count;
        Uart::puts("[EHCI] Controller started; ports are being monitored\n");
        return true;
    }

    void poll()
    {
        for (int i = 0; i < controller_count; ++i)
        {
            Controller& controller = controllers[i];
            for (uint8_t port = 0; port < controller.port_count; ++port)
            {
                const uint32_t status = read32(controller.operational, controller.ports[port]);
                const bool connected = (status & 1) != 0;
                if ((status & (1u << 1)) != 0)
                {
                    write32(controller.operational, controller.ports[port],
                            (status & 0x0000F0C4) | (1u << 1));
                }
                if (connected != controller.connected[port])
                {
                    if (!connected && controller.port_phase[port] == 2)
                    {
                        write32(controller.operational, controller.ports[port],
                                (status & 0x0000F0C4) & ~(1u << 8));
                    }
                    if (!connected)
                    {
                        Usb::notify_port_change(controller.pci_device,
                                                static_cast<uint8_t>(port + 1),
                                                Usb::Speed::high, false);
                        controller.notified[port] = false;
                        Memory::memset(controller.interrupt_toggle[port], 0,
                                       sizeof(controller.interrupt_toggle[port]));
                    }
                    controller.connected[port] = connected;
                    controller.port_phase[port] = connected ? 1 : 0;
                    controller.phase_start[port] = Timer::pit_get_ticks();
                    Uart::puts(connected ? "[EHCI] USB device connected\n"
                                         : "[EHCI] USB device disconnected\n");
                }

                if (!connected)
                {
                    continue;
                }

                const uint64_t now = Timer::pit_get_ticks();
                if (controller.port_phase[port] == 1 &&
                    now - controller.phase_start[port] >= 10)
                {
                    const uint32_t current =
                        read32(controller.operational, controller.ports[port]);
                    if ((current & 1) != 0)
                    {
                        write32(controller.operational, controller.ports[port],
                                ((current & 0x0000F0C4) & ~(1u << 2)) | (1u << 8));
                        controller.port_phase[port] = 2;
                        controller.phase_start[port] = now;
                    }
                }
                else if (controller.port_phase[port] == 2 &&
                         now - controller.phase_start[port] >= 5)
                {
                    const uint32_t current =
                        read32(controller.operational, controller.ports[port]);
                    write32(controller.operational, controller.ports[port],
                            (current & 0x0000F0C4) & ~(1u << 8));
                    controller.port_phase[port] = 3;
                    controller.phase_start[port] = now;
                }
                else if (controller.port_phase[port] == 3 &&
                         now - controller.phase_start[port] >= 1)
                {
                    controller.port_phase[port] = 4;
                    const uint32_t stable =
                        read32(controller.operational, controller.ports[port]);
                    if ((stable & 0x0005) == 0x0005 &&
                        (stable & (1u << 13)) == 0)
                    {
                        if (Usb::notify_port_change(controller.pci_device,
                                                    static_cast<uint8_t>(port + 1),
                                                    Usb::Speed::high, true))
                        {
                            controller.notified[port] = true;
                        }
                        else
                        {
                            controller.port_phase[port] = 5;
                            controller.phase_start[port] = now;
                        }
                    }
                    else
                    {
                        write32(controller.operational, controller.ports[port],
                                (stable & 0x0000F0C4) | (1u << 13));
                    }
                }
                else if (controller.port_phase[port] == 5 &&
                         now - controller.phase_start[port] >= 10)
                {
                    const uint32_t stable =
                        read32(controller.operational, controller.ports[port]);
                    if ((stable & 0x0005) == 0x0005 &&
                        (stable & (1u << 13)) == 0 &&
                        Usb::notify_port_change(controller.pci_device,
                                                static_cast<uint8_t>(port + 1),
                                                Usb::Speed::high, true))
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

    bool control_transfer(const Pci::DeviceInfo& device, uint8_t port,
                         uint8_t address, Usb::Speed speed,
                         uint16_t max_packet_size, const Usb::SetupPacket& setup,
                         uint8_t* data, size_t length, uint64_t timeout_ms)
    {
                Controller* controller = find_controller(device, port);
                if (controller == nullptr || speed != Usb::Speed::high ||
                    max_packet_size == 0 || max_packet_size > 64 ||
                    length > setup.length || (length != 0 && data == nullptr))
                {
                    return false;
                }
                const uint32_t port_status = read32(
                    controller->operational, controller->ports[port - 1]);
                if ((port_status & 0x0005) != 0x0005 ||
                    (port_status & (1u << 13)) != 0)
                {
                    return false;
                }

                const size_t data_packets =
                    (length + max_packet_size - 1) / max_packet_size;
                const size_t qtd_count = data_packets + 2;
                if (qtd_count > 120)
                {
                    return false;
                }

                uint64_t buffer_phys = 0;
                uint8_t* buffer = nullptr;
                size_t buffer_pages = 0;
                if (!allocate_dma_buffer(length + sizeof(setup), buffer_phys, buffer,
                                         buffer_pages))
                {
                    return false;
                }
                uint64_t descriptor_phys = 0;
                void* descriptor_memory = nullptr;
                if (!Usb::Internal::allocate_dma_page(descriptor_phys, descriptor_memory))
                {
                    free_dma_buffer(buffer_phys, buffer_pages);
                    return false;
                }

                auto* qh = reinterpret_cast<volatile uint32_t*>(descriptor_memory);
                auto* qtds = reinterpret_cast<volatile uint32_t*>(
                    static_cast<uint8_t*>(descriptor_memory) + 64);
                const uint64_t first_qtd_phys = descriptor_phys + 64;
                const uint64_t status_qtd_phys =
                    first_qtd_phys + (qtd_count - 1) * sizeof(TransferDescriptor);
                const uint64_t head_phys = controller->async_head_phys;

                Memory::memcpy(buffer, &setup, sizeof(setup));
                qh[0] = static_cast<uint32_t>(head_phys) | 2u;
                qh[1] = (address & 0x7F) | (2u << 12) | (1u << 14) |
                        (static_cast<uint32_t>(max_packet_size) << 16);
                qh[2] = 0;
                qh[3] = 0;
                qh[4] = static_cast<uint32_t>(first_qtd_phys);
                qh[5] = 1;
                qh[6] = 0;
                for (size_t i = 7; i < 12; ++i)
                {
                    qh[i] = 0;
                }

                for (size_t i = 0; i < qtd_count; ++i)
                {
                    volatile uint32_t* qtd = qtds + i * 8;
                    const uint64_t qtd_phys =
                        first_qtd_phys + i * sizeof(TransferDescriptor);
                    const uint64_t next_phys =
                        i + 1 == qtd_count ? 0 : qtd_phys + sizeof(TransferDescriptor);
                    if (i == 0)
                    {
                        initialize_qtd(qtd, qtd_phys, next_phys, 0, buffer_phys,
                                       sizeof(setup), 2, false, false);
                    }
                    else if (i <= data_packets)
                    {
                        const size_t offset = (i - 1) * max_packet_size;
                        const uint16_t packet = static_cast<uint16_t>(
                            length - offset < max_packet_size ? length - offset
                                                              : max_packet_size);
                        const bool input = (setup.request_type & 0x80) != 0;
                        if (!input)
                        {
                            Memory::memcpy(buffer + sizeof(setup) + offset,
                                           data + offset, packet);
                        }
                        initialize_qtd(qtd, qtd_phys, next_phys,
                                       input ? status_qtd_phys : 0,
                                       buffer_phys + sizeof(setup) + offset,
                                       packet, input ? 1 : 0,
                                       (i & 1) != 0, false);
                    }
                    else
                    {
                        const bool status_in =
                            length == 0 || (setup.request_type & 0x80) == 0;
                        initialize_qtd(qtd, qtd_phys, 0, 0, 0, 0,
                                       status_in ? 1 : 0, true, true);
                    }
                }
                Usb::Internal::dma_write_barrier();

                bool safe_to_free = false;
                const bool completed = run_async(
                    *controller, qh, descriptor_phys, qtds + (qtd_count - 1) * 8,
                    timeout_ms, safe_to_free);
                Usb::Internal::dma_read_barrier();

                bool success = completed &&
                               ((qtds[(qtd_count - 1) * 8 + 2] & 0x7Fu) == 0);
                size_t actual = 0;
                if (success)
                {
                    for (size_t i = 1; i <= data_packets; ++i)
                    {
                        const uint32_t token = qtds[i * 8 + 2];
                        if ((token & 0x7Fu) != 0)
                        {
                            success = false;
                            break;
                        }
                        const size_t offset = (i - 1) * max_packet_size;
                        const size_t requested =
                            length - offset < max_packet_size ? length - offset
                                                              : max_packet_size;
                        const size_t remaining = (token >> 16) & 0x7FFF;
                        if (remaining > requested)
                        {
                            success = false;
                            break;
                        }
                        actual += requested - remaining;
                    }
                }
                if (success && (setup.request_type & 0x80) != 0 && actual != 0)
                {
                    Memory::memcpy(data, buffer + sizeof(setup), actual);
                }
                if (safe_to_free)
                {
                    Memory::pmm::free_page(descriptor_phys);
                    free_dma_buffer(buffer_phys, buffer_pages);
                }
                return success;
    }

    bool interrupt_in(const Pci::DeviceInfo& device, uint8_t port,
                      uint8_t address, Usb::Speed speed, uint8_t endpoint,
                      uint16_t max_packet_size, uint8_t interval,
                      uint8_t* data, size_t capacity, size_t& actual_length,
                      uint64_t timeout_ms)
    {
                actual_length = 0;
                Controller* controller = find_controller(device, port);
                if (controller == nullptr || speed != Usb::Speed::high ||
                    (endpoint & 0x80) == 0 || max_packet_size == 0 ||
                    max_packet_size > 1024 || capacity < max_packet_size || data == nullptr)
                {
                    return false;
                }
                const uint32_t port_status = read32(
                    controller->operational, controller->ports[port - 1]);
                if ((port_status & 0x0005) != 0x0005 ||
                    (port_status & (1u << 13)) != 0)
                {
                    return false;
                }

                uint64_t buffer_phys = 0;
                uint8_t* buffer = nullptr;
                size_t buffer_pages = 0;
                if (!allocate_dma_buffer(max_packet_size, buffer_phys, buffer,
                                         buffer_pages))
                {
                    return false;
                }
                uint64_t descriptor_phys = 0;
                void* descriptor_memory = nullptr;
                if (!Usb::Internal::allocate_dma_page(descriptor_phys, descriptor_memory))
                {
                    free_dma_buffer(buffer_phys, buffer_pages);
                    return false;
                }

                auto* qh = reinterpret_cast<volatile uint32_t*>(descriptor_memory);
                auto* qtd = reinterpret_cast<volatile uint32_t*>(
                    static_cast<uint8_t*>(descriptor_memory) + 64);
                const uint64_t qtd_phys = descriptor_phys + 64;
                const bool toggle =
                    controller->interrupt_toggle[port - 1][address & 0x7F]
                                                [endpoint & 0x0F] != 0;

                qh[0] = 1;
                qh[1] = (address & 0x7F) |
                        (static_cast<uint32_t>(endpoint & 0x0F) << 8) |
                        (2u << 12) | (1u << 14) |
                        (static_cast<uint32_t>(max_packet_size) << 16);
                qh[2] = 1u | (1u << 30);
                qh[3] = 0;
                qh[4] = static_cast<uint32_t>(qtd_phys);
                qh[5] = 1;
                qh[6] = 0;
                for (size_t i = 7; i < 12; ++i)
                {
                    qh[i] = 0;
                }
                initialize_qtd(qtd, qtd_phys, 0, 0, buffer_phys,
                               max_packet_size, 1, toggle, true);
                Usb::Internal::dma_write_barrier();

                bool safe_to_free = false;
                const bool completed = run_periodic(*controller, qh, descriptor_phys,
                                                    qtd, timeout_ms, safe_to_free);
                Usb::Internal::dma_read_barrier();
                const uint32_t token = qtd[2];
                const size_t remaining = (token >> 16) & 0x7FFF;
                const bool success = completed && (token & 0x7Fu) == 0 &&
                                     remaining <= max_packet_size;
                if (success)
                {
                    actual_length = max_packet_size - remaining;
                    if (actual_length <= capacity)
                    {
                        Memory::memcpy(data, buffer, actual_length);
                        controller->interrupt_toggle[port - 1][address & 0x7F]
                                                    [endpoint & 0x0F] = toggle ? 0 : 1;
                    }
                    else
                    {
                        actual_length = 0;
                    }
                }
                if (safe_to_free)
                {
                    Memory::pmm::free_page(descriptor_phys);
                    free_dma_buffer(buffer_phys, buffer_pages);
                }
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
