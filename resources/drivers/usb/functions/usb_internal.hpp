#ifndef USB_INTERNAL_HPP
#define USB_INTERNAL_HPP

#include <stdint.h>

#include "drivers/memory/driver.hpp"
#include "drivers/timer/driver.hpp"
#include "drivers/uart/driver.hpp"

namespace Usb::Internal
{
    constexpr int MAX_CONTROLLERS = 8;
    constexpr uint64_t DMA_LIMIT_32 = 0x100000000ULL;
    constexpr uint64_t MMIO_WINDOW_BASE = 0xFFFFB00000000000ULL;
    constexpr uint64_t MMIO_WINDOW_SIZE = 0x100000ULL;

    inline bool allocate_dma_page(uint64_t& physical, void*& virtual_address)
    {
        physical = Memory::pmm::alloc_page_below(DMA_LIMIT_32);
        if (physical == 0)
        {
            return false;
        }

        virtual_address = reinterpret_cast<void*>(
            Memory::paging::get_hhdm_offset() + physical);
        Memory::memset(virtual_address, 0, Memory::PAGE_SIZE);
        return true;
    }

    inline volatile uint8_t* mmio_address(uint64_t physical, size_t length)
    {
        static uint64_t next_window = 0;
        if (length == 0 || next_window >= MAX_CONTROLLERS)
        {
            return nullptr;
        }

        const uint64_t physical_page = physical & ~(Memory::PAGE_SIZE - 1);
        const uint64_t offset = physical - physical_page;
        const uint64_t mapped_length = offset + length;
        const uint64_t page_count =
            (mapped_length + Memory::PAGE_SIZE - 1) / Memory::PAGE_SIZE;
        if (page_count * Memory::PAGE_SIZE > MMIO_WINDOW_SIZE)
        {
            return nullptr;
        }

        const uint64_t virtual_base =
            MMIO_WINDOW_BASE + next_window * MMIO_WINDOW_SIZE;
        uint64_t mapped_pages = 0;
        for (; mapped_pages < page_count; ++mapped_pages)
        {
            const uint64_t page_offset = mapped_pages * Memory::PAGE_SIZE;
            const uint64_t virtual_page = virtual_base + page_offset;
            const uint64_t physical_page_to_map = physical_page + page_offset;
            if (!Memory::vmm::map_page(
                    virtual_page, physical_page_to_map,
                    Memory::vmm::PAGE_WRITE))
            {
                Uart::puts("[USB MMIO] map failed: virtual ");
                Uart::puthex(virtual_page);
                Uart::puts(" physical ");
                Uart::puthex(physical_page_to_map);
                Uart::puts("\n");
                while (mapped_pages != 0)
                {
                    --mapped_pages;
                    Memory::vmm::unmap_page(virtual_base +
                                            mapped_pages * Memory::PAGE_SIZE);
                }
                return nullptr;
            }
        }
        ++next_window;
        Uart::puts("[USB MMIO] mapped physical ");
        Uart::puthex(physical_page);
        Uart::puts(" to virtual ");
        Uart::puthex(virtual_base);
        Uart::puts(" (pages ");
        Uart::puthex(page_count);
        Uart::puts(")\n");
        return reinterpret_cast<volatile uint8_t*>(virtual_base + offset);
    }

    inline void dma_write_barrier()
    {
#if defined(__x86_64__) || defined(__i386__)
        asm volatile("sfence" ::: "memory");
#elif defined(__aarch64__)
        asm volatile("dmb oshst" ::: "memory");
#elif defined(__riscv)
        asm volatile("fence w,o" ::: "memory");
#else
        asm volatile("" ::: "memory");
#endif
    }

    inline void dma_read_barrier()
    {
#if defined(__x86_64__) || defined(__i386__)
        asm volatile("lfence" ::: "memory");
#elif defined(__aarch64__)
        asm volatile("dmb oshld" ::: "memory");
#elif defined(__riscv)
        asm volatile("fence i,r" ::: "memory");
#else
        asm volatile("" ::: "memory");
#endif
    }

    inline bool wait_for_ticks(uint64_t milliseconds)
    {
        uint64_t ticks = (milliseconds + 9) / 10;
        if (ticks == 0)
        {
            ticks = 1;
        }

        const uint64_t start = Timer::pit_get_ticks();
        uint32_t fallback = 10000000;
        while (Timer::pit_get_ticks() - start < ticks && fallback-- != 0)
        {
#if defined(__x86_64__) || defined(__i386__)
            asm volatile("pause");
#elif defined(__aarch64__)
            asm volatile("yield");
#else
            asm volatile("nop");
#endif
        }
        return fallback != 0;
    }

    template <typename Predicate>
    inline bool wait_until(Predicate predicate, uint64_t timeout_ms)
    {
        uint64_t timeout_ticks = (timeout_ms + 9) / 10;
        if (timeout_ticks == 0)
        {
            timeout_ticks = 1;
        }

        const uint64_t start = Timer::pit_get_ticks();
        uint32_t fallback = 10000000;
        while (!predicate() && Timer::pit_get_ticks() - start < timeout_ticks &&
               fallback-- != 0)
        {
#if defined(__x86_64__) || defined(__i386__)
            asm volatile("pause");
#elif defined(__aarch64__)
            asm volatile("yield");
#else
            asm volatile("nop");
#endif
        }
        return predicate();
    }
}

#endif
