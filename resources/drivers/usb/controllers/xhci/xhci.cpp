#include "xhci.hpp"

#if defined(__x86_64__)
#include "../../driver.hpp"
#include "../../functions/usb_internal.hpp"

namespace Xhci
{
    struct Trb
    {
        uint32_t parameter_low;
        uint32_t parameter_high;
        uint32_t status;
        uint32_t control;
    };

    struct ErstEntry
    {
        uint64_t ring_address;
        uint32_t ring_size;
        uint32_t reserved;
    };

    struct Device
    {
        uint64_t input_context_phys;
        uint64_t output_context_phys;
        uint64_t ep0_ring_phys;
        uint64_t data_phys;
        volatile uint8_t* input_context;
        volatile uint8_t* output_context;
        volatile Trb* ep0_ring;
        volatile uint8_t* data;
        uint16_t ep0_packet_size;
        uint16_t interrupt_packet_size[32];
        uint8_t slot_id;
        uint8_t address;
        uint8_t speed;
        uint16_t ep0_index;
        uint8_t ep0_cycle;
        uint16_t interrupt_index[32];
        uint8_t interrupt_cycle[32];
        uint64_t interrupt_ring_phys[32];
        volatile Trb* interrupt_ring[32];
        bool addressed;
        bool active;
    };

    struct Controller
    {
        Pci::DeviceInfo pci_device;
        volatile uint8_t* operational;
        volatile uint8_t* runtime;
        volatile uint8_t* doorbells;
        volatile Trb* command_ring;
        volatile Trb* event_ring;
        volatile ErstEntry* erst;
        uint64_t dcbaa_phys;
        uint64_t command_ring_phys;
        uint64_t event_ring_phys;
        uint64_t erst_phys;
        uint64_t scratchpad_array_phys;
        uint64_t scratchpads[1023];
        uint16_t scratchpad_count;
        uint16_t event_index;
        uint8_t event_cycle;
        uint8_t port_count;
        bool port_power_control;
        bool connected[256];
        uint8_t port_phase[256];
        uint64_t phase_start[256];
        Device devices[256];
        uint16_t command_index;
        uint8_t command_cycle;
        uint16_t context_size;
    };

    static Controller controllers[Usb::Internal::MAX_CONTROLLERS] = {};
    static int controller_count = 0;

    static constexpr uint32_t TRB_TYPE_SHIFT = 10;
    static constexpr uint32_t TRB_CYCLE = 1u;
    static constexpr uint32_t TRB_TOGGLE_CYCLE = 1u << 1;
    static constexpr uint32_t TRB_CHAIN = 1u << 4;
    static constexpr uint32_t TRB_IOC = 1u << 5;
    static constexpr uint32_t TRB_IDT = 1u << 6;

    static uint64_t ticks_now()
    {
        return Timer::pit_get_ticks();
    }
    static inline uint32_t read32(volatile uint8_t* base, uint32_t offset)
    {
        return *reinterpret_cast<volatile uint32_t*>(base + offset);
    }

    static inline uint64_t read64(volatile uint8_t* base, uint32_t offset)
    {
        return *reinterpret_cast<volatile uint64_t*>(base + offset);
    }

    static inline void write32(volatile uint8_t* base, uint32_t offset, uint32_t value)
    {
        *reinterpret_cast<volatile uint32_t*>(base + offset) = value;
    }

    static inline void write64(volatile uint8_t* base, uint32_t offset, uint64_t value)
    {
        *reinterpret_cast<volatile uint64_t*>(base + offset) = value;
    }

    static Controller* find_controller(const Pci::DeviceInfo& device)
    {
        for (int i = 0; i < controller_count; ++i)
        {
            const Pci::DeviceInfo& candidate = controllers[i].pci_device;
            if (candidate.bus == device.bus && candidate.slot == device.slot &&
                candidate.function == device.function)
            {
                return &controllers[i];
            }
        }
        return nullptr;
    }

    static void acknowledge_port_changes(Controller& controller, uint8_t port)
    {
        if (port == 0 || port > controller.port_count)
        {
            return;
        }
        const uint32_t offset = 0x400 + (static_cast<uint32_t>(port) - 1) * 0x10;
        const uint32_t status = read32(controller.operational, offset);
        const uint32_t changes = status & 0x00FE0000;
        if (changes != 0)
        {
            write32(controller.operational, offset,
                    changes | (status & ((1u << 1) | (1u << 4) |
                                         (1u << 9) | (7u << 25) | (1u << 31))));
        }
    }

    static uint8_t xhci_speed(Usb::Speed speed)
    {
        switch (speed)
        {
            case Usb::Speed::full: return 1;
            case Usb::Speed::low: return 2;
            case Usb::Speed::high: return 3;
            case Usb::Speed::super: return 4;
            default: return 0;
        }
    }

    static bool next_event(Controller& controller, Trb& event)
    {
        volatile Trb* current = &controller.event_ring[controller.event_index];
        if ((current->control & TRB_CYCLE) != controller.event_cycle)
        {
            return false;
        }
        Usb::Internal::dma_read_barrier();
        event.parameter_low = current->parameter_low;
        event.parameter_high = current->parameter_high;
        event.status = current->status;
        event.control = current->control;

        const uint32_t type = (event.control >> TRB_TYPE_SHIFT) & 0x3F;
        if (type == 34)
        {
            const uint8_t port = static_cast<uint8_t>(event.parameter_low >> 24);
            acknowledge_port_changes(controller, port);
        }

        ++controller.event_index;
        if (controller.event_index == 256)
        {
            controller.event_index = 0;
            controller.event_cycle ^= 1;
        }
        const uint64_t dequeue = controller.event_ring_phys +
                                 static_cast<uint64_t>(controller.event_index) * sizeof(Trb);
        write64(controller.runtime + 0x20, 0x18, dequeue | (1u << 3));
        return true;
    }

