#include "../driver.hpp"

#include <string.h>

#include "drivers/uart/driver.hpp"
#include "drivers/memory/driver.hpp"
#include "system/sysfunc/logger/logger.hpp"

// Backend implementations (hda.cpp / ac97.cpp). Each backend plays one
// chunk of 48 kHz, 16-bit, stereo PCM per call and blocks until the chunk
// has been consumed by the hardware.
namespace AudioHda
{
    bool init();
    bool play_chunk(const int16_t* samples, uint32_t frames);
    void stop();
    bool set_volume(uint8_t percent);
}

namespace AudioAc97
{
    bool init();
    bool play_chunk(const int16_t* samples, uint32_t frames);
    void stop();
    bool set_volume(uint8_t percent);
}

namespace
{
    constexpr uint32_t DEVICE_RATE = 48000;
    constexpr uint32_t DEVICE_CHANNELS = 2;

    // One playback chunk: 65536 stereo frames = 256 KiB of PCM (~1.37 s).
    constexpr uint32_t CHUNK_FRAMES = 65536;

    // Converted PCM is capped so a malformed/huge WAV cannot exhaust RAM.
    constexpr uint64_t MAX_PCM_BYTES = 32ULL * 1024 * 1024;

    enum class Backend
    {
        None,
        Hda,
        Ac97
    };

    Backend active_backend = Backend::None;
    volatile bool stop_requested = false;
    volatile bool playing = false;

    using PlayFn = bool (*)(const int16_t*, uint32_t);
    using StopFn = void (*)();
    using VolumeFn = bool (*)(uint8_t);

    PlayFn backend_play = nullptr;
    StopFn backend_stop = nullptr;
    VolumeFn backend_volume = nullptr;

    const char* backend_play_name()
    {
        switch (active_backend)
        {
            case Backend::Hda:
                return "hda";
            case Backend::Ac97:
                return "ac97";
            default:
                return "none";
        }
    }

    // Converts arbitrary 16-bit PCM (1-2 channels, any rate) into the
    // device format: 48 kHz, stereo, 16-bit interleaved.
    int16_t* convert_to_device_format(const int16_t* samples, uint32_t frames,
                                      uint32_t sample_rate, uint8_t channels,
                                      uint32_t* out_frames)
    {
        if (samples == nullptr || frames == 0 || out_frames == nullptr)
        {
            return nullptr;
        }
        if (channels != 1 && channels != 2)
        {
            return nullptr;
        }
        if (sample_rate == 0)
        {
            return nullptr;
        }

        uint64_t out_count = static_cast<uint64_t>(frames) * DEVICE_RATE / sample_rate;
        if (sample_rate != DEVICE_RATE)
        {
            // Round up so the tail is not truncated.
            out_count = (static_cast<uint64_t>(frames) * DEVICE_RATE + sample_rate - 1) / sample_rate;
        }
        if (out_count == 0 || out_count > MAX_PCM_BYTES / (DEVICE_CHANNELS * sizeof(int16_t)))
        {
            return nullptr;
        }

        int16_t* out = static_cast<int16_t*>(Memory::heap::kmalloc(static_cast<size_t>(out_count) * DEVICE_CHANNELS * sizeof(int16_t)));
        if (out == nullptr)
        {
            return nullptr;
        }

        for (uint64_t i = 0; i < out_count; ++i)
        {
            // Linear interpolation position in input frames.
            uint64_t pos_num = i * sample_rate;
            uint32_t index = static_cast<uint32_t>(pos_num / DEVICE_RATE);
            uint32_t frac = static_cast<uint32_t>((pos_num % DEVICE_RATE) * 65536 / DEVICE_RATE);

            if (index + 1 >= frames)
            {
                index = frames - 1;
                frac = 0;
            }

            const uint32_t next_index = index + 1 < frames ? index + 1 : index;
            for (uint8_t ch = 0; ch < DEVICE_CHANNELS; ++ch)
            {
                const uint8_t in_ch = channels == 1 ? 0 : (ch < channels ? ch : 0);
                const int32_t a = samples[static_cast<uint64_t>(index) * channels + in_ch];
                const int32_t b = samples[static_cast<uint64_t>(next_index) * channels + in_ch];
                int32_t value = a + static_cast<int32_t>(((static_cast<int64_t>(b) - a) * frac) >> 16);
                if (value > 32767)
                {
                    value = 32767;
                }
                else if (value < -32768)
                {
                    value = -32768;
                }
                out[i * DEVICE_CHANNELS + ch] = static_cast<int16_t>(value);
            }
        }

        *out_frames = static_cast<uint32_t>(out_count);
        return out;
    }
}

