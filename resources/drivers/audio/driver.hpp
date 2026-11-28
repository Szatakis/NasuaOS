#ifndef AUDIO_H
#define AUDIO_H

#include <stdint.h>

class Audio
{
public:
    static void pc_speaker_on(uint32_t frequency);
    static void pc_speaker_off();
    static void beep(uint32_t freq, uint32_t duration); // Beeps pc speaker for given amount of time

    // Sound card (HDA / AC'97) playback API.
    static void init();
    static bool available();

    // Plays 16-bit interleaved PCM (1 or 2 channels, any sample rate).
    // Blocks until playback finishes. Returns false when no sound device
    // is present, the format is unsupported or playback was stopped.
    static bool play(const int16_t* samples, uint32_t frames,
                     uint32_t sample_rate, uint8_t channels);

    // Requests the current playback to stop at the next chunk boundary.
    static void stop();

    // Sets output volume, percent 0-100. Returns false if unsupported.
    static bool set_volume(uint8_t percent);

    // Name of the active backend ("hda", "ac97" or "none").
    static const char* backend_name();
};

#endif