    static bool wait_for_completion(Controller& controller, uint32_t expected_type,
                                    uint64_t trb_phys, uint64_t timeout_ms, Trb& completion)
    {
        const uint64_t start = ticks_now();
        uint64_t timeout_ticks = (timeout_ms + 9) / 10;
        if (timeout_ticks == 0)
        {
            timeout_ticks = 1;
        }
        uint32_t fallback = 10000000;
        while (ticks_now() - start < timeout_ticks && fallback-- != 0)
        {
            Trb event = {};
            if (next_event(controller, event))
            {
                const uint32_t type = (event.control >> TRB_TYPE_SHIFT) & 0x3F;
                const uint64_t pointer = static_cast<uint64_t>(event.parameter_low) |
                                         (static_cast<uint64_t>(event.parameter_high) << 32);
                if (type == expected_type && pointer == trb_phys)
                {
                    completion = event;
                    return true;
                }
                continue;
            }
#if defined(__x86_64__) || defined(__i386__)
            asm volatile("pause");
#elif defined(__aarch64__)
            asm volatile("yield");
#else
            asm volatile("nop");
#endif
        }
        return false;
    }

    static bool wait_for_transfer_completion(Controller& controller, uint64_t ring_phys,
                                             uint16_t first_index, uint8_t count,
                                             uint64_t timeout_ms, Trb& completion)
    {
        const uint64_t start = ticks_now();
        uint64_t timeout_ticks = (timeout_ms + 9) / 10;
        if (timeout_ticks == 0)
        {
            timeout_ticks = 1;
        }
        uint32_t fallback = 10000000;
        while (ticks_now() - start < timeout_ticks && fallback-- != 0)
        {
            Trb event = {};
            if (next_event(controller, event))
            {
                const uint32_t type = (event.control >> TRB_TYPE_SHIFT) & 0x3F;
                const uint64_t pointer = static_cast<uint64_t>(event.parameter_low) |
                                         (static_cast<uint64_t>(event.parameter_high) << 32);
                if (type == 32)
                {
                    for (uint8_t item = 0; item < count; ++item)
                    {
                        uint16_t index = static_cast<uint16_t>(first_index + item);
                        if (index >= 255)
                        {
                            index = static_cast<uint16_t>(index - 255);
                        }
                        if (pointer == ring_phys + static_cast<uint64_t>(index) * sizeof(Trb))
                        {
                            completion = event;
                            return true;
                        }
                    }
                }
                continue;
            }
#if defined(__x86_64__) || defined(__i386__)
            asm volatile("pause");
#elif defined(__aarch64__)
            asm volatile("yield");
#else
            asm volatile("nop");
#endif
        }
        return false;
    }

    static bool submit_command(Controller& controller, uint32_t parameter_low,
                               uint32_t parameter_high, uint32_t status,
                               uint32_t control, uint64_t timeout_ms, Trb& completion)
    {
        const uint16_t index = controller.command_index;
        const uint8_t cycle = controller.command_cycle;
        volatile Trb* trb = &controller.command_ring[index];
        trb->parameter_low = parameter_low;
        trb->parameter_high = parameter_high;
        trb->status = status;
        trb->control = (control & ~TRB_CYCLE) | cycle;
        Usb::Internal::dma_write_barrier();
        const uint64_t trb_phys = controller.command_ring_phys +
                                  static_cast<uint64_t>(index) * sizeof(Trb);

        ++controller.command_index;
        if (controller.command_index == 255)
        {
            volatile Trb* link = &controller.command_ring[255];
            link->parameter_low = static_cast<uint32_t>(controller.command_ring_phys);
            link->parameter_high = static_cast<uint32_t>(controller.command_ring_phys >> 32);
            link->status = 0;
            link->control = (6u << TRB_TYPE_SHIFT) | TRB_TOGGLE_CYCLE | cycle;
            Usb::Internal::dma_write_barrier();
            controller.command_index = 0;
            controller.command_cycle ^= 1;
        }
        write32(controller.doorbells, 0, 0);
        if (!wait_for_completion(controller, 33, trb_phys, timeout_ms, completion))
        {
            return false;
        }
        return (completion.status >> 24) == 1;
    }

    static volatile uint32_t* input_context_dword(Controller& controller, Device& device,
                                                  uint8_t context_index, uint8_t dword)
    {
        return reinterpret_cast<volatile uint32_t*>(
            device.input_context + controller.context_size * context_index + dword * 4);
    }

    static void copy_context(volatile uint8_t* destination, volatile uint8_t* source,
                             uint16_t size)
    {
        for (uint16_t i = 0; i < size; ++i)
        {
            destination[i] = source[i];
        }
    }

    static bool allocate_device_page(uint64_t& physical, volatile uint8_t*& memory)
    {
        void* address = nullptr;
        if (!Usb::Internal::allocate_dma_page(physical, address))
        {
            return false;
        }
        memory = static_cast<volatile uint8_t*>(address);
        return true;
    }

    static void release_device(Controller& controller, uint8_t port,
                               uint64_t timeout_ms);

