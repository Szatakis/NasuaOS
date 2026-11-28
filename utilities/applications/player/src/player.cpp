#include <napp.h>

NAPP_APPLICATION("player", "Movie Player", true,
                 "   [optional] <directory>   - folder to scan for .wav files\n");

namespace
{
constexpr uint32_t BG = 0xFF1E1E2E;
constexpr uint32_t SURFACE = 0xFF313244;
constexpr uint32_t INPUT = 0xFF45475A;
constexpr uint32_t TEXT = 0xFFC0CAF5;
constexpr uint32_t MUTED = 0xFF7F849C;
constexpr uint32_t ACCENT = 0xFF89B4FA;
constexpr uint32_t GREEN = 0xFFA6E3A1;
constexpr uint32_t RED = 0xFFF38BA8;
constexpr int LIST_TOP = 60;
constexpr int LIST_ROW = 26;
constexpr int MAX_FILES = 32;

const napp_api* api_ptr = nullptr;
const napp_gui* gui = nullptr;

char current_dir[256] = "/home/user/music";
napp_dirent entries[MAX_FILES];
uint32_t entry_count = 0;
int selected = -1;
uint32_t job = 0;
char status[96] = "Ready";
uint32_t status_color = MUTED;

bool ends_with_wav(const char* name)
{
    int len = 0;
    while (name[len] != '\0')
    {
        ++len;
    }
    if (len < 4)
    {
        return false;
    }
    const char* ext = name + len - 4;
    return ext[0] == '.' && (ext[1] == 'w' || ext[1] == 'W') &&
           (ext[2] == 'a' || ext[2] == 'A') && (ext[3] == 'v' || ext[3] == 'V');
}

void refresh_list()
{
    entry_count = api_ptr->list_directory(current_dir, entries, MAX_FILES);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < entry_count; ++i)
    {
        if (entries[i].type == 0 && ends_with_wav(entries[i].name))
        {
            if (kept != i)
            {
                entries[kept] = entries[i];
            }
            ++kept;
        }
    }
    entry_count = kept;
    if (selected >= static_cast<int>(entry_count))
    {
        selected = -1;
    }
}

void build_path(char* out, uint32_t out_size)
{
    uint32_t pos = 0;
    const char* dir = current_dir;
    const char* name = selected >= 0 ? entries[selected].name : "";
    while (*dir != '\0' && pos + 2 < out_size)
    {
        out[pos++] = *dir++;
    }
    if (pos > 0 && out[pos - 1] != '/')
    {
        out[pos++] = '/';
    }
    while (*name != '\0' && pos + 1 < out_size)
    {
        out[pos++] = *name++;
    }
    out[pos] = '\0';
}

void set_status_text(const char* text, uint32_t color)
{
    uint32_t i = 0;
    while (text[i] != '\0' && i < 95)
    {
        status[i] = text[i];
        ++i;
    }
    status[i] = '\0';
    status_color = color;
}

void start_play()
{
    if (selected < 0 || job != 0)
    {
        return;
    }
    char path[320];
    build_path(path, sizeof(path));
    job = api_ptr->audio_play_wav(path);
    if (job == 0)
    {
        set_status_text("Could not play file", RED);
        return;
    }
    set_status_text("Playing...", GREEN);
}

