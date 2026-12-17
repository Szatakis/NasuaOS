#include <napp.h>

NAPP_APPLICATION("task_manager", "View running system processes", true, {}, false, "System");

static const napp_api* task_api = nullptr;
static uint32_t process_scroll = 0;
static uint32_t visible_rows = 10;

static uint32_t color_background = 0xFF11151D;
static uint32_t color_panel = 0xFF1B222D;
static uint32_t color_header = 0xFF283240;
static uint32_t color_text = 0xFFE1E7EF;
static uint32_t color_muted = 0xFF9BA8B8;
static uint32_t color_accent = 0xFF59E81B;
static uint32_t color_red = 0xFFFF7777;

static void update_theme()
{
    const bool dark = task_api == nullptr || task_api->abi_version < 19 ||
        task_api->get_desktop_dark_mode == nullptr ||
        task_api->get_desktop_dark_mode();
    color_background = dark ? 0xFF11151D : 0xFFF8FAFC;
    color_panel = dark ? 0xFF1B222D : 0xFFE9EEF4;
    color_header = dark ? 0xFF283240 : 0xFFDCE5EF;
    color_text = dark ? 0xFFE1E7EF : 0xFF202833;
    color_muted = dark ? 0xFF9BA8B8 : 0xFF687383;
    color_accent = dark ? 0xFF59E81B : 0xFF287D1D;
    color_red = dark ? 0xFFFF7777 : 0xFFB42318;
}

static void append_number(char* output, uint32_t capacity, uint32_t value)
{
    if (capacity == 0)
    {
        return;
    }
    char digits[12];
    uint32_t count = 0;
    do
    {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    }
    while (value != 0 && count < sizeof(digits));

    uint32_t index = 0;
    while (count > 0 && index + 1 < capacity)
    {
        output[index++] = digits[--count];
    }
    output[index] = '\0';
}

static const char* process_type_name(uint32_t type)
{
    switch (type)
    {
        case NAPP_PROCESS_SYSTEM:
            return "SYSTEM";
        case NAPP_PROCESS_APPLICATION:
            return "APP";
        case NAPP_PROCESS_COMMAND:
            return "COMMAND";
        default:
            return "UNKNOWN";
    }
}

static void draw_text(const char* text, int x, int y, int width, uint32_t color)
{
    if (task_api == nullptr || task_api->gui == nullptr || task_api->gui->draw_text == nullptr || text == nullptr || width < 8)
    {
        return;
    }
    char clipped[96];
    uint32_t index = 0;
    const uint32_t max_chars = static_cast<uint32_t>(width / 8);
    while (text[index] != '\0' && index < max_chars && index + 1 < sizeof(clipped))
    {
        clipped[index] = text[index];
        ++index;
    }
    clipped[index] = '\0';
    task_api->gui->draw_text(clipped, x, y, color);
}