    static bool allocate_slot(Controller& controller, uint8_t port, uint8_t speed,
                             uint16_t packet_size, Device*& result, uint64_t timeout_ms)
    {
        if (port == 0 || port > controller.port_count || packet_size == 0 ||
            packet_size > 1024)
        {
            return false;
        }
        Trb completion = {};
        if (!submit_command(controller, 0, 0, 0,
                            (9u << TRB_TYPE_SHIFT), timeout_ms, completion))
        {
            return false;
        }
        const uint8_t slot_id = static_cast<uint8_t>(completion.control >> 24);
        if (slot_id == 0)
        {
            return false;
        }

        Device& device = controller.devices[port];
        if (device.active)
        {
            result = &device;
            return device.slot_id == slot_id;
        }
        device = {};
        device.slot_id = slot_id;
        device.speed = speed;
        device.ep0_packet_size = packet_size;
        if (!allocate_device_page(device.input_context_phys, device.input_context) ||
            !allocate_device_page(device.output_context_phys, device.output_context) ||
            !allocate_device_page(device.data_phys, device.data))
        {
            if (device.input_context_phys != 0) Memory::pmm::free_page(device.input_context_phys);
            if (device.output_context_phys != 0) Memory::pmm::free_page(device.output_context_phys);
            if (device.ep0_ring_phys != 0) Memory::pmm::free_page(device.ep0_ring_phys);
            if (device.data_phys != 0) Memory::pmm::free_page(device.data_phys);
            device = {};
            Trb ignored = {};
            submit_command(controller, 0, 0, 0,
                           (10u << TRB_TYPE_SHIFT) | (static_cast<uint32_t>(slot_id) << 24),
                           timeout_ms, ignored);
            return false;
        }
        volatile uint8_t* ep0_memory = nullptr;
        if (!allocate_device_page(device.ep0_ring_phys, ep0_memory))
        {
            Memory::pmm::free_page(device.input_context_phys);
            Memory::pmm::free_page(device.output_context_phys);
            Memory::pmm::free_page(device.data_phys);
            device = {};
            Trb ignored = {};
            submit_command(controller, 0, 0, 0,
                           (10u << TRB_TYPE_SHIFT) | (static_cast<uint32_t>(slot_id) << 24),
                           timeout_ms, ignored);
            return false;
        }
        device.ep0_ring = reinterpret_cast<volatile Trb*>(ep0_memory);
        device.ep0_ring[255].parameter_low = static_cast<uint32_t>(device.ep0_ring_phys);
        device.ep0_ring[255].parameter_high =
            static_cast<uint32_t>(device.ep0_ring_phys >> 32);
        device.ep0_ring[255].status = 0;
        device.ep0_ring[255].control =
            (6u << TRB_TYPE_SHIFT) | TRB_TOGGLE_CYCLE | TRB_CYCLE;
        device.ep0_cycle = 1;
        device.ep0_index = 0;
        device.active = true;

        reinterpret_cast<volatile uint64_t*>(
            Memory::paging::get_hhdm_offset() + controller.dcbaa_phys)[slot_id] =
                device.output_context_phys;

        volatile uint32_t* control = reinterpret_cast<volatile uint32_t*>(device.input_context);
        control[1] = 3u;
        volatile uint32_t* slot = input_context_dword(controller, device, 1, 0);
        slot[0] = (static_cast<uint32_t>(speed) << 20) | (1u << 27);
        slot[1] = static_cast<uint32_t>(port) << 16;
        volatile uint32_t* ep0 = input_context_dword(controller, device, 2, 0);
        ep0[1] = (3u << 1) | (4u << 3) |
                 (static_cast<uint32_t>(packet_size) << 16);
        const uint64_t dequeue = device.ep0_ring_phys | 1;
        ep0[2] = static_cast<uint32_t>(dequeue);
        ep0[3] = static_cast<uint32_t>(dequeue >> 32);
        ep0[4] = 8;
        Usb::Internal::dma_write_barrier();
        const uint32_t command_control = (11u << TRB_TYPE_SHIFT) |
                                        (static_cast<uint32_t>(slot_id) << 24) |
                                        (1u << 9);
        if (!submit_command(controller,
                            static_cast<uint32_t>(device.input_context_phys),
                            static_cast<uint32_t>(device.input_context_phys >> 32),
                            0, command_control, timeout_ms, completion))
        {
            release_device(controller, port, timeout_ms);
            return false;
        }
        result = &device;
        return true;
    }

    static bool evaluate_ep0(Controller& controller, Device& device, uint16_t packet_size,
                             uint64_t timeout_ms)
    {
        if (device.ep0_packet_size == packet_size)
        {
            return true;
        }
        if (packet_size == 0 || packet_size > 1024)
        {
            return false;
        }
        Memory::memset(const_cast<uint8_t*>(
                           reinterpret_cast<volatile uint8_t*>(device.input_context)),
                       0, Memory::PAGE_SIZE);
        copy_context(device.input_context + controller.context_size,
                     device.output_context, controller.context_size);
        copy_context(device.input_context + controller.context_size * 2,
                     device.output_context + controller.context_size,
                     controller.context_size);
        reinterpret_cast<volatile uint32_t*>(device.input_context)[1] = 1u << 1;
        input_context_dword(controller, device, 2, 1)[0] =
            (input_context_dword(controller, device, 2, 1)[0] & 0x0000FFFFu) |
            (static_cast<uint32_t>(packet_size) << 16);
        Usb::Internal::dma_write_barrier();
        Trb completion = {};
        const uint32_t command_control = (13u << TRB_TYPE_SHIFT) |
                                        (static_cast<uint32_t>(device.slot_id) << 24);
        if (!submit_command(controller,
                            static_cast<uint32_t>(device.input_context_phys),
                            static_cast<uint32_t>(device.input_context_phys >> 32),
                            0, command_control, timeout_ms, completion))
        {
            return false;
        }
        device.ep0_packet_size = packet_size;
        return true;
    }

    static bool set_device_address(Controller& controller, Device& device, uint8_t address,
                                   uint64_t timeout_ms)
    {
        if (address == 0 || address > 127)
        {
            return false;
        }
        Memory::memset(const_cast<uint8_t*>(
                           reinterpret_cast<volatile uint8_t*>(device.input_context)),
                       0, Memory::PAGE_SIZE);
        copy_context(device.input_context + controller.context_size,
                     device.output_context, controller.context_size);
        copy_context(device.input_context + controller.context_size * 2,
                     device.output_context + controller.context_size,
                     controller.context_size);
        reinterpret_cast<volatile uint32_t*>(device.input_context)[1] = 3u;
        Usb::Internal::dma_write_barrier();
        Trb completion = {};
        const uint32_t command_control = (11u << TRB_TYPE_SHIFT) |
                                        (static_cast<uint32_t>(device.slot_id) << 24);
        if (!submit_command(controller,
                            static_cast<uint32_t>(device.input_context_phys),
                            static_cast<uint32_t>(device.input_context_phys >> 32),
                            0, command_control, timeout_ms, completion))
        {
            return false;
        }
        device.address = address;
        device.addressed = true;
        return true;
    }

