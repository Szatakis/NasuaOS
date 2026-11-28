// AC'97 audio controller driver (Intel ICH compatible).
//
// Uses the Native Audio Bus Mastering (NABM) BAR for PCM output DMA and
// the Native Audio Mixer BAR for volume. Playback is polled through the
// PCM OUT status register; no IRQ routing required.

#include "../driver.hpp"

#include <string.h>

#include "drivers/pci/driver.hpp"
#include "drivers/memory/driver.hpp"
#include "drivers/uart/driver.hpp"
#include "drivers/timer/driver.hpp"
#include "system/sysfunc/logger/logger.hpp"
#include "libs/asm/asm.hpp"

namespace AudioAc97
{
    // NABM register offsets (relative to the NABM I/O BAR base)
    #define AC97_PO_BDBAR 0x10
    #define AC97_PO_CIV   0x14
    #define AC97_PO_LVI   0x15
    #define AC97_PO_SR    0x16
    #define AC97_PO_PICB  0x18
    #define AC97_PO_PIV   0x1A
    #define AC97_PO_CR    0x1B

    // PCM OUT status register bits
    #define AC97_SR_DCH   (1u << 0) // DMA controller halted
    #define AC97_SR_CELV  (1u << 1) // current equals last valid
    #define AC97_SR_LVBCI (1u << 2) // last valid buffer completion
    #define AC97_SR_BCIS  (1u << 3) // buffer completion
    #define AC97_SR_FIFOE (1u << 4) // FIFO error

    // PCM OUT control register bits
    #define AC97_CR_RPBM  (1u << 0) // run/pause bus master
    #define AC97_CR_RR    (1u << 1) // reset registers
    #define AC97_CR_IOCE  (1u << 4) // interrupt on completion enable

    #define AC97_MASTER_VOLUME_MUTE 0x02
    #define AC97_PCM_OUT_VOLUME 0x18 // mixer BAR offset
    #define AC97_POWERDOWN_CTRL 0x26  // PR0-3 power-down bits (low nibble read-only)

    #define AC97_MAX_DESCRIPTORS 32

    // One playback chunk: 64 pages of 4 KiB = 256 KiB PCM (~1.37 s).
    // Larger chunks mean fewer engine restarts, which keeps emulated
    // controllers (e.g. VirtualBox) from starving between buffers.
    constexpr uint32_t PLAY_PAGES = 64;
    constexpr uint32_t PLAY_CHUNK_BYTES = PLAY_PAGES * 4096;
    constexpr uint64_t DMA_LIMIT = 0x100000000ULL; // BDBAR is 32-bit

    static uint16_t nabm_base = 0;
    static uint16_t nam_base = 0;
    static bool initialized = false;

    static inline uint8_t rd8(uint16_t port)  { return inb(static_cast<uint16_t>(nabm_base + port)); }
    static inline uint16_t rd16(uint16_t port) { return inw(static_cast<uint16_t>(nabm_base + port)); }
    static inline uint32_t rd32(uint16_t port) { return inl(static_cast<uint16_t>(nabm_base + port)); }
    static inline void wr8(uint16_t port, uint32_t v)  { outb(static_cast<uint16_t>(nabm_base + port), static_cast<uint8_t>(v)); }
    static inline void wr16(uint16_t port, uint32_t v) { outw(static_cast<uint16_t>(nabm_base + port), static_cast<uint16_t>(v)); }
    static inline void wr32(uint16_t port, uint32_t v) { outl(static_cast<uint16_t>(nabm_base + port), v); }

    static inline uint16_t mix_rd16(uint16_t port) { return inw(static_cast<uint16_t>(nam_base + port)); }
    static inline void mix_wr16(uint16_t port, uint16_t v) { outw(static_cast<uint16_t>(nam_base + port), v); }

    static inline uint64_t phys_to_virt(uint64_t phys)
    {
        return phys + Memory::paging::get_hhdm_offset();
    }

    static void stop_engine()
    {
        wr8(AC97_PO_CR, rd8(AC97_PO_CR) & ~AC97_CR_RPBM);
    }

