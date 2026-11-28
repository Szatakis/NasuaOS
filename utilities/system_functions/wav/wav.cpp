#include <napp.h>

NAPP_APPLICATION("wav", "Play a WAV audio file", false,
                 "   --file <filename>   - (Required) WAV file to play\n");

static bool is_flag(const char* arg, const char* flag)
{
    int i = 0;
    while (flag[i] && arg[i] == flag[i])
    {
        i++;
    }
    return flag[i] == '\0' && arg[i] == '\0';
}

int _start(const napp_api* api)
{
    if (api->audio_available == nullptr || !api->audio_available())
    {
        api->print_error("No audio device available\n");
        return 1;
    }

    const char* file = nullptr;
    for (int i = 1; i + 1 < api->argc; ++i)
    {
        if (is_flag(api->argv[i], "--file"))
        {
            file = api->argv[i + 1];
            break;
        }
    }

    if (file == nullptr)
    {
        api->print_error("Syntax error!\n");
        api->print("Usage: wav --file <filename>\n");
        return 1;
    }

    const uint32_t job = api->audio_play_wav(file);
    if (job == 0)
    {
        api->print_error("Could not play file (missing, too large or invalid WAV)\n");
        return 1;
    }

    api->print("Playing ");
    api->print(file);
    api->print("...\n");

    int32_t status = 0;
    while ((status = api->audio_play_poll(job)) == 0)
    {
        api->sleep_ms(100);
    }

    if (status < 0)
    {
        api->print_error("Playback failed or was stopped\n");
        return 1;
    }

    api->print("Done.\n");
    return 0;
}