    static bool submit_transfer(Controller& controller, Device& device,
                                volatile Trb* ring, uint64_t ring_phys,
                                uint16_t& index, uint8_t& cycle,
                                const Trb* trbs, uint8_t count, uint8_t endpoint_id,
                                uint64_t timeout_ms, Trb& completion,
                                uint64_t& completion_trb_phys)
    {
        if (count == 0 || count >= 255)
        {
            return false;
        }
        const uint16_t first_index = index;
        uint16_t last = index;
        for (uint8_t item = 0; item < count; ++item)
        {
            const uint16_t target = index;
            last = target;
            ring[target].parameter_low = trbs[item].parameter_low;
            ring[target].parameter_high = trbs[item].parameter_high;
            ring[target].status = trbs[item].status;
            ring[target].control = (trbs[item].control & ~TRB_CYCLE) | cycle;
            ++index;
            if (index == 255)
            {
                volatile Trb* link = &ring[255];
                link->parameter_low = static_cast<uint32_t>(ring_phys);
                link->parameter_high = static_cast<uint32_t>(ring_phys >> 32);
                link->status = 0;
                link->control = (6u << TRB_TYPE_SHIFT) |
                                TRB_TOGGLE_CYCLE |
                                (trbs[item].control & TRB_CHAIN) | cycle;
                Usb::Internal::dma_write_barrier();
                index = 0;
                cycle ^= 1;
            }
        }
        Usb::Internal::dma_write_barrier();
        completion_trb_phys = ring_phys +
                              static_cast<uint64_t>(last) * sizeof(Trb);
        write32(controller.doorbells,
                static_cast<uint32_t>(device.slot_id) * 4,
                endpoint_id);
        if (!wait_for_transfer_completion(controller, ring_phys, first_index, count,
                                           timeout_ms, completion))
        {
            return false;
        }
        return (completion.status >> 24) == 1 ||
               (completion.status >> 24) == 13;
    }

    static bool configure_interrupt_endpoint(Controller& controller, Device& device,
                                             uint8_t endpoint, uint16_t packet_size,
                                             uint8_t interval, uint64_t timeout_ms)
    {
        if ((endpoint & 0x80) == 0 || (endpoint & 0x0F) == 0 ||
            (endpoint & 0x70) != 0 || packet_size == 0 || packet_size > 1024)
        {
            return false;
        }
        const uint8_t endpoint_id =
            static_cast<uint8_t>((endpoint & 0x0F) * 2 + 1);
        if (device.interrupt_ring[endpoint_id] != nullptr)
        {
            return device.interrupt_packet_size[endpoint_id] == packet_size;
        }
        volatile uint8_t* interrupt_memory = nullptr;
        if (!allocate_device_page(device.interrupt_ring_phys[endpoint_id],
                                  interrupt_memory))
        {
            return false;
        }
        device.interrupt_ring[endpoint_id] =
            reinterpret_cast<volatile Trb*>(interrupt_memory);
        device.interrupt_ring[endpoint_id][255].parameter_low =
            static_cast<uint32_t>(device.interrupt_ring_phys[endpoint_id]);
        device.interrupt_ring[endpoint_id][255].parameter_high =
            static_cast<uint32_t>(device.interrupt_ring_phys[endpoint_id] >> 32);
        device.interrupt_ring[endpoint_id][255].status = 0;
        device.interrupt_ring[endpoint_id][255].control =
            (6u << TRB_TYPE_SHIFT) | TRB_TOGGLE_CYCLE | TRB_CYCLE;
        device.interrupt_index[endpoint_id] = 0;
        device.interrupt_cycle[endpoint_id] = 1;
        Memory::memset(const_cast<uint8_t*>(
                           reinterpret_cast<volatile uint8_t*>(device.input_context)),
                       0, Memory::PAGE_SIZE);
        copy_context(device.input_context + controller.context_size,
                     device.output_context, controller.context_size);
        copy_context(device.input_context + controller.context_size * 2,
                     device.output_context + controller.context_size,
                     controller.context_size);
        reinterpret_cast<volatile uint32_t*>(device.input_context)[1] =
            (1u << 0) | (1u << endpoint_id);

        volatile uint32_t* slot = input_context_dword(controller, device, 1, 0);
        const uint8_t context_entries = static_cast<uint8_t>(
            (slot[0] >> 27) & 0x1F);
        if (context_entries < endpoint_id)
        {
            slot[0] = (slot[0] & ~(0x1Fu << 27)) |
                      (static_cast<uint32_t>(endpoint_id) << 27);
        }

        const uint8_t context_index = endpoint_id + 1;
        volatile uint32_t* ep = input_context_dword(controller, device, context_index, 0);
        uint8_t interval_value = 0;
        if (interval > 0)
        {
            if (device.speed >= 3)
            {
                interval_value = static_cast<uint8_t>(interval - 1);
            }
            else
            {
                uint16_t microframes = static_cast<uint16_t>(interval) * 8;
                uint16_t normalized = 1;
                while (normalized < microframes && interval_value < 15)
                {
                    normalized <<= 1;
                    ++interval_value;
                }
            }
        }
        if (interval_value > 15)
        {
            interval_value = 15;
        }
        ep[0] = static_cast<uint32_t>(interval_value) << 16;
        ep[1] = (3u << 1) | (7u << 3) |
                (static_cast<uint32_t>(packet_size) << 16);
        const uint64_t dequeue = device.interrupt_ring_phys[endpoint_id] | 1;
        ep[2] = static_cast<uint32_t>(dequeue);
        ep[3] = static_cast<uint32_t>(dequeue >> 32);
        ep[4] = packet_size;
        Usb::Internal::dma_write_barrier();
        Trb completion = {};
        const uint32_t command_control = (12u << TRB_TYPE_SHIFT) |
                                        (static_cast<uint32_t>(device.slot_id) << 24);
        if (!submit_command(controller,
                            static_cast<uint32_t>(device.input_context_phys),
                            static_cast<uint32_t>(device.input_context_phys >> 32),
                            0, command_control, timeout_ms, completion))
        {
            Memory::pmm::free_page(device.interrupt_ring_phys[endpoint_id]);
            device.interrupt_ring_phys[endpoint_id] = 0;
            device.interrupt_ring[endpoint_id] = nullptr;
            return false;
        }
        device.interrupt_packet_size[endpoint_id] = packet_size;
        return true;
    }

    static Usb::Speed usb_speed(uint8_t speed_id)
    {
        switch (speed_id)
        {
            case 1: return Usb::Speed::full;
            case 2: return Usb::Speed::low;
            case 3: return Usb::Speed::high;
            case 4: return Usb::Speed::super;
            default: return Usb::Speed::full;
        }
    }