    static void reset_engine()
    {
        wr8(AC97_PO_CR, rd8(AC97_PO_CR) | AC97_CR_RR);
        Timer::sleep(2);
        wr8(AC97_PO_CR, rd8(AC97_PO_CR) & ~AC97_CR_RR);
        Timer::sleep(2);
    }

    static bool play_chunk_once(const int16_t* samples, uint32_t frames)
    {
        if (!initialized || samples == nullptr || frames == 0)
        {
            return false;
        }

        const uint32_t bytes = frames * 4; // stereo 16-bit
        if (bytes > PLAY_CHUNK_BYTES)
        {
            return false;
        }
        const uint64_t page_count = (bytes + 4095) / 4096;

        // Allocate data pages; the 32-bit BDBAR requires them below 4 GiB.
        uint64_t pages[PLAY_PAGES];
        for (uint64_t i = 0; i < page_count; ++i)
        {
            uint64_t phys = 0;
            for (int retry = 0; retry < 8; ++retry)
            {
                phys = Memory::pmm::alloc_page();
                if (phys != 0 && phys < DMA_LIMIT)
                {
                    break;
                }
                if (phys != 0)
                {
                    Memory::pmm::free_page(phys);
                    phys = 0;
                }
            }
            if (phys == 0)
            {
                for (uint64_t j = 0; j < i; ++j)
                {
                    Memory::pmm::free_page(pages[j]);
                }
                Uart::puts("[AC97] No low-memory DMA page available\n");
                return false;
            }
            pages[i] = phys;
        }

        const uint64_t bdl_phys = Memory::pmm::alloc_page();
        if (bdl_phys == 0 || bdl_phys >= DMA_LIMIT)
        {
            if (bdl_phys != 0)
            {
                Memory::pmm::free_page(bdl_phys);
            }
            for (uint64_t j = 0; j < page_count; ++j)
            {
                Memory::pmm::free_page(pages[j]);
            }
            return false;
        }

        // Fill data pages and build the 8-byte BDL entries:
        // dword0 = physical address, dword1 = IOC(31) | length in samples.
        const uint8_t* src = reinterpret_cast<const uint8_t*>(samples);
        volatile uint8_t* bdl = reinterpret_cast<volatile uint8_t*>(phys_to_virt(bdl_phys));
        Memory::memset(const_cast<uint8_t*>(bdl), 0, 4096);

        uint32_t offset = 0;
        for (uint64_t i = 0; i < page_count; ++i)
        {
            volatile uint8_t* dst = reinterpret_cast<volatile uint8_t*>(phys_to_virt(pages[i]));
            const uint32_t chunk = bytes - offset < 4096 ? bytes - offset : 4096;
            for (uint32_t b = 0; b < chunk; ++b)
            {
                dst[b] = src[offset + b];
            }

            volatile uint32_t* entry = reinterpret_cast<volatile uint32_t*>(bdl + i * 8);
            entry[0] = static_cast<uint32_t>(pages[i]);
            // length is expressed in 16-bit samples; IOC (bit31) only on the
            // last entry so completion is not signalled after the first page.
            entry[1] = (i == page_count - 1 ? 0x80000000u : 0u) | (chunk / 2);
            offset += chunk;
        }

        // Program the engine and run it.
        stop_engine();
        reset_engine();
        wr32(AC97_PO_BDBAR, static_cast<uint32_t>(bdl_phys));
        wr8(AC97_PO_LVI, static_cast<uint8_t>(page_count - 1));
        wr8(AC97_PO_CR, rd8(AC97_PO_CR) | AC97_CR_RPBM);

        // Poll for completion: status bits or CIV wrapping to zero.
        bool seen_civ = false;
        bool done = false;
        for (uint32_t i = 0; i < 5000 && !done; ++i)
        {
            const uint16_t sr = rd16(AC97_PO_SR);
            const uint8_t civ = rd8(AC97_PO_CIV);
            if (civ != 0)
            {
                seen_civ = true;
            }
            if ((sr & (AC97_SR_DCH | AC97_SR_CELV | AC97_SR_LVBCI | AC97_SR_BCIS)) != 0 ||
                (seen_civ && civ == 0))
            {
                done = true;
            }
            if (i % 4 == 0)
            {
                Timer::sleep(1);
            }
        }

        // Clear latched status bits and stop.
        wr16(AC97_PO_SR, AC97_SR_DCH | AC97_SR_CELV | AC97_SR_LVBCI |
             AC97_SR_BCIS | AC97_SR_FIFOE);
        stop_engine();

        for (uint64_t i = 0; i < page_count; ++i)
        {
            Memory::pmm::free_page(pages[i]);
        }
        Memory::pmm::free_page(bdl_phys);

        return done;
    }