namespace AudioHda
{
    // Implemented in hda.cpp
}

void Audio::init()
{
    Uart::puts("[AUDIO] Initializing sound devices\n");
    log(INFO, "AUDIO", "Initializing sound devices");

    if (AudioHda::init())
    {
        active_backend = Backend::Hda;
        backend_play = AudioHda::play_chunk;
        backend_stop = AudioHda::stop;
        backend_volume = AudioHda::set_volume;
        Uart::puts("[AUDIO] Intel HDA controller ready\n");
        log(INFO, "AUDIO", "Intel HDA controller ready");
        return;
    }

    if (AudioAc97::init())
    {
        active_backend = Backend::Ac97;
        backend_play = AudioAc97::play_chunk;
        backend_stop = AudioAc97::stop;
        backend_volume = AudioAc97::set_volume;
        Uart::puts("[AUDIO] AC'97 controller ready\n");
        log(INFO, "AUDIO", "AC'97 controller ready");
        return;
    }

    Uart::puts("[AUDIO] No supported sound device found\n");
    log(WARN, "AUDIO", "No supported sound device found");
}

bool Audio::available()
{
    return active_backend != Backend::None;
}

const char* Audio::backend_name()
{
    return backend_play_name();
}

bool Audio::play(const int16_t* samples, uint32_t frames,
                 uint32_t sample_rate, uint8_t channels)
{
    if (!available() || samples == nullptr || frames == 0 ||
        playing || backend_play == nullptr)
    {
        return false;
    }

    uint32_t device_frames = 0;
    int16_t* device_pcm = convert_to_device_format(samples, frames,
                                                 sample_rate, channels,
                                                 &device_frames);
    if (device_pcm == nullptr)
    {
        return false;
    }

    playing = true;
    stop_requested = false;

    Uart::puts("[AUDIO] play: frames=");
    Uart::putdec(device_frames);
    Uart::puts(" rate=");
    Uart::putdec(sample_rate);
    Uart::puts(" ch=");
    Uart::putdec(channels);
    Uart::puts("\n");

    bool ok = true;
    uint32_t offset = 0;
    while (offset < device_frames && !stop_requested)
    {
        uint32_t chunk = device_frames - offset;
        if (chunk > CHUNK_FRAMES)
        {
            chunk = CHUNK_FRAMES;
        }
        if (!backend_play(device_pcm + static_cast<uint64_t>(offset) * DEVICE_CHANNELS,
                          chunk))
        {
            ok = false;
            break;
        }
        offset += chunk;
    }
    Uart::puts("[AUDIO] play done ok=");
    Uart::putdec(ok ? 1 : 0);
    Uart::puts(" offset=");
    Uart::putdec(offset);
    Uart::puts("\n");

    if (backend_stop != nullptr)
    {
        backend_stop();
    }
    playing = false;
    stop_requested = false;

    Memory::heap::kfree(device_pcm);
    return ok && offset == device_frames;
}

void Audio::stop()
{
    stop_requested = true;
}

bool Audio::set_volume(uint8_t percent)
{
    if (percent > 100 || backend_volume == nullptr)
    {
        return false;
    }
    return backend_volume(percent);
}