    static void release_device(Controller& controller, uint8_t port,
                               uint64_t timeout_ms)
    {
        Device& device = controller.devices[port];
        if (!device.active)
        {
            return;
        }
        Trb completion = {};
        if (!submit_command(controller, 0, 0, 0,
                            (10u << TRB_TYPE_SHIFT) |
                                (static_cast<uint32_t>(device.slot_id) << 24),
                            timeout_ms, completion))
        {
            return;
        }
        reinterpret_cast<volatile uint64_t*>(
            Memory::paging::get_hhdm_offset() + controller.dcbaa_phys)[device.slot_id] = 0;
        if (device.input_context_phys != 0) Memory::pmm::free_page(device.input_context_phys);
        if (device.output_context_phys != 0) Memory::pmm::free_page(device.output_context_phys);
        if (device.ep0_ring_phys != 0) Memory::pmm::free_page(device.ep0_ring_phys);
        for (uint8_t endpoint_id = 0; endpoint_id < 32; ++endpoint_id)
        {
            if (device.interrupt_ring_phys[endpoint_id] != 0)
            {
                Memory::pmm::free_page(device.interrupt_ring_phys[endpoint_id]);
            }
        }
        if (device.data_phys != 0) Memory::pmm::free_page(device.data_phys);
        device = {};
    }

    bool control_transfer(const Pci::DeviceInfo& pci_device, uint8_t port,
                          uint8_t address, Usb::Speed speed,
                          uint16_t max_packet_size, const Usb::SetupPacket& setup,
                          uint8_t* data, size_t length, uint64_t timeout_ms)
    {
        Controller* controller = find_controller(pci_device);
        if (controller == nullptr || port == 0 || port > controller->port_count ||
            max_packet_size == 0 || setup.length > length ||
            setup.length > Memory::PAGE_SIZE || (setup.length != 0 && data == nullptr))
        {
            return false;
        }

        uint8_t speed_id = xhci_speed(speed);
        if (speed_id == 0 || speed_id > 4)
        {
            return false;
        }
        Device* device = &controller->devices[port];
        if (!device->active)
        {
            if (address != 0 ||
                !allocate_slot(*controller, port, speed_id, max_packet_size,
                               device, timeout_ms))
            {
                return false;
            }
        }
        if (!device->active || device->speed != speed_id)
        {
            return false;
        }
        if (address != 0 && (!device->addressed || device->address != address))
        {
            return false;
        }
        if (!evaluate_ep0(*controller, *device, max_packet_size, timeout_ms))
        {
            return false;
        }

        const bool set_address = setup.request == 5 && setup.request_type == 0 &&
                                 setup.length == 0 && address == 0;
        if (set_address)
        {
            if (setup.value == 0 || setup.value > 127)
            {
                return false;
            }
            return set_device_address(*controller, *device,
                                      static_cast<uint8_t>(setup.value), timeout_ms);
        }
        if (setup.request == 5 && setup.request_type == 0)
        {
            return false;
        }

        const uint16_t transfer_length = setup.length;
        if (transfer_length != 0)
        {
            if ((setup.request_type & 0x80) != 0)
            {
                for (uint16_t i = 0; i < transfer_length; ++i)
                {
                    device->data[i] = 0;
                }
            }
            else
            {
                for (uint16_t i = 0; i < transfer_length; ++i)
                {
                    device->data[i] = data[i];
                }
            }
        }

        const uint32_t setup_trt = transfer_length == 0 ? 0u
            : ((setup.request_type & 0x80) != 0 ? 3u : 2u);
        const uint64_t setup_bits =
            static_cast<uint64_t>(setup.request_type) |
            (static_cast<uint64_t>(setup.request) << 8) |
            (static_cast<uint64_t>(setup.value) << 16) |
            (static_cast<uint64_t>(setup.index) << 32) |
            (static_cast<uint64_t>(transfer_length) << 48);
        Trb trbs[3] = {};
        trbs[0].parameter_low = static_cast<uint32_t>(setup_bits);
        trbs[0].parameter_high = static_cast<uint32_t>(setup_bits >> 32);
        trbs[0].status = 8;
        trbs[0].control = (2u << TRB_TYPE_SHIFT) | TRB_CHAIN | TRB_IDT |
                          (setup_trt << 16);
        uint8_t count = 1;
        if (transfer_length != 0)
        {
            trbs[count].parameter_low = static_cast<uint32_t>(device->data_phys);
            trbs[count].parameter_high = static_cast<uint32_t>(device->data_phys >> 32);
            trbs[count].status = transfer_length;
            trbs[count].control = (3u << TRB_TYPE_SHIFT) | TRB_CHAIN |
                                  ((setup.request_type & 0x80) ? (1u << 16) : 0u);
            ++count;
        }
        trbs[count].status = 0;
        trbs[count].control = (4u << TRB_TYPE_SHIFT) | TRB_IOC |
                              ((transfer_length == 0 ||
                                (setup.request_type & 0x80) == 0) ? (1u << 16) : 0u);
        ++count;
        Usb::Internal::dma_write_barrier();

        Trb completion = {};
        uint64_t completion_phys = 0;
        if (!submit_transfer(*controller, *device, device->ep0_ring,
                             device->ep0_ring_phys, device->ep0_index,
                             device->ep0_cycle, trbs, count, 1,
                             timeout_ms, completion, completion_phys))
        {
            return false;
        }
        const uint32_t completion_code = completion.status >> 24;
        const uint32_t residual = completion.status & 0x00FFFFFFu;
        const uint32_t actual = residual <= transfer_length
                                    ? transfer_length - residual
                                    : 0;
        if (completion_code == 13 && transfer_length == 0)
        {
            return false;
        }
        if (transfer_length != 0 && (setup.request_type & 0x80) != 0)
        {
            for (uint32_t i = 0; i < actual; ++i)
            {
                data[i] = device->data[i];
            }
        }
        return true;
    }