    bool play_chunk(const int16_t* samples, uint32_t frames)
    {
        // One retry after an engine reset: some controllers (e.g. VBox's
        // ICH AC'97) occasionally stall a stream and need it re-armed.
        if (play_chunk_once(samples, frames))
        {
            return true;
        }
        if (!initialized)
        {
            return false;
        }
        stop_engine();
        reset_engine();
        return play_chunk_once(samples, frames);
    }

    void stop()
    {
        if (initialized)
        {
            stop_engine();
        }
    }

    bool set_volume(uint8_t percent)
    {
        if (!initialized || nam_base == 0 || percent > 100)
        {
            return false;
        }
        // 5-bit attenuation, 0 = loudest (-34.5 dB at 31). Written
        // symmetrically to both channels.
        const uint16_t gain = static_cast<uint16_t>((100 - percent) * 31 / 100);
        const uint16_t encoded = static_cast<uint16_t>((gain & 0x1f) | ((gain & 0x1f) << 8));
        mix_wr16(AC97_PCM_OUT_VOLUME, encoded);
        return true;
    }

    bool init()
    {
        // AC'97 audio: class 0x04 (multimedia), subclass 0x01.
        const Pci::DeviceInfo* dev = nullptr;
        for (int i = 0; i < Pci::device_count(); ++i)
        {
            const Pci::DeviceInfo* candidate = Pci::device(i);
            if (candidate != nullptr && candidate->class_code == 0x04 &&
                candidate->subclass == 0x01)
            {
                dev = candidate;
                break;
            }
        }
        if (dev == nullptr)
        {
            return false;
        }

        Pci::enable_device(*dev);

        // BAR0 = native mixer (I/O), BAR1 = native bus master (I/O).
        const uint64_t mixer_bar = dev->bar[0];
        const uint64_t nabm_bar = dev->bar[1];
        if ((mixer_bar & 1) == 0 || (nabm_bar & 1) == 0)
        {
            Uart::puts("[AC97] Expected I/O BARs, unsupported\n");
            return false;
        }

        nam_base = static_cast<uint16_t>((mixer_bar & ~0x3ULL) & 0xffff);
        nabm_base = static_cast<uint16_t>((nabm_bar & ~0x3ULL) & 0xffff);
        if (nam_base == 0 || nabm_base == 0)
        {
            return false;
        }

        // Reset the PCM OUT engine and enable completion interrupts.
        reset_engine();
        wr8(AC97_PO_CR, rd8(AC97_PO_CR) | AC97_CR_IOCE);

        // Power up the DACs: the PR bits default to powered-down on some
        // controllers (VBox resets this register to 0x000f) and the codec
        // then never pulls stream data. The low nibble is read-only status.
        mix_wr16(AC97_POWERDOWN_CTRL, 0x0000);

        // Unmute master and PCM out, full volume by default.
        mix_wr16(AC97_MASTER_VOLUME_MUTE, 0x0000);
        mix_wr16(AC97_PCM_OUT_VOLUME, 0x0000);

        initialized = true;
        Uart::puts("[AC97] Controller ready (NABM 0x");
        Uart::puthex(nabm_base);
        Uart::puts(")\n");
        log(INFO, "AC97", "Controller initialized");
        return true;
    }
}