static void draw_task_manager(napp_window* window)
{
    if (window == nullptr || task_api == nullptr || task_api->gui == nullptr || task_api->abi_version < 10 || task_api->get_processes == nullptr)
    {
        return;
    }

    update_theme();
    const int content_y = window->pos_y + window->title_height;
    const int content_height = window->height - window->title_height;
    if (content_height <= 0 || window->width <= 0)
    {
        return;
    }

    task_api->gui->fill_block(window->pos_x, content_y, color_background, window->width, content_height);
    task_api->gui->fill_block(window->pos_x + 12, content_y + 10, color_panel, window->width - 24, content_height - 22);
    const int table_x = window->pos_x + 24;
    const int table_width = window->width - 48;
    draw_text("PROCESS MANAGER", table_x, content_y + 22, table_width, color_accent);
    draw_text("Logical system services and application processes", table_x, content_y + 42, table_width, color_muted);

    napp_process_info processes[NAPP_MAX_PROCESSES]{};
    const uint32_t count = task_api->get_processes(processes, NAPP_MAX_PROCESSES);
    uint32_t running = 0;
    for (uint32_t index = 0; index < count; ++index)
    {
        if (processes[index].state == NAPP_PROCESS_RUNNING)
        {
            ++running;
        }
    }

    char summary[64] = "Processes: ";
    uint32_t summary_length = 11;
    char number[12];
    append_number(number, sizeof(number), count);
    for (uint32_t index = 0; number[index] != '\0' && summary_length + 1 < sizeof(summary); ++index)
    {
        summary[summary_length++] = number[index];
    }
    const char running_label[] = "  Running: ";
    for (uint32_t index = 0; running_label[index] != '\0' && summary_length + 1 < sizeof(summary); ++index)
    {
        summary[summary_length++] = running_label[index];
    }
    append_number(number, sizeof(number), running);
    for (uint32_t index = 0; number[index] != '\0' && summary_length + 1 < sizeof(summary); ++index)
    {
        summary[summary_length++] = number[index];
    }
    summary[summary_length] = '\0';
    draw_text(summary, table_x, content_y + 62, table_width, color_text);

    const int table_y = content_y + 88;
    task_api->gui->fill_block(table_x, table_y, color_header, table_width, 22);
    draw_text("PID", table_x + 8, table_y + 7, 42, color_muted);
    draw_text("NAME", table_x + 52, table_y + 7, table_width - 250, color_muted);
    draw_text("TYPE", table_x + table_width - 180, table_y + 7, 72, color_muted);
    draw_text("STATE", table_x + table_width - 105, table_y + 7, 96, color_muted);

    const uint32_t available = content_height > 135 ? static_cast<uint32_t>(content_height - 135) / 25 : 1;
    visible_rows = available < 12 ? available : 12;
    if (process_scroll + visible_rows > count)
    {
        process_scroll = count > visible_rows ? count - visible_rows : 0;
    }

    for (uint32_t row = 0; row < visible_rows && process_scroll + row < count; ++row)
    {
        const napp_process_info& process = processes[process_scroll + row];
        const int row_y = table_y + 22 + static_cast<int>(row * 25);
        if ((row & 1) == 0)
        {
            task_api->gui->fill_block(table_x, row_y, color_panel, table_width, 25);
        }
        append_number(number, sizeof(number), process.pid);
        draw_text(number, table_x + 8, row_y + 8, 42, color_text);
        draw_text(process.name, table_x + 52, row_y + 8, table_width - 250, color_text);
        draw_text(process_type_name(process.type), table_x + table_width - 180, row_y + 8, 72, color_muted);
        const bool is_running = process.state == NAPP_PROCESS_RUNNING;
        draw_text(is_running ? "RUNNING" : "EXITED", table_x + table_width - 105, row_y + 8, 96, is_running ? color_accent : color_red);
    }

    draw_text("J/K or arrows: scroll  |  F5: reset", table_x, content_y + content_height - 24, table_width, color_muted);
}

static void task_manager_key(napp_window*, char key)
{
    if ((key == 'j' || key == 's' || key == NAPP_KEY_DOWN || key == 0x0C) &&
        process_scroll + visible_rows < NAPP_MAX_PROCESSES)
    {
        ++process_scroll;
    }
    else if ((key == 'k' || key == 'w' || key == NAPP_KEY_UP || key == 0x0B) &&
             process_scroll > 0)
    {
        --process_scroll;
    }
    else if (key == NAPP_KEY_F5)
    {
        process_scroll = 0;
    }
}

int _start(const napp_api* api)
{
    if (api == nullptr || api->abi_version < 10 || api->get_processes == nullptr || api->gui == nullptr || api->gui->open_window == nullptr || api->gui->fill_block == nullptr || api->gui->draw_text == nullptr)
    {
        return 1;
    }

    task_api = api;
    process_scroll = 0;
    const napp_window_config config =
    {
        "Task Manager", 560, 370, true, true, nullptr,
        draw_task_manager, task_manager_key, nullptr, nullptr,
        nullptr, 0, nullptr, nullptr, false
    };
    return api->gui->open_window(&config) ? 0 : 1;
}