    bool interrupt_in(const Pci::DeviceInfo& pci_device, uint8_t port,
                      uint8_t address, Usb::Speed speed, uint8_t endpoint,
                      uint16_t max_packet_size, uint8_t interval,
                      uint8_t* data, size_t capacity, size_t& actual_length,
                      uint64_t timeout_ms)
    {
        actual_length = 0;
        Controller* controller = find_controller(pci_device);
        if (controller == nullptr || port == 0 || port > controller->port_count ||
            data == nullptr || capacity == 0 || capacity > Memory::PAGE_SIZE ||
            max_packet_size == 0 || max_packet_size > capacity)
        {
            return false;
        }
        Device& device = controller->devices[port];
        if (!device.active || !device.addressed || device.address != address ||
            device.speed != xhci_speed(speed))
        {
            Uart::puts("[XHCI] Interrupt device state mismatch\n");
            return false;
        }
        if (!configure_interrupt_endpoint(*controller, device, endpoint,
                                          max_packet_size, interval, timeout_ms))
        {
            Uart::puts("[XHCI] Interrupt endpoint configuration failed\n");
            return false;
        }

        for (size_t i = 0; i < capacity; ++i)
        {
            device.data[i] = 0;
        }
        Trb normal = {};
        normal.parameter_low = static_cast<uint32_t>(device.data_phys);
        normal.parameter_high = static_cast<uint32_t>(device.data_phys >> 32);
        normal.status = static_cast<uint32_t>(max_packet_size);
        normal.control = (1u << TRB_TYPE_SHIFT) | TRB_IOC;
        Trb completion = {};
        uint64_t completion_phys = 0;
        const uint8_t endpoint_id =
            static_cast<uint8_t>((endpoint & 0x0F) * 2 + 1);
        if (!submit_transfer(*controller, device, device.interrupt_ring[endpoint_id],
                             device.interrupt_ring_phys[endpoint_id],
                             device.interrupt_index[endpoint_id],
                             device.interrupt_cycle[endpoint_id], &normal, 1, endpoint_id,
                             timeout_ms, completion, completion_phys))
        {
            Uart::puts("[XHCI] Interrupt transfer timed out or failed\n");
            return false;
        }
        const uint32_t residual = completion.status & 0x00FFFFFFu;
        if (residual > max_packet_size)
        {
            return false;
        }
        actual_length = max_packet_size - residual;
        for (size_t i = 0; i < actual_length; ++i)
        {
            data[i] = device.data[i];
        }
        return true;
    }

    static bool claim_legacy_ownership(volatile uint8_t* registers, uint32_t hcc_params)
    {
        uint32_t offset = ((hcc_params >> 16) & 0xFFFF) * 4;
        bool visited[1024] = {};
        for (uint32_t count = 0; offset >= 0x20 && offset < sizeof(visited) * 4 && count < 256;
             ++count)
        {
            const uint32_t index = offset / 4;
            if (visited[index])
            {
                return false;
            }
            visited[index] = true;

            const uint32_t capability = read32(registers, offset);
            if ((capability & 0xFF) == 1)
            {
                write32(registers, offset, capability | (1u << 24));
                return Usb::Internal::wait_until(
                    [registers, offset]() {
                        return (read32(registers, offset) & (1u << 16)) == 0;
                    },
                    1000);
            }

            const uint32_t next = (capability >> 8) & 0xFF;
            if (next == 0)
            {
                return true;
            }
            offset += next * 4;
        }
        return offset == 0;
    }

    static void release_dma(Controller& controller)
    {
        if (controller.scratchpad_array_phys != 0)
        {
            const uint64_t pages = (controller.scratchpad_count * sizeof(uint64_t) +
                                    Memory::PAGE_SIZE - 1) / Memory::PAGE_SIZE;
            for (uint64_t page = 0; page < pages; ++page)
            {
                Memory::pmm::free_page(controller.scratchpad_array_phys +
                                       page * Memory::PAGE_SIZE);
            }
        }
        for (uint16_t i = 0; i < controller.scratchpad_count; ++i)
        {
            if (controller.scratchpads[i] != 0)
            {
                Memory::pmm::free_page(controller.scratchpads[i]);
            }
        }
        if (controller.dcbaa_phys != 0) Memory::pmm::free_page(controller.dcbaa_phys);
        if (controller.command_ring_phys != 0) Memory::pmm::free_page(controller.command_ring_phys);
        if (controller.event_ring_phys != 0) Memory::pmm::free_page(controller.event_ring_phys);
        if (controller.erst_phys != 0) Memory::pmm::free_page(controller.erst_phys);
    }