void draw(napp_window* window)
{
    const int width = window->width;
    const int height = window->height;
    gui->fill_block(0, 0, BG, width, height);

    gui->draw_text("WAV Player", 16, 14, TEXT);
    gui->draw_text(current_dir, 16, 36, MUTED);

    gui->fill_block(16, LIST_TOP - 6, SURFACE, width - 32, height - LIST_TOP - 70);
    if (entry_count == 0)
    {
        gui->draw_text("No .wav files found", 28, LIST_TOP + 12, MUTED);
    }
    else
    {
        for (uint32_t i = 0; i < entry_count; ++i)
        {
            const int row_y = LIST_TOP + static_cast<int>(i) * LIST_ROW;
            if (static_cast<int>(i) == selected)
            {
                gui->fill_block(20, row_y - 3, ACCENT, width - 40, LIST_ROW - 4);
            }
            gui->draw_text(entries[i].name, 28, row_y + 6,
                           static_cast<int>(i) == selected ? BG : TEXT);
        }
    }

    const int button_y = height - 44;
    const int play_w = 110;
    const int stop_w = 90;
    const int gap = 12;
    const int play_x = width - play_w - stop_w - gap - 16;
    const int stop_x = width - stop_w - 16;

    gui->fill_block(play_x, button_y, ACCENT, play_w, 30);
    gui->draw_text("PLAY", play_x + 34, button_y + 9, BG);
    gui->fill_block(stop_x, button_y, RED, stop_w, 30);
    gui->draw_text("STOP", stop_x + 28, button_y + 9, BG);

    gui->draw_text(status, 16, button_y + 9, status_color);
}

void mouse_button(napp_window* window, int mouse_x, int mouse_y, int button)
{
    if (button != 0)
    {
        return;
    }
    const int width = window->width;
    const int height = window->height;

    const int button_y = height - 44;
    const int play_w = 110;
    const int stop_w = 90;
    const int gap = 12;
    const int play_x = width - play_w - stop_w - gap - 16;
    const int stop_x = width - stop_w - 16;

    if (mouse_y >= button_y && mouse_y <= button_y + 30)
    {
        if (mouse_x >= play_x && mouse_x <= play_x + play_w)
        {
            start_play();
            return;
        }
        if (mouse_x >= stop_x && mouse_x <= stop_x + stop_w)
        {
            api_ptr->audio_play_stop();
            job = 0;
            set_status_text("Stopped", MUTED);
            return;
        }
    }

    if (mouse_y >= LIST_TOP && mouse_y < LIST_TOP + static_cast<int>(entry_count) * LIST_ROW)
    {
        selected = (mouse_y - LIST_TOP) / LIST_ROW;
        if (selected >= static_cast<int>(entry_count))
        {
            selected = -1;
        }
    }
}

void tick(napp_window*)
{
    if (job != 0)
    {
        const int32_t state = api_ptr->audio_play_poll(job);
        if (state > 0)
        {
            job = 0;
            set_status_text("Finished", MUTED);
        }
        else if (state < 0)
        {
            job = 0;
            set_status_text("Playback failed", RED);
        }
    }
}
}

int _start(const napp_api* api)
{
    if (api == nullptr || api->abi_version != NAPP_ABI_VERSION ||
        api->gui == nullptr || api->list_directory == nullptr ||
        api->audio_available == nullptr || api->audio_play_wav == nullptr ||
        api->audio_play_poll == nullptr || api->audio_play_stop == nullptr)
    {
        if (api != nullptr && api->print_error != nullptr)
        {
            api->print_error("player requires ABI 18 and an audio device.\n");
        }
        return 1;
    }

    api_ptr = api;
    gui = api->gui;

    if (!api->audio_available())
    {
        set_status_text("No audio device found", RED);
    }
    else if (api->argc > 1 && api->argv != nullptr)
    {
        uint32_t i = 0;
        while (api->argv[1][i] != '\0' && i < sizeof(current_dir) - 1)
        {
            current_dir[i] = api->argv[1][i];
            ++i;
        }
        current_dir[i] = '\0';
    }

    refresh_list();

    napp_window_config config = {};
    config.title = "Movie Player";
    config.width = 560;
    config.height = 420;
    config.resizable = true;
    config.can_maximize = true;
    config.userdata = nullptr;
    config.draw = draw;
    config.mouse_button = mouse_button;
    config.tick = tick;
    config.tick_interval_ms = 200;

    if (!gui->open_window(&config))
    {
        api->print_error("player could not open its window.\n");
        return 1;
    }
    return 0;
}