    bool init(const Pci::DeviceInfo& device)
    {
        if (controller_count >= Usb::Internal::MAX_CONTROLLERS)
        {
            Uart::puts("[XHCI] Controller limit reached\n");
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
            Uart::puts("[XHCI] Missing or invalid MMIO BAR\n");
            return false;
        }

        Pci::enable_device(device);
        Uart::puts("[XHCI] MMIO physical base: ");
        Uart::puthex(mmio_phys);
        Uart::puts("\n");
        volatile uint8_t* registers =
            Usb::Internal::mmio_address(mmio_phys, 0x10000);
        if (registers == nullptr)
        {
            Uart::puts("[XHCI] Could not map MMIO registers\n");
            return false;
        }
        const uint8_t capability_length = registers[0];
        if (capability_length < 0x20 || capability_length > 0x80)
        {
            Uart::puts("[XHCI] Invalid capability-register length\n");
            return false;
        }
        const uint32_t hcs_params1 = read32(registers, 0x04);
        const uint32_t hcs_params2 = read32(registers, 0x08);
        const uint32_t hcc_params1 = read32(registers, 0x10);
        const uint32_t runtime_offset = read32(registers, 0x18) & ~0x1Fu;
        const uint32_t doorbell_offset = read32(registers, 0x14) & ~0x3u;
        if (hcs_params1 == 0xFFFFFFFF || hcs_params2 == 0xFFFFFFFF ||
            hcc_params1 == 0xFFFFFFFF || runtime_offset == 0 || doorbell_offset == 0)
        {
            Uart::puts("[XHCI] MMIO capability registers are invalid\n");
            return false;
        }
        if (!claim_legacy_ownership(registers, hcc_params1))
        {
            Uart::puts("[XHCI] BIOS ownership handoff timed out\n");
            return false;
        }

        Controller& controller = controllers[controller_count];
        controller.pci_device = device;
        controller.context_size = (hcc_params1 & (1u << 2)) != 0 ? 64 : 32;
        controller.command_cycle = 1;
        controller.operational = registers + capability_length;
        controller.runtime = registers + runtime_offset;
        controller.doorbells = registers + doorbell_offset;
        controller.scratchpad_count = static_cast<uint16_t>(
            (((hcs_params2 >> 27) & 0x1F) << 5) | ((hcs_params2 >> 21) & 0x1F));

        write32(controller.operational, 0x00,
                read32(controller.operational, 0x00) & ~1u);
        if (!Usb::Internal::wait_until(
                [&controller]() {
                    return (read32(controller.operational, 0x04) & 1) != 0;
                },
                100))
        {
            Uart::puts("[XHCI] Controller did not halt\n");
            return false;
        }

        write32(controller.operational, 0x00,
                read32(controller.operational, 0x00) | (1u << 1));
        if (!Usb::Internal::wait_until(
                [&controller]() {
                    return (read32(controller.operational, 0x00) & (1u << 1)) == 0;
                },
                1000) ||
            !Usb::Internal::wait_until(
                [&controller]() {
                    return (read32(controller.operational, 0x04) & (1u << 11)) == 0;
                },
                1000))
        {
            Uart::puts("[XHCI] Host-controller reset timed out\n");
            return false;
        }

        if ((read32(controller.operational, 0x08) & 1) == 0)
        {
            Uart::puts("[XHCI] Controller does not support 4 KiB pages\n");
            return false;
        }

        void* dcbaa_memory = nullptr;
        void* command_ring_memory = nullptr;
        void* event_ring_memory = nullptr;
        void* erst_memory = nullptr;
        if (!Usb::Internal::allocate_dma_page(controller.dcbaa_phys, dcbaa_memory) ||
            !Usb::Internal::allocate_dma_page(controller.command_ring_phys, command_ring_memory) ||
            !Usb::Internal::allocate_dma_page(controller.event_ring_phys, event_ring_memory) ||
            !Usb::Internal::allocate_dma_page(controller.erst_phys, erst_memory))
        {
            release_dma(controller);
            controller = {};
            Uart::puts("[XHCI] Could not allocate DMA ring structures\n");
            return false;
        }

        if (controller.scratchpad_count != 0)
        {
            const uint64_t array_size =
                static_cast<uint64_t>(controller.scratchpad_count) * sizeof(uint64_t);
            const uint64_t array_pages =
                (array_size + Memory::PAGE_SIZE - 1) / Memory::PAGE_SIZE;
            controller.scratchpad_array_phys = Memory::pmm::alloc_contiguous_pages(
                static_cast<size_t>(array_pages), Usb::Internal::DMA_LIMIT_32);
            if (controller.scratchpad_array_phys == 0)
            {
                release_dma(controller);
                controller = {};
                Uart::puts("[XHCI] Could not allocate scratchpad pointer array\n");
                return false;
            }

            auto* scratchpad_array = reinterpret_cast<volatile uint64_t*>(
                Memory::paging::get_hhdm_offset() + controller.scratchpad_array_phys);
            for (uint16_t i = 0; i < controller.scratchpad_count; ++i)
            {
                void* scratchpad_memory = nullptr;
                if (!Usb::Internal::allocate_dma_page(controller.scratchpads[i],
                                                       scratchpad_memory))
                {
                    release_dma(controller);
                    controller = {};
                    Uart::puts("[XHCI] Could not allocate scratchpad buffer\n");
                    return false;
                }
                scratchpad_array[i] = controller.scratchpads[i];
            }
            static_cast<volatile uint64_t*>(dcbaa_memory)[0] =
                controller.scratchpad_array_phys;
        }

        auto* command_ring = static_cast<volatile Trb*>(command_ring_memory);
        controller.command_ring = command_ring;
        command_ring[255].parameter_low =
            static_cast<uint32_t>(controller.command_ring_phys);
        command_ring[255].parameter_high =
            static_cast<uint32_t>(controller.command_ring_phys >> 32);
        command_ring[255].status = 0;
        command_ring[255].control = (6u << 10) | (1u << 1) | 1u;

        controller.event_ring = static_cast<volatile Trb*>(event_ring_memory);
        controller.erst = static_cast<volatile ErstEntry*>(erst_memory);
        controller.erst[0].ring_address = controller.event_ring_phys;
        controller.erst[0].ring_size = 256;
        controller.erst[0].reserved = 0;
        controller.event_index = 0;
        controller.event_cycle = 1;

        const uint8_t max_slots = static_cast<uint8_t>(hcs_params1 & 0xFF);
        const uint8_t max_ports = static_cast<uint8_t>((hcs_params1 >> 24) & 0xFF);
        controller.port_count = max_ports;
        controller.port_power_control = (hcc_params1 & (1u << 3)) != 0;
        for (uint16_t port = 1; port <= controller.port_count; ++port)
        {
            const uint32_t offset = 0x400 + (static_cast<uint32_t>(port) - 1) * 0x10;
            const uint32_t status = read32(controller.operational, offset);
            controller.connected[port] = (status & 1) != 0;
            controller.port_phase[port] = controller.connected[port] ? 1 : 0;
            controller.phase_start[port] = Timer::pit_get_ticks();
        }

        write64(controller.operational, 0x30, controller.dcbaa_phys);
        write64(controller.operational, 0x18, controller.command_ring_phys | 1);
        write32(controller.operational, 0x38, max_slots);

        volatile uint8_t* interrupter = controller.runtime + 0x20;
        write32(interrupter, 0x00, 1);
        write32(interrupter, 0x04, 0);
        write32(interrupter, 0x08, 1);
        write64(interrupter, 0x10, controller.erst_phys);
        write64(interrupter, 0x18, controller.event_ring_phys);

        Usb::Internal::dma_write_barrier();
        write32(controller.operational, 0x04, 0x1F);
        write32(controller.operational, 0x00,
                (read32(controller.operational, 0x00) | 1u) & ~(1u << 2));
        if (!Usb::Internal::wait_until(
                [&controller]() {
                    return (read32(controller.operational, 0x04) & 1) == 0;
                },
                1000))
        {
            write32(controller.operational, 0x00, 0);
            release_dma(controller);
            controller = {};
            Uart::puts("[XHCI] Controller failed to enter the running state\n");
            return false;
        }

        ++controller_count;
        Uart::puts("[XHCI] Controller started; ports are being monitored\n");
        return true;
    }

    void poll()
    {
        for (int i = 0; i < controller_count; ++i)
        {
            Controller& controller = controllers[i];
            while ((controller.event_ring[controller.event_index].control & 1) ==
                   controller.event_cycle)
            {
                Usb::Internal::dma_read_barrier();
                const uint32_t type =
                    (controller.event_ring[controller.event_index].control >> 10) & 0x3F;
                if (type == 34)
                {
                    const uint8_t port =
                        static_cast<uint8_t>(controller.event_ring[controller.event_index]
                                                 .parameter_low >>
                                             24);
                    if (port != 0 && port <= controller.port_count)
                    {
                        const uint32_t offset = 0x400 + (static_cast<uint32_t>(port) - 1) * 0x10;
                        const uint32_t status = read32(controller.operational, offset);
                        const uint32_t changes = status & 0x00FE0000;
                        if (changes != 0)
                        {
                            write32(controller.operational, offset,
                                    changes | (status & ((1u << 1) | (1u << 4) |
                                                         (1u << 9) | (7u << 25) |
                                                         (1u << 31))));
                        }
                    }
                }

                ++controller.event_index;
                if (controller.event_index == 256)
                {
                    controller.event_index = 0;
                    controller.event_cycle ^= 1;
                }
            }

            const uint64_t dequeue = controller.event_ring_phys +
                                     static_cast<uint64_t>(controller.event_index) * sizeof(Trb);
            write64(controller.runtime + 0x20, 0x18, dequeue | (1u << 3));

            for (uint16_t port = 1; port <= controller.port_count; ++port)
            {
                const uint32_t offset = 0x400 + (static_cast<uint32_t>(port) - 1) * 0x10;
                uint32_t status = read32(controller.operational, offset);
                const uint32_t changes = status & 0x00FE0000;
                if (changes != 0)
                {
                    write32(controller.operational, offset,
                            changes | (status & ((1u << 1) | (1u << 4) |
                                                 (1u << 9) | (7u << 25) |
                                                 (1u << 31))));
                    status = read32(controller.operational, offset);
                }
                if (controller.port_power_control && (status & (1u << 9)) == 0)
                {
                    const bool was_connected = (status & 1) != 0;
                    status |= 1u << 9;
                    write32(controller.operational, offset,
                            (status & ((1u << 1) | (7u << 25))) | (1u << 9));
                    status = read32(controller.operational, offset);
                    controller.port_phase[port] = was_connected ? 1 : 0;
                    controller.phase_start[port] = Timer::pit_get_ticks();
                }
                const bool connected = (status & 1) != 0;
                if (connected != controller.connected[port])
                {
                    if (!connected)
                    {
                        Usb::notify_port_change(controller.pci_device,
                                                static_cast<uint8_t>(port),
                                                usb_speed(static_cast<uint8_t>(
                                                    (status >> 10) & 0x0F)),
                                                false);
                        release_device(controller, static_cast<uint8_t>(port), 100);
                    }
                    if (!connected && controller.port_phase[port] == 2)
                    {
                        const uint32_t speed = (status >> 10) & 0x0F;
                        const uint32_t reset_bit = speed >= 4 ? (1u << 31) : (1u << 4);
                        write32(controller.operational, offset,
                                (status & ((1u << 1) | (1u << 9) | (7u << 25))) &
                                    ~reset_bit);
                    }
                    controller.connected[port] = connected;
                    controller.port_phase[port] = connected ? 1 : 0;
                    controller.phase_start[port] = Timer::pit_get_ticks();
                    Uart::puts(connected ? "[XHCI] USB device connected\n"
                                         : "[XHCI] USB device disconnected\n");
                }

                if (connected)
                {
                    const uint64_t now = Timer::pit_get_ticks();
                    if (controller.port_phase[port] == 1 &&
                        now - controller.phase_start[port] >= 10)
                    {
                        const uint32_t speed = (status >> 10) & 0x0F;
                        const uint32_t reset_bit = speed >= 4 ? (1u << 31) : (1u << 4);
                        write32(controller.operational, offset,
                                (status & ((1u << 1) | (1u << 9) | (7u << 25))) |
                                    reset_bit);
                        controller.port_phase[port] = 2;
                        controller.phase_start[port] = now;
                    }
                    else if (controller.port_phase[port] == 2)
                    {
                        const uint32_t speed = (status >> 10) & 0x0F;
                        const uint32_t reset_bit = speed >= 4 ? (1u << 31) : (1u << 4);
                        if ((status & reset_bit) == 0)
                        {
                            controller.port_phase[port] = 3;
                            controller.phase_start[port] = now;
                        }
                    }
                    else if (controller.port_phase[port] == 3 &&
                             now - controller.phase_start[port] >= 1)
                    {
                        controller.port_phase[port] = 4;
                    }
                    else if (controller.port_phase[port] == 4 &&
                             now - controller.phase_start[port] >= 10)
                    {
                        controller.phase_start[port] = now;
                        if (Usb::notify_port_change(
                                controller.pci_device, static_cast<uint8_t>(port),
                                usb_speed(static_cast<uint8_t>((status >> 10) & 0x0F)),
                                true))
                        {
                            controller.port_phase[port] = 5;
                        }
                    }
                }

            }
        }
    }
}
#else
namespace Xhci
{
    bool init(const Pci::DeviceInfo&)
    {
        return false;
    }

    void poll()
    {
    }

    bool control_transfer(const Pci::DeviceInfo&, uint8_t, uint8_t, Usb::Speed,
                         uint16_t, const Usb::SetupPacket&, uint8_t*, size_t,
                         uint64_t)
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
}
#endif
