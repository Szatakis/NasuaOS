#include "gui.hpp"

#include "./icons/icons.hpp"
#include "drivers/gpu/driver.hpp"
#include "drivers/memory/driver.hpp"
#include "drivers/keyboard/driver.hpp"
#include "drivers/mouse/driver.hpp"
#include "drivers/disk/driver.hpp"
#include "drivers/timer/driver.hpp"
#include "drivers/uart/driver.hpp"
#include "./vars/colors.hpp"
#include "system/applications/napp/napp.hpp"
#include "system/authentication/authentication.hpp"
#include "system/filesystem/clawfs/clawfs.hpp"
#include "system/sysfunc/notification_manager/notification_manager.hpp"
#include "system/sysfunc/logger/logger.hpp"
#include "libs/libc/libc.hpp"

static constexpr uint32_t DESKTOP_ENTRY_COUNT = 12;
static constexpr uint64_t DESKTOP_REFRESH_TICKS = 100;
static constexpr int DESKTOP_ICON_COLUMNS = 5;
static constexpr int DESKTOP_ICON_WIDTH = 112;
static constexpr int DESKTOP_ICON_HEIGHT = 104;
static constexpr int DESKTOP_ICON_TOP = 160;
static constexpr int DESKTOP_MENU_ROW_HEIGHT = 22;
static constexpr int NOTIFICATION_PANEL_WIDTH = 400;
static constexpr int NOTIFICATION_PANEL_HEIGHT = 340;
static constexpr int NOTIFICATION_PANEL_MARGIN = 8;
static constexpr int NOTIFICATION_PANEL_HEADER_HEIGHT = 34;
static constexpr int NOTIFICATION_PANEL_FOOTER_HEIGHT = 40;
static constexpr int NOTIFICATION_PANEL_BUTTON_WIDTH = 100;
static constexpr int NOTIFICATION_PANEL_BUTTON_HEIGHT = 26;
static constexpr int NOTIFICATION_PANEL_BUTTON_GAP = 4;
static constexpr int NOTIFICATION_PANEL_BUTTON_COUNT = 7;
static constexpr int NOTIFICATION_PANEL_ITEM_HEIGHT = 50;
static constexpr int NOTIFICATION_PANEL_SCROLLBAR_WIDTH = 8;
static constexpr int NOTIFICATION_PANEL_CLOCK_CLICK_WIDTH = 120;
static constexpr int MEDIA_POPUP_WIDTH = 250;
static constexpr int MEDIA_POPUP_HEIGHT = 122;
static constexpr int MEDIA_POPUP_MARGIN = 8;
static constexpr int MEDIA_BUTTON_WIDTH = 56;
static constexpr int MEDIA_BUTTON_HEIGHT = 24;
static constexpr int MEDIA_BUTTON_GAP = 10;
static constexpr int VOLUME_PANEL_WIDTH = 56;
static constexpr int VOLUME_PANEL_GAP = 10;
static constexpr int VOLUME_PANEL_HEIGHT = 122;
static constexpr int VOLUME_TRACK_WIDTH = 10;
static constexpr int VOLUME_TRACK_TOP = 36;
static constexpr int VOLUME_TRACK_BOTTOM = 92;
static constexpr uint64_t MEDIA_POPUP_TIMEOUT_TICKS = 500;

enum desktop_prompt_kind
{
    DESKTOP_PROMPT_NONE,
    DESKTOP_PROMPT_NEW_FILE,
    DESKTOP_PROMPT_NEW_FOLDER,
    DESKTOP_PROMPT_RENAME,
    DESKTOP_PROMPT_DELETE
};

static CLAWFSEntry desktop_entries[DESKTOP_ENTRY_COUNT];
static uint32_t desktop_entry_count = 0;
static char desktop_directory[256] = {};
static char desktop_selected_path[256] = {};
static char desktop_prompt_text[28] = {};
static char desktop_prompt_target_name[28] = {};
static char desktop_status[96] = {};
static int desktop_selected_entry = -1;
static uint32_t desktop_prompt_target_type = CLAWFS_FILE;
static int desktop_menu_x = 0;
static int desktop_menu_y = 0;
static int desktop_menu_submenu = 0;
static int desktop_last_click_entry = -1;
static uint64_t desktop_last_click_tick = 0;
static uint64_t desktop_last_refresh_tick = 0;
static desktop_prompt_kind desktop_prompt = DESKTOP_PROMPT_NONE;
static bool desktop_menu_open = false;
static bool desktop_properties_open = false;
static bool notification_panel_open = false;
static int notification_panel_volume = 60;
static bool notification_panel_muted = false;
static bool notification_panel_wifi = false;
static bool notification_panel_bluetooth = false;
static int notification_panel_scroll = 0;
static bool media_popup_open = false;
static bool media_playing = false;
static uint64_t media_popup_active_tick = 0;

static bool desktop_build_path(char* output, size_t capacity, const char* parent, const char* name)
{
    if (output == nullptr || parent == nullptr || name == nullptr || capacity == 0)
    {
        return false;
    }

    const size_t parent_length = strlen(parent);
    const size_t name_length = strlen(name);
    const bool needs_separator = parent_length > 0 && parent[parent_length - 1] != '/';
    const size_t required = parent_length + (needs_separator ? 1 : 0) + name_length + 1;
    if (required > capacity)
    {
        return false;
    }

    strcpy(output, parent);
    if (needs_separator)
    {
        strcat(output, "/");
    }
    strcat(output, name);
    return true;
}

static bool desktop_build_parent_path(char* output, size_t capacity, const char* path)
{
    if (output == nullptr || path == nullptr || path[0] != '/')
    {
        return false;
    }

    size_t length = strlen(path);
    while (length > 1 && path[length - 1] == '/')
    {
        --length;
    }
    size_t separator = length;
    while (separator > 0 && path[separator - 1] != '/')
    {
        --separator;
    }
    if (separator == 0 || separator > capacity)
    {
        return false;
    }
    if (separator == 1)
    {
        strcpy(output, "/");
        return true;
    }
    for (size_t index = 0; index < separator - 1; ++index)
    {
        output[index] = path[index];
    }
    output[separator - 1] = '\0';
    return true;
}

static bool desktop_valid_name(const char* name)
{
    if (name == nullptr || name[0] == '\0' || strlen(name) >= sizeof(desktop_prompt_text) ||
        strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
    {
        return false;
    }

    for (size_t index = 0; name[index] != '\0'; ++index)
    {
        if (name[index] == '/' || name[index] == '\\')
        {
            return false;
        }
    }
    return true;
}

static bool desktop_entry_name_valid(const char* name)
{
    if (name == nullptr)
    {
        return false;
    }
    bool terminated = false;
    for (size_t index = 0; index < sizeof(CLAWFSEntry::name); ++index)
    {
        if (name[index] == '\0')
        {
            terminated = true;
            break;
        }
    }
    return terminated && desktop_valid_name(name);
}

static void desktop_refresh_entries(bool force)
{
    const char* username = auth_current_username();
    if (username == nullptr)
    {
        desktop_entry_count = 0;
        desktop_directory[0] = '\0';
        return;
    }

    char home_path[256];
    char path[256];
    if (!desktop_build_path(home_path, sizeof(home_path), "/home", username) ||
        !desktop_build_path(path, sizeof(path), home_path, "desktop"))
    {
        desktop_entry_count = 0;
        return;
    }

    const uint64_t ticks = Timer::pit_get_ticks();
    const bool directory_changed = strcmp(path, desktop_directory) != 0;
    if (directory_changed)
    {
        desktop_selected_entry = -1;
        desktop_selected_path[0] = '\0';
        desktop_last_click_entry = -1;
        desktop_menu_open = false;
        desktop_prompt = DESKTOP_PROMPT_NONE;
        desktop_properties_open = false;
    }
    if (!force && strcmp(path, desktop_directory) == 0 &&
        ticks - desktop_last_refresh_tick < DESKTOP_REFRESH_TICKS)
    {
        return;
    }

    strcpy(desktop_directory, path);
    desktop_last_refresh_tick = ticks;
    desktop_entry_count = 0;
    if (!auth_check_path_permission(home_path, false))
    {
        return;
    }

    const uint32_t home_sector = get_sector_by_path(home_path);
    if (home_sector == 0)
    {
        return;
    }

    CLAWFSEntry desktop_directory_entry;
    uint32_t directory_sector = find_entry_in_dir(home_sector, "desktop", &desktop_directory_entry);
    if (directory_sector == 0)
    {
        if (!auth_check_path_permission(home_path, true))
        {
            return;
        }
        clawfs_mkdir(home_path, "desktop");
        directory_sector = find_entry_in_dir(home_sector, "desktop", &desktop_directory_entry);
    }
    if (directory_sector == 0 || desktop_directory_entry.type != CLAWFS_DIRECTORY ||
        !auth_check_path_permission(desktop_directory, false))
    {
        return;
    }
    directory_sector = desktop_directory_entry.data_sector;
    uint8_t buffer[512];
    if (!Disk::read_sector(directory_sector, buffer))
    {
        return;
    }

    const CLAWFSEntry* entries = reinterpret_cast<const CLAWFSEntry*>(buffer);
    for (uint32_t index = 0; index < DESKTOP_ENTRY_COUNT; ++index)
    {
        if ((entries[index].type != CLAWFS_FILE && entries[index].type != CLAWFS_DIRECTORY) ||
            !desktop_entry_name_valid(entries[index].name))
        {
            continue;
        }

        char entry_path[256];
        if (!desktop_build_path(entry_path, sizeof(entry_path), desktop_directory, entries[index].name) ||
            !auth_check_path_permission(entry_path, false))
        {
            continue;
        }

        desktop_entries[desktop_entry_count++] = entries[index];
    }

    if (desktop_selected_entry >= static_cast<int>(desktop_entry_count))
    {
        desktop_selected_entry = -1;
        desktop_selected_path[0] = '\0';
    }
}

static void desktop_set_status(const char* message)
{
    if (message == nullptr)
    {
        desktop_status[0] = '\0';
        return;
    }
    size_t index = 0;
    while (message[index] != '\0' && index + 1 < sizeof(desktop_status))
    {
        desktop_status[index] = message[index];
        ++index;
    }
    desktop_status[index] = '\0';
}

static void desktop_open_selected(bool with_file_explorer)
{
    if (desktop_selected_path[0] == '\0' || desktop_selected_entry < 0 ||
        desktop_selected_entry >= static_cast<int>(desktop_entry_count))
    {
        return;
    }

    const int type = desktop_entries[desktop_selected_entry].type == CLAWFS_DIRECTORY
        ? CLAWFS_DIRECTORY
        : CLAWFS_FILE;

    bool started = false;
    if (type == CLAWFS_DIRECTORY)
    {
        started = napp_open_directory_in_file_explorer(desktop_selected_path);
    }
    else if (with_file_explorer)
    {
        char parent[256];
        started = desktop_build_parent_path(parent, sizeof(parent), desktop_selected_path) &&
            napp_open_directory_in_file_explorer(parent);
    }
    else
    {
        started = napp_open_file_in_suaedit(desktop_selected_path);
    }

    desktop_set_status(started ? "Opened" : "Could not open this item");
    desktop_menu_open = false;
    desktop_menu_submenu = 0;
}

static void desktop_start_prompt(desktop_prompt_kind kind)
{
    desktop_prompt = kind;
    desktop_prompt_text[0] = '\0';
    desktop_prompt_target_name[0] = '\0';
    if ((kind == DESKTOP_PROMPT_RENAME || kind == DESKTOP_PROMPT_DELETE) &&
        desktop_selected_entry >= 0 &&
        desktop_selected_entry < static_cast<int>(desktop_entry_count))
    {
        strcpy(desktop_prompt_target_name, desktop_entries[desktop_selected_entry].name);
        desktop_prompt_target_type = desktop_entries[desktop_selected_entry].type;
    }
    desktop_menu_open = false;
    desktop_menu_submenu = 0;
    desktop_properties_open = false;
}

static bool desktop_directory_is_full()
{
    if (!auth_check_path_permission(desktop_directory, true))
    {
        return false;
    }

    const uint32_t directory_sector = get_sector_by_path(desktop_directory);
    uint8_t buffer[512];
    if (directory_sector == 0 || !Disk::read_sector(directory_sector, buffer))
    {
        return false;
    }

    const CLAWFSEntry* entries = reinterpret_cast<const CLAWFSEntry*>(buffer);
    for (uint32_t index = 0; index < DESKTOP_ENTRY_COUNT; ++index)
    {
        if (entries[index].name[0] == '\0')
        {
            return false;
        }
    }
    return true;
}

static void desktop_report_directory_full()
{
    desktop_prompt = DESKTOP_PROMPT_NONE;
    desktop_refresh_entries(true);
    if (napp_print_to_terminal("Directory is full!\n"))
    {
        desktop_set_status(nullptr);
    }
    else
    {
        desktop_set_status("Directory is full; could not open Terminal");
    }
}

static void desktop_finish_prompt()
{
    if (desktop_prompt == DESKTOP_PROMPT_DELETE)
    {
        desktop_prompt = DESKTOP_PROMPT_NONE;
        if (desktop_prompt_text[0] == 'y' || desktop_prompt_text[0] == 'Y')
        {
            if (desktop_prompt_target_name[0] != '\0')
            {
                char deleted_path[256];
                desktop_build_path(deleted_path, sizeof(deleted_path),
                                   desktop_directory, desktop_prompt_target_name);
                clawfs_rm(desktop_directory, desktop_prompt_target_name, desktop_prompt_target_type);
                desktop_refresh_entries(true);
                desktop_set_status(get_sector_by_path(deleted_path) == 0
                    ? "Deleted" : "Delete failed; check permissions or folder contents");
            }
        }
        else
        {
            desktop_set_status("Delete cancelled");
        }
        return;
    }

    if (desktop_prompt_text[0] == '\0')
    {
        desktop_prompt = DESKTOP_PROMPT_NONE;
        return;
    }

    if (!desktop_valid_name(desktop_prompt_text))
    {
        desktop_set_status("Invalid name (use 1-27 characters)");
        return;
    }

    bool succeeded = false;
    if (desktop_prompt == DESKTOP_PROMPT_NEW_FILE)
    {
        char target[256];
        if (!desktop_build_path(target, sizeof(target), desktop_directory, desktop_prompt_text) ||
            get_sector_by_path(target) != 0)
        {
            desktop_set_status("Name already exists or path is too long");
        }
        else
        {
            if (desktop_directory_is_full())
            {
                desktop_report_directory_full();
                return;
            }
            clawfs_create_file_in(desktop_directory, desktop_prompt_text);
            succeeded = get_sector_by_path(target) != 0;
        }
    }
    else if (desktop_prompt == DESKTOP_PROMPT_NEW_FOLDER)
    {
        char target[256];
        if (!desktop_build_path(target, sizeof(target), desktop_directory, desktop_prompt_text) ||
            get_sector_by_path(target) != 0)
        {
            desktop_set_status("Name already exists or path is too long");
        }
        else
        {
            if (desktop_directory_is_full())
            {
                desktop_report_directory_full();
                return;
            }
            clawfs_mkdir(desktop_directory, desktop_prompt_text);
            succeeded = get_sector_by_path(target) != 0;
        }
    }
    else if (desktop_prompt == DESKTOP_PROMPT_RENAME && desktop_prompt_target_name[0] != '\0')
    {
        succeeded = clawfs_rename(desktop_directory,
                                  desktop_prompt_target_name,
                                  desktop_prompt_text,
                                  desktop_prompt_target_type);
        if (succeeded)
        {
            desktop_build_path(desktop_selected_path, sizeof(desktop_selected_path),
                               desktop_directory, desktop_prompt_text);
        }
    }

    desktop_prompt = DESKTOP_PROMPT_NONE;
    desktop_refresh_entries(true);
    if (succeeded)
    {
        desktop_set_status("Operation completed");
    }
    else if (desktop_status[0] == '\0')
    {
        desktop_set_status("Operation failed; check permissions or available space");
    }
}

static const char* desktop_menu_item(int index)
{
    static const char* const item_menu[] = {
        "Open", "Open with...", "New...", "Rename", "Delete", "Properties"
    };
    static const char* const blank_menu[] = { "New..." };
    static const char* const new_menu[] = { "File", "Folder" };
    static const char* const open_with_menu[] = { "SuaEdit", "File Explorer" };

    if (desktop_menu_submenu == 1)
    {
        return index >= 0 && index < 2 ? new_menu[index] : nullptr;
    }
    if (desktop_menu_submenu == 2)
    {
        if (desktop_selected_entry >= 0 &&
            desktop_entries[desktop_selected_entry].type == CLAWFS_DIRECTORY)
        {
            return index == 0 ? open_with_menu[1] : nullptr;
        }
        return index >= 0 && index < 2 ? open_with_menu[index] : nullptr;
    }
    if (desktop_selected_entry < 0)
    {
        return index == 0 ? blank_menu[0] : nullptr;
    }
    return index >= 0 && index < 6 ? item_menu[index] : nullptr;
}

static int desktop_menu_item_count()
{
    if (desktop_menu_submenu == 1)
    {
        return 2;
    }
    if (desktop_menu_submenu == 2)
    {
        return desktop_selected_entry >= 0 &&
            desktop_entries[desktop_selected_entry].type == CLAWFS_DIRECTORY ? 1 : 2;
    }
    return desktop_selected_entry < 0 ? 1 : 6;
}

static int desktop_icon_x(int index)
{
    return 24 + (index % DESKTOP_ICON_COLUMNS) * DESKTOP_ICON_WIDTH;
}

static int desktop_icon_y(int index)
{
    return DESKTOP_ICON_TOP +
        (index / DESKTOP_ICON_COLUMNS) * DESKTOP_ICON_HEIGHT;
}

static int desktop_entry_at(int x, int y)
{
    for (uint32_t index = 0; index < desktop_entry_count; ++index)
    {
        const int icon_x = desktop_icon_x(static_cast<int>(index));
        const int icon_y = desktop_icon_y(static_cast<int>(index));
        if (x >= icon_x && x < icon_x + 88 && y >= icon_y && y < icon_y + 88)
        {
            return static_cast<int>(index);
        }
    }
    return -1;
}

bool last_start_hover = false;

const int panel_width = 156;
static constexpr uint32_t START_MENU_MAX_WIDTH = 620;
static constexpr uint32_t START_MENU_MAX_HEIGHT = 400;
uint32_t menu_w = START_MENU_MAX_WIDTH;
uint32_t menu_h = START_MENU_MAX_HEIGHT;
uint32_t menu_x = 0;
uint32_t menu_y = 0;

extern bool start_hover;

static uint32_t start_menu_width()
{
    const uint32_t responsive_width = Gpu::fb->width / 2;
    return responsive_width < START_MENU_MAX_WIDTH
        ? responsive_width
        : START_MENU_MAX_WIDTH;
}

static void update_start_menu_size()
{
    menu_w = start_menu_width();
    const uint32_t available_height = Gpu::fb->height > bar_h_scaled
        ? Gpu::fb->height - bar_h_scaled
        : 0;
    menu_h = available_height < START_MENU_MAX_HEIGHT
        ? available_height
        : START_MENU_MAX_HEIGHT;
    menu_x = 0;
    menu_y = available_height - menu_h;
}

void draw_start_menu_f(int x, int y, int w, int h)
{
    Gpu::draw_rect(x, y, x + w, y + h, COLOR_NASUA_START_MENU);
    Gpu::draw_rect(x, y, x + panel_width, y + h, COLOR_NASUA_START_MENU_P);

    draw_start_menu_contents(x, y, w, h);
}

void draw_start_menu() 
{
    if (!Gpu::fb || !menu_start_open) 
    {
        return;
    }

    update_start_menu_size();

    draw_start_menu_f(menu_x, menu_y, menu_w, menu_h);
}

void open_start_menu() 
{
    if (!Gpu::fb) 
    {
        return;
    }

    update_start_menu_size();
    desktop_dismiss_overlays();
    menu_start_open = true;
    reset_start_menu_navigation();
}

void close_start_menu() 
{
    menu_start_open = false;
}

void update_gui_state(int mouse_x, int mouse_y) 
{
    if (is_mouse_over_start(mouse_x, mouse_y)) 
    {
        start_hover = true;
    }
    else 
    {
        start_hover = false;
    }
}

void update_windows_gui() 
{
    Gpu::Window_Manager::update_windows_positions(Mouse::x, Mouse::y);
    Gpu::Window_Manager::draw_windows(); 
}

void draw_desktop_icons()
{
    if (Gpu::fb == nullptr || auth_current_username() == nullptr)
    {
        return;
    }

    desktop_refresh_entries(false);
    for (uint32_t index = 0; index < desktop_entry_count; ++index)
    {
        const int x = desktop_icon_x(static_cast<int>(index));
        const int y = desktop_icon_y(static_cast<int>(index));
        if (static_cast<int>(index) == desktop_selected_entry)
        {
            Gpu::fill_block(x, y, 0x605B86D6, 88, 82);
        }

        if (desktop_entries[index].type == CLAWFS_DIRECTORY)
        {
            Gpu::fill_block(x + 18, y + 14, 0xFFE5B84B, 26, 8);
            Gpu::fill_block(x + 12, y + 20, 0xFFFFD66E, 42, 26);
            Gpu::fill_block(x + 12, y + 20, 0xFFF0B943, 42, 3);
        }
        else
        {
            Gpu::fill_block(x + 19, y + 10, 0xFFF2F4F8, 30, 39);
            Gpu::fill_block(x + 19, y + 10, 0xFFB7C4D5, 30, 3);
            Gpu::fill_block(x + 24, y + 22, 0xFF75869B, 19, 2);
            Gpu::fill_block(x + 24, y + 28, 0xFF75869B, 19, 2);
            Gpu::fill_block(x + 24, y + 34, 0xFF75869B, 15, 2);
        }
        Gpu::print_at8_clipped(desktop_entries[index].name, x - 10, y + 60,
                               0xFFFFFFFF, x - 14, x + 96);
    }
}

static void notification_panel_rect(int* x, int* y)
{
    *x = static_cast<int>(Gpu::fb->width) - NOTIFICATION_PANEL_WIDTH - NOTIFICATION_PANEL_MARGIN;
    *y = static_cast<int>(Gpu::fb->height) - static_cast<int>(bar_h_scaled) -
        NOTIFICATION_PANEL_HEIGHT - NOTIFICATION_PANEL_MARGIN;
}

static void draw_notification_panel_button(int x, int y, int width, const char* label, bool accent)
{
    const bool hover = Mouse::x >= x && Mouse::x < x + width &&
        Mouse::y >= y && Mouse::y < y + NOTIFICATION_PANEL_BUTTON_HEIGHT;
    const uint32_t background = accent
        ? (hover ? 0xFF7EC2D6 : COLOR_BLUE)
        : (hover ? COLOR_BUTTON_FACE : COLOR_NASUA_DARK);
    const uint32_t border = accent ? COLOR_BLUE : COLOR_BUTTON_HL;
    const uint32_t text_color = accent ? COLOR_WHITE : COLOR_LIGHT_GRAY;

    Gpu::fill_block(x, y, background, width, NOTIFICATION_PANEL_BUTTON_HEIGHT);
    Gpu::draw_rect(x, y, x + width, y + NOTIFICATION_PANEL_BUTTON_HEIGHT, border);
    const size_t text_x = static_cast<size_t>(x) + 10;
    Gpu::print_at8_clipped(label, text_x,
                           static_cast<size_t>(y) + (NOTIFICATION_PANEL_BUTTON_HEIGHT - 8) / 2,
                           text_color, text_x, static_cast<size_t>(x + width) - 8);
}

static void notification_panel_list_geometry(int* list_x, int* item_width,
                                             int* list_top, int* list_bottom)
{
    int panel_x = 0;
    int panel_y = 0;
    notification_panel_rect(&panel_x, &panel_y);
    const int divider_x = panel_x + NOTIFICATION_PANEL_BUTTON_WIDTH + 24;
    *list_x = divider_x + 10;
    *item_width = panel_x + NOTIFICATION_PANEL_WIDTH - 8 -
        NOTIFICATION_PANEL_SCROLLBAR_WIDTH - 4 - *list_x;
    *list_top = panel_y + NOTIFICATION_PANEL_HEADER_HEIGHT + 8;
    *list_bottom = panel_y + NOTIFICATION_PANEL_HEIGHT - NOTIFICATION_PANEL_FOOTER_HEIGHT - 6;
}

static int notification_panel_visible_rows()
{
    if (Gpu::fb == nullptr)
    {
        return 0;
    }
    const int list_height = NOTIFICATION_PANEL_HEIGHT - NOTIFICATION_PANEL_FOOTER_HEIGHT - 6 -
        NOTIFICATION_PANEL_HEADER_HEIGHT - 8;
    return list_height / NOTIFICATION_PANEL_ITEM_HEIGHT;
}

static void draw_notification_panel()
{
    if (!notification_panel_open || Gpu::fb == nullptr)
    {
        return;
    }

    int panel_x = 0;
    int panel_y = 0;
    notification_panel_rect(&panel_x, &panel_y);
    const int panel_w = NOTIFICATION_PANEL_WIDTH;
    const int panel_h = NOTIFICATION_PANEL_HEIGHT;

    Gpu::fill_block(panel_x, panel_y, COLOR_NASUA_START_MENU, panel_w, panel_h);
    Gpu::draw_rect(panel_x, panel_y, panel_x + panel_w, panel_y + panel_h, COLOR_BORDER);
    Gpu::draw_rect(panel_x, panel_y, panel_x + panel_w,
                   panel_y + NOTIFICATION_PANEL_HEADER_HEIGHT, COLOR_NASUA_DARK);
    Gpu::print_at8("Notifications", panel_x + 12, panel_y + 12, COLOR_WHITE);

    const int button_x = panel_x + 8;
    int button_y = panel_y + NOTIFICATION_PANEL_HEADER_HEIGHT + 10;

    char wifi_label[16] = {};
    char bt_label[16] = {};
    char dark_label[20] = {};
    strcpy(wifi_label, notification_panel_wifi ? "Wi-Fi: ON" : "Wi-Fi: OFF");
    strcpy(bt_label, notification_panel_bluetooth ? "BT: ON" : "BT: OFF");
    strcpy(dark_label, desktop_dark_mode ? "Dark mode: ON" : "Dark mode: OFF");
    const char* button_labels[NOTIFICATION_PANEL_BUTTON_COUNT] = {
        "VOL +", "VOL -",
        notification_panel_muted ? "Unmute" : "Mute",
        wifi_label, bt_label, dark_label, "Settings"
    };
    for (int index = 0; index < NOTIFICATION_PANEL_BUTTON_COUNT; ++index)
    {
        const bool accent = (index == 2 && notification_panel_muted) ||
            (index == 3 && notification_panel_wifi) ||
            (index == 4 && notification_panel_bluetooth) ||
            (index == 5 && desktop_dark_mode);
        draw_notification_panel_button(button_x, button_y, NOTIFICATION_PANEL_BUTTON_WIDTH,
                                       button_labels[index], accent);
        button_y += NOTIFICATION_PANEL_BUTTON_HEIGHT + NOTIFICATION_PANEL_BUTTON_GAP;
    }

    const int divider_x = panel_x + NOTIFICATION_PANEL_BUTTON_WIDTH + 24;
    Gpu::fill_block(divider_x, panel_y + NOTIFICATION_PANEL_HEADER_HEIGHT,
                    COLOR_BUTTON_HL, 2,
                    panel_h - NOTIFICATION_PANEL_HEADER_HEIGHT - NOTIFICATION_PANEL_FOOTER_HEIGHT);

    int list_x = 0;
    int item_width = 0;
    int list_top = 0;
    int list_bottom = 0;
    notification_panel_list_geometry(&list_x, &item_width, &list_top, &list_bottom);

    const int visible_rows = notification_panel_visible_rows();
    const int max_scroll = notification_count > visible_rows
        ? notification_count - visible_rows
        : 0;
    if (notification_panel_scroll > max_scroll)
    {
        notification_panel_scroll = max_scroll;
    }
    if (notification_panel_scroll < 0)
    {
        notification_panel_scroll = 0;
    }

    if (notification_count <= 0)
    {
        Gpu::print_at8_clipped("No notifications", list_x + 6, list_top + 16, COLOR_GRAY,
                               list_x, list_x + item_width);
    }
    else
    {
        int row_y = list_top;
        int shown = 0;
        for (int index = notification_panel_scroll;
             index < notification_count && shown < visible_rows; ++index, ++shown)
        {
            const Notification* notification = notification_get(index);
            if (notification == nullptr)
            {
                break;
            }
            Gpu::fill_block(list_x, row_y, COLOR_NASUA_DARK, item_width,
                            NOTIFICATION_PANEL_ITEM_HEIGHT - 4);
            Gpu::draw_rect(list_x, row_y, list_x + item_width,
                           row_y + NOTIFICATION_PANEL_ITEM_HEIGHT - 4, COLOR_BUTTON_HL);
            Gpu::print_at8_clipped(notification->title,
                                   static_cast<size_t>(list_x + 8),
                                   static_cast<size_t>(row_y + 8), COLOR_WHITE,
                                   static_cast<size_t>(list_x + 6),
                                   static_cast<size_t>(list_x + item_width - 6));
            Gpu::print_at8_clipped(notification->text,
                                   static_cast<size_t>(list_x + 8),
                                   static_cast<size_t>(row_y + 26), COLOR_LIGHT_GRAY,
                                   static_cast<size_t>(list_x + 6),
                                   static_cast<size_t>(list_x + item_width - 6));
            row_y += NOTIFICATION_PANEL_ITEM_HEIGHT;
        }
    }

    if (max_scroll > 0)
    {
        const int scrollbar_x = panel_x + panel_w - 8 - NOTIFICATION_PANEL_SCROLLBAR_WIDTH;
        const int track_height = list_bottom - list_top;
        Gpu::fill_block(scrollbar_x, list_top, COLOR_NASUA_DARK,
                        NOTIFICATION_PANEL_SCROLLBAR_WIDTH, track_height);
        const int thumb_height = (track_height * visible_rows) / notification_count;
        const int clamped_thumb = thumb_height < 16 ? 16 : thumb_height;
        const int thumb_travel = track_height - clamped_thumb;
        const int thumb_y = list_top + thumb_travel * notification_panel_scroll / max_scroll;
        Gpu::fill_block(scrollbar_x, thumb_y, COLOR_BLUE,
                        NOTIFICATION_PANEL_SCROLLBAR_WIDTH, clamped_thumb);
    }

    const int footer_y = panel_y + panel_h - NOTIFICATION_PANEL_FOOTER_HEIGHT;
    Gpu::draw_rect(panel_x, footer_y, panel_x + panel_w, panel_y + panel_h, COLOR_NASUA_DARK);
    char count_text[24] = {};
    int count_pos = 0;
    int value = notification_count;
    char digits[8];
    int digit_count = 0;
    do
    {
        digits[digit_count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    while (digit_count > 0)
    {
        count_text[count_pos++] = digits[--digit_count];
    }
    strcpy(count_text + count_pos, notification_count == 1 ? " notification" : " notifications");
    Gpu::print_at8_clipped(count_text, panel_x + 12,
                           footer_y + (NOTIFICATION_PANEL_FOOTER_HEIGHT - 8) / 2,
                           COLOR_GRAY, panel_x + 8, panel_x + panel_w - 100);

    const int clear_width = 88;
    const int clear_x = panel_x + panel_w - 8 - clear_width;
    draw_notification_panel_button(clear_x, footer_y + 5, clear_width,
                                   "Clear all", notification_count > 0);
}

static void media_popup_rect(int* x, int* y)
{
    *x = static_cast<int>(Gpu::fb->width) - MEDIA_POPUP_WIDTH - MEDIA_POPUP_MARGIN;
    *y = MEDIA_POPUP_MARGIN;
}

static void media_popup_transport_geometry(int* prev_x, int* play_x, int* next_x, int* y)
{
    int popup_x = 0;
    int popup_y = 0;
    media_popup_rect(&popup_x, &popup_y);
    const int row_width = MEDIA_BUTTON_WIDTH * 3 + MEDIA_BUTTON_GAP * 2;
    const int start_x = popup_x + 10 + (MEDIA_POPUP_WIDTH - 20 - row_width) / 2;
    *prev_x = start_x;
    *play_x = start_x + MEDIA_BUTTON_WIDTH + MEDIA_BUTTON_GAP;
    *next_x = *play_x + MEDIA_BUTTON_WIDTH + MEDIA_BUTTON_GAP;
    *y = popup_y + 56;
}

static void volume_panel_rect(int* x, int* y)
{
    int media_x = 0;
    int media_y = 0;
    media_popup_rect(&media_x, &media_y);
    *x = media_x - VOLUME_PANEL_WIDTH - VOLUME_PANEL_GAP;
    *y = media_y;
}

static void volume_panel_track_geometry(int* x, int* top, int* bottom)
{
    int panel_x = 0;
    int panel_y = 0;
    volume_panel_rect(&panel_x, &panel_y);
    *x = panel_x + (VOLUME_PANEL_WIDTH - VOLUME_TRACK_WIDTH) / 2;
    *top = panel_y + VOLUME_TRACK_TOP;
    *bottom = panel_y + VOLUME_TRACK_BOTTOM;
}

static void draw_volume_panel()
{
    int panel_x = 0;
    int panel_y = 0;
    volume_panel_rect(&panel_x, &panel_y);

    Gpu::fill_block(panel_x, panel_y, COLOR_NASUA_START_MENU,
                    VOLUME_PANEL_WIDTH, VOLUME_PANEL_HEIGHT);
    Gpu::draw_rect(panel_x, panel_y, panel_x + VOLUME_PANEL_WIDTH,
                   panel_y + VOLUME_PANEL_HEIGHT, COLOR_BORDER);
    Gpu::draw_rect(panel_x, panel_y, panel_x + VOLUME_PANEL_WIDTH,
                   panel_y + NOTIFICATION_PANEL_HEADER_HEIGHT, COLOR_NASUA_DARK);
    Gpu::print_at8("VOL", panel_x + 8, panel_y + 12, COLOR_WHITE);

    int track_x = 0;
    int track_top = 0;
    int track_bottom = 0;
    volume_panel_track_geometry(&track_x, &track_top, &track_bottom);
    const int track_height = track_bottom - track_top;
    Gpu::fill_block(track_x, track_top, COLOR_BUTTON_HL,
                    VOLUME_TRACK_WIDTH, track_height);
    const int fill_height = notification_panel_muted
        ? 0
        : track_height * notification_panel_volume / 100;
    if (fill_height > 0)
    {
        Gpu::fill_block(track_x, track_bottom - fill_height, 0xFF9FB2C8,
                        VOLUME_TRACK_WIDTH, fill_height);
    }
    int thumb_y = track_bottom - fill_height - 3;
    if (thumb_y > track_bottom - 5)
    {
        thumb_y = track_bottom - 5;
    }
    if (thumb_y < track_top - 2)
    {
        thumb_y = track_top - 2;
    }
    Gpu::fill_block(track_x - 3, thumb_y, COLOR_WHITE,
                    VOLUME_TRACK_WIDTH + 6, 7);
    Gpu::draw_rect(track_x - 3, thumb_y, track_x + VOLUME_TRACK_WIDTH + 3,
                   thumb_y + 7, COLOR_BUTTON_HL);
    Gpu::draw_rect(track_x, track_top, track_x + VOLUME_TRACK_WIDTH, track_bottom,
                   COLOR_NASUA_DARKER);

    char percent_text[8] = {};
    if (notification_panel_muted)
    {
        strcpy(percent_text, "MUTE");
    }
    else if (notification_panel_volume >= 100)
    {
        strcpy(percent_text, "100%");
    }
    else if (notification_panel_volume < 10)
    {
        percent_text[0] = static_cast<char>('0' + notification_panel_volume);
        percent_text[1] = '%';
        percent_text[2] = '\0';
    }
    else
    {
        percent_text[0] = static_cast<char>('0' + notification_panel_volume / 10);
        percent_text[1] = static_cast<char>('0' + notification_panel_volume % 10);
        percent_text[2] = '%';
        percent_text[3] = '\0';
    }
    const size_t percent_x = static_cast<size_t>(track_x + VOLUME_TRACK_WIDTH / 2) -
        strlen(percent_text) * 2;
    Gpu::print_at8_clipped(percent_text, percent_x, track_bottom + 4,
                           COLOR_GRAY, panel_x + 2, panel_x + VOLUME_PANEL_WIDTH - 2);

    const int meter_x = panel_x + 6;
    const int meter_width = VOLUME_PANEL_WIDTH - 12;
    const int meter_y = track_bottom + 18;
    Gpu::fill_block(meter_x, meter_y, COLOR_NASUA_DARKER, meter_width, 4);
    const int meter_fill = notification_panel_muted
        ? 0
        : meter_width * notification_panel_volume / 100;
    if (meter_fill > 0)
    {
        Gpu::fill_block(meter_x, meter_y, 0xFF9FB2C8, meter_fill, 4);
    }
    Gpu::draw_rect(meter_x, meter_y, meter_x + meter_width, meter_y + 4,
                   COLOR_BUTTON_HL);
}

static void media_popup_show()
{
    media_popup_open = true;
    media_popup_active_tick = Timer::pit_get_ticks();
}

static void draw_media_popup_button(int x, int y, int width, const char* label)
{
    const bool hover = Mouse::x >= x && Mouse::x < x + width &&
        Mouse::y >= y && Mouse::y < y + MEDIA_BUTTON_HEIGHT;
    const uint32_t background = hover ? COLOR_BUTTON_FACE : COLOR_NASUA_DARK;
    Gpu::fill_block(x, y, background, width, MEDIA_BUTTON_HEIGHT);
    Gpu::draw_rect(x, y, x + width, y + MEDIA_BUTTON_HEIGHT, COLOR_BUTTON_HL);
    const size_t label_len = strlen(label);
    const size_t text_x = static_cast<size_t>(x) + (width - label_len * 5) / 2;
    Gpu::print_at8_clipped(label, text_x,
                           static_cast<size_t>(y) + (MEDIA_BUTTON_HEIGHT - 8) / 2,
                           COLOR_WHITE, static_cast<size_t>(x) + 2,
                           static_cast<size_t>(x + width) - 2);
}

static void draw_media_popup()
{
    if (!media_popup_open || Gpu::fb == nullptr)
    {
        return;
    }

    int popup_x = 0;
    int popup_y = 0;
    media_popup_rect(&popup_x, &popup_y);
    const int popup_w = MEDIA_POPUP_WIDTH;
    const int popup_h = MEDIA_POPUP_HEIGHT;

    const uint64_t now = Timer::pit_get_ticks();
    int vol_panel_x = 0;
    int vol_panel_y = 0;
    volume_panel_rect(&vol_panel_x, &vol_panel_y);
    const bool hovered =
        (Mouse::x >= popup_x && Mouse::x < popup_x + popup_w &&
         Mouse::y >= popup_y && Mouse::y < popup_y + popup_h) ||
        (Mouse::x >= vol_panel_x && Mouse::x < vol_panel_x + VOLUME_PANEL_WIDTH &&
         Mouse::y >= vol_panel_y && Mouse::y < vol_panel_y + VOLUME_PANEL_HEIGHT);
    if (hovered)
    {
        media_popup_active_tick = now;
    }
    else if (now - media_popup_active_tick > MEDIA_POPUP_TIMEOUT_TICKS)
    {
        media_popup_open = false;
        return;
    }

    Gpu::fill_block(popup_x, popup_y, COLOR_NASUA_START_MENU, popup_w, popup_h);
    Gpu::draw_rect(popup_x, popup_y, popup_x + popup_w, popup_y + popup_h, COLOR_BORDER);
    Gpu::draw_rect(popup_x, popup_y, popup_x + popup_w,
                   popup_y + NOTIFICATION_PANEL_HEADER_HEIGHT, COLOR_NASUA_DARK);
    Gpu::print_at8("MEDIA", popup_x + 10, popup_y + 12, COLOR_WHITE);

    Gpu::print_at8_clipped("Nothing playing", popup_x + 12, popup_y + 44,
                           media_playing ? COLOR_WHITE : COLOR_GRAY,
                           popup_x + 8, popup_x + popup_w - 8);

    int prev_x = 0;
    int play_x = 0;
    int next_x = 0;
    int transport_y = 0;
    media_popup_transport_geometry(&prev_x, &play_x, &next_x, &transport_y);
    draw_media_popup_button(prev_x, transport_y, MEDIA_BUTTON_WIDTH, "|<");
    draw_media_popup_button(play_x, transport_y, MEDIA_BUTTON_WIDTH,
                            media_playing ? "STOP" : "PLAY");
    draw_media_popup_button(next_x, transport_y, MEDIA_BUTTON_WIDTH, ">|");

    draw_volume_panel();
}

void desktop_handle_overlay_drag(bool left_held)
{
    if (!media_popup_open || !left_held || Gpu::fb == nullptr)
    {
        return;
    }

    int vol_x = 0;
    int vol_top = 0;
    int vol_bottom = 0;
    volume_panel_track_geometry(&vol_x, &vol_top, &vol_bottom);
    if (Mouse::x < vol_x - 4 || Mouse::x >= vol_x + VOLUME_TRACK_WIDTH + 4 ||
        Mouse::y < vol_top - 4 || Mouse::y >= vol_bottom + 4)
    {
        return;
    }

    int volume = (vol_bottom - Mouse::y) * 100 / (vol_bottom - vol_top);
    if (volume < 0)
    {
        volume = 0;
    }
    else if (volume > 100)
    {
        volume = 100;
    }
    notification_panel_volume = volume;
    if (volume > 0)
    {
        notification_panel_muted = false;
    }
    media_popup_active_tick = Timer::pit_get_ticks();
}

bool desktop_handle_taskbar_click(int mouse_x, int mouse_y)
{
    if (Gpu::fb == nullptr || auth_current_username() == nullptr || menu_start_open)
    {
        return false;
    }

    const int taskbar_top = static_cast<int>(Gpu::fb->height) - static_cast<int>(bar_h_scaled);
    const bool over_taskbar = mouse_y >= taskbar_top && mouse_y < static_cast<int>(Gpu::fb->height);
    const bool over_clock = over_taskbar &&
        mouse_x >= static_cast<int>(Gpu::fb->width) - NOTIFICATION_PANEL_CLOCK_CLICK_WIDTH;

    int panel_x = 0;
    int panel_y = 0;
    notification_panel_rect(&panel_x, &panel_y);
    const bool over_panel = notification_panel_open &&
        mouse_x >= panel_x && mouse_x < panel_x + NOTIFICATION_PANEL_WIDTH &&
        mouse_y >= panel_y && mouse_y < panel_y + NOTIFICATION_PANEL_HEIGHT;

    int popup_x = 0;
    int popup_y = 0;
    media_popup_rect(&popup_x, &popup_y);
    int vol_panel_x = 0;
    int vol_panel_y = 0;
    volume_panel_rect(&vol_panel_x, &vol_panel_y);
    const bool over_media = media_popup_open &&
        ((mouse_x >= popup_x && mouse_x < popup_x + MEDIA_POPUP_WIDTH &&
          mouse_y >= popup_y && mouse_y < popup_y + MEDIA_POPUP_HEIGHT) ||
         (mouse_x >= vol_panel_x && mouse_x < vol_panel_x + VOLUME_PANEL_WIDTH &&
          mouse_y >= vol_panel_y && mouse_y < vol_panel_y + VOLUME_PANEL_HEIGHT));

    if (over_media)
    {
        media_popup_active_tick = Timer::pit_get_ticks();
        Uart::puts("[GUI-DBG] media click x=");
        Uart::putdec((uint64_t)mouse_x);
        Uart::puts(" y=");
        Uart::putdec((uint64_t)mouse_y);
        Uart::putc('\n');

        int prev_x = 0;
        int play_x = 0;
        int next_x = 0;
        int transport_y = 0;
        media_popup_transport_geometry(&prev_x, &play_x, &next_x, &transport_y);
        if (mouse_x >= play_x && mouse_x < play_x + MEDIA_BUTTON_WIDTH &&
            mouse_y >= transport_y && mouse_y < transport_y + MEDIA_BUTTON_HEIGHT)
        {
            media_playing = !media_playing;
            return true;
        }
        if (((mouse_x >= prev_x && mouse_x < prev_x + MEDIA_BUTTON_WIDTH) ||
             (mouse_x >= next_x && mouse_x < next_x + MEDIA_BUTTON_WIDTH)) &&
            mouse_y >= transport_y && mouse_y < transport_y + MEDIA_BUTTON_HEIGHT)
        {
            return true;
        }

        int vol_x = 0;
        int vol_top = 0;
        int vol_bottom = 0;
        volume_panel_track_geometry(&vol_x, &vol_top, &vol_bottom);
        if (mouse_x >= vol_x - 4 && mouse_x < vol_x + VOLUME_TRACK_WIDTH + 4 &&
            mouse_y >= vol_top - 4 && mouse_y < vol_bottom + 4)
        {
            int volume = (vol_bottom - mouse_y) * 100 / (vol_bottom - vol_top);
            if (volume < 0)
            {
                volume = 0;
            }
            else if (volume > 100)
            {
                volume = 100;
            }
            notification_panel_volume = volume;
            if (volume > 0)
            {
                notification_panel_muted = false;
            }
            Uart::puts("[GUI-DBG] vol click -> ");
            Uart::putdec((uint64_t)volume);
            Uart::putc('\n');
        }
        return true;
    }

    if (media_popup_open)
    {
        media_popup_open = false;
    }

    if (over_panel)
    {
        const int button_x = panel_x + 8;
        const int button_top = panel_y + NOTIFICATION_PANEL_HEADER_HEIGHT + 10;
        const int button_step = NOTIFICATION_PANEL_BUTTON_HEIGHT + NOTIFICATION_PANEL_BUTTON_GAP;
        const int buttons_bottom = button_top + NOTIFICATION_PANEL_BUTTON_COUNT * button_step -
            NOTIFICATION_PANEL_BUTTON_GAP;
        if (mouse_y >= button_top && mouse_y < buttons_bottom &&
            mouse_x >= button_x && mouse_x < button_x + NOTIFICATION_PANEL_BUTTON_WIDTH)
        {
            const int row = (mouse_y - button_top) / button_step;
            if (row <= 2)
            {
                if (row == 0 && notification_panel_volume < 100)
                {
                    notification_panel_volume += 10;
                }
                else if (row == 1 && notification_panel_volume > 0)
                {
                    notification_panel_volume -= 10;
                }
                else if (row == 2)
                {
                    notification_panel_muted = !notification_panel_muted;
                }
                media_popup_show();
            }
            else if (row == 3)
            {
                notification_panel_wifi = !notification_panel_wifi;
            }
            else if (row == 4)
            {
                notification_panel_bluetooth = !notification_panel_bluetooth;
            }
            else if (row == 5)
            {
                set_desktop_dark_mode(!desktop_dark_mode);
            }
            else if (row == 6)
            {
                int exit_code = 0;
                napp_run("settings", &exit_code);
            }
            return true;
        }

        const int clear_width = 88;
        const int clear_x = panel_x + NOTIFICATION_PANEL_WIDTH - 8 - clear_width;
        const int footer_y = panel_y + NOTIFICATION_PANEL_HEIGHT - NOTIFICATION_PANEL_FOOTER_HEIGHT;
        if (notification_count > 0 && mouse_x >= clear_x && mouse_x < clear_x + clear_width &&
            mouse_y >= footer_y && mouse_y < panel_y + NOTIFICATION_PANEL_HEIGHT)
        {
            notification_clear();
            return true;
        }
        return true;
    }

    if (over_clock)
    {
        notification_panel_open = !notification_panel_open;
        if (notification_panel_open)
        {
            notification_panel_scroll = 0;
        }
        return true;
    }

    if (notification_panel_open)
    {
        notification_panel_open = false;
    }
    return false;
}

bool desktop_handle_panel_scroll(int direction)
{
    if (!notification_panel_open || Gpu::fb == nullptr || direction == 0)
    {
        return false;
    }

    int panel_x = 0;
    int panel_y = 0;
    notification_panel_rect(&panel_x, &panel_y);
    if (Mouse::x < panel_x || Mouse::x >= panel_x + NOTIFICATION_PANEL_WIDTH ||
        Mouse::y < panel_y + NOTIFICATION_PANEL_HEADER_HEIGHT ||
        Mouse::y >= panel_y + NOTIFICATION_PANEL_HEIGHT - NOTIFICATION_PANEL_FOOTER_HEIGHT)
    {
        return false;
    }

    const int visible_rows = notification_panel_visible_rows();
    const int max_scroll = notification_count > visible_rows
        ? notification_count - visible_rows
        : 0;
    notification_panel_scroll += direction;
    if (notification_panel_scroll < 0)
    {
        notification_panel_scroll = 0;
    }
    else if (notification_panel_scroll > max_scroll)
    {
        notification_panel_scroll = max_scroll;
    }
    return true;
}

void draw_desktop_overlay()
{
    if (Gpu::fb == nullptr || auth_current_username() == nullptr || menu_start_open)
    {
        return;
    }

    if (desktop_menu_open)
    {
        const int row_count = desktop_menu_item_count();
        const int menu_width = 156;
        const int menu_height = row_count * DESKTOP_MENU_ROW_HEIGHT + 8;
        const int x = desktop_menu_x + menu_width > static_cast<int>(Gpu::fb->width)
            ? static_cast<int>(Gpu::fb->width) - menu_width
            : desktop_menu_x;
        const int y = desktop_menu_y + menu_height > static_cast<int>(Gpu::fb->height) - static_cast<int>(bar_h_scaled)
            ? static_cast<int>(Gpu::fb->height) - static_cast<int>(bar_h_scaled) - menu_height
            : desktop_menu_y;
        Gpu::fill_block(x, y, 0xF51D2634, menu_width, menu_height);
        Gpu::draw_rect(x, y, x + menu_width, y + menu_height, 0xFF71829A);
        for (int item = 0; item < row_count; ++item)
        {
            const char* label = desktop_menu_item(item);
            if (label != nullptr)
            {
                Gpu::print_at8_clipped(label, x + 12, y + 7 + item * DESKTOP_MENU_ROW_HEIGHT,
                                       0xFFF4F6FA, x + 8, x + menu_width - 8);
            }
        }
        desktop_menu_x = x;
        desktop_menu_y = y;
    }

    if (desktop_prompt != DESKTOP_PROMPT_NONE)
    {
        const int width = 340;
        const int height = 112;
        const int x = (static_cast<int>(Gpu::fb->width) - width) / 2;
        const int y = (static_cast<int>(Gpu::fb->height) - height) / 2;
        const char* title = desktop_prompt == DESKTOP_PROMPT_NEW_FILE ? "Create file" :
            desktop_prompt == DESKTOP_PROMPT_NEW_FOLDER ? "Create folder" :
            desktop_prompt == DESKTOP_PROMPT_RENAME ? "Rename item" : "Confirm delete";
        Gpu::fill_block(x, y, 0xF51D2634, width, height);
        Gpu::draw_rect(x, y, x + width, y + height, 0xFF71829A);
        Gpu::print_at8_clipped(title, x + 16, y + 14, 0xFFFFFFFF, x + 12, x + width - 12);
        if (desktop_prompt == DESKTOP_PROMPT_DELETE)
        {
            Gpu::print_at8_clipped("Type Y to delete; any other key cancels", x + 16, y + 42,
                                   0xFFCBD5E1, x + 12, x + width - 12);
        }
        else
        {
            Gpu::fill_block(x + 14, y + 42, 0xFF101722, width - 28, 26);
            Gpu::print_at8_clipped(desktop_prompt_text, x + 20, y + 50, 0xFFFFFFFF,
                                   x + 18, x + width - 18);
            Gpu::print_at8_clipped("Enter: confirm    Esc: cancel", x + 16, y + 80,
                                   0xFFCBD5E1, x + 12, x + width - 12);
        }
    }

    if (desktop_properties_open && desktop_selected_entry >= 0)
    {
        const int x = 20;
        const int y = 20;
        const int width = 280;
        const int height = 92;
        char size_text[32] = {};
        uint32_t size = 0;
        if (desktop_entries[desktop_selected_entry].type == CLAWFS_FILE)
        {
            const bool has_size = clawfs_get_file_size(desktop_selected_path, &size);
            uint32_t value = size;
            int position = sizeof(size_text) - 1;
            size_text[position--] = '\0';
            do
            {
                size_text[position--] = static_cast<char>('0' + value % 10);
                value /= 10;
            } while (value != 0 && position > 0);
            const char* number = &size_text[position + 1];
            Gpu::fill_block(x, y, 0xF51D2634, width, height);
            Gpu::draw_rect(x, y, x + width, y + height, 0xFF71829A);
            Gpu::print_at8_clipped(desktop_entries[desktop_selected_entry].name,
                                   x + 12, y + 12, 0xFFFFFFFF, x + 8, x + width - 8);
            char properties[64] = "File, ";
            strcat(properties, has_size ? number : "unknown size");
            strcat(properties, " bytes");
            Gpu::print_at8_clipped(properties, x + 12, y + 40, 0xFFCBD5E1,
                                   x + 8, x + width - 8);
        }
        else
        {
            Gpu::fill_block(x, y, 0xF51D2634, width, height);
            Gpu::draw_rect(x, y, x + width, y + height, 0xFF71829A);
            Gpu::print_at8_clipped(desktop_entries[desktop_selected_entry].name,
                                   x + 12, y + 12, 0xFFFFFFFF, x + 8, x + width - 8);
            Gpu::print_at8_clipped("Folder", x + 12, y + 40, 0xFFCBD5E1,
                                   x + 8, x + width - 8);
        }
    }

    draw_notification_panel();
    draw_media_popup();

    if (desktop_status[0] != '\0')
    {
        Gpu::print_at8_clipped(desktop_status, 12,
            Gpu::fb->height > bar_h_scaled + 18 ? Gpu::fb->height - bar_h_scaled - 18 : 0,
            0xFFFFFFFF, 8, Gpu::fb->width - 8);
    }
}

bool desktop_has_keyboard_focus()
{
    return auth_current_username() != nullptr && !menu_start_open &&
        (desktop_prompt != DESKTOP_PROMPT_NONE || desktop_menu_open || desktop_properties_open);
}

bool desktop_handle_key(char key)
{
    if (!desktop_has_keyboard_focus())
    {
        return false;
    }

    if (key == NAPP_KEY_ESCAPE)
    {
        desktop_prompt = DESKTOP_PROMPT_NONE;
        desktop_menu_open = false;
        desktop_menu_submenu = 0;
        desktop_properties_open = false;
        return true;
    }

    if (desktop_prompt == DESKTOP_PROMPT_DELETE)
    {
        desktop_prompt_text[0] = key == 'y' || key == 'Y' ? key : '\0';
        desktop_finish_prompt();
        return true;
    }

    if (desktop_prompt != DESKTOP_PROMPT_NONE)
    {
        if (key == '\n' || key == '\r')
        {
            desktop_finish_prompt();
        }
        else if (key == '\b' || key == 127)
        {
            const size_t length = strlen(desktop_prompt_text);
            if (length > 0)
            {
                desktop_prompt_text[length - 1] = '\0';
            }
        }
        else if (key >= 32 && key <= 126 && key != '/' && key != '\\')
        {
            const size_t length = strlen(desktop_prompt_text);
            if (length + 1 < sizeof(desktop_prompt_text))
            {
                desktop_prompt_text[length] = key;
                desktop_prompt_text[length + 1] = '\0';
            }
        }
        return true;
    }

    if (desktop_menu_open)
    {
        if (key == '\n' || key == '\r')
        {
            return desktop_handle_mouse_click(desktop_menu_x + 14,
                desktop_menu_y + 8 + DESKTOP_MENU_ROW_HEIGHT / 2);
        }
        return true;
    }

    if (desktop_properties_open)
    {
        desktop_properties_open = false;
        return true;
    }
    return false;
}

bool desktop_handle_mouse_click(int mouse_x, int mouse_y)
{
    if (auth_current_username() == nullptr)
    {
        return false;
    }

    if (desktop_prompt != DESKTOP_PROMPT_NONE)
    {
        return true;
    }

    if (desktop_properties_open)
    {
        desktop_properties_open = false;
        return true;
    }

    if (desktop_menu_open)
    {
        const int relative_y = mouse_y - desktop_menu_y - 4;
        const int row = relative_y / DESKTOP_MENU_ROW_HEIGHT;
        if (mouse_x >= desktop_menu_x && mouse_x < desktop_menu_x + 156 &&
            relative_y >= 0 && row >= 0 && row < desktop_menu_item_count())
        {
            if (desktop_menu_submenu == 1)
            {
                desktop_start_prompt(row == 0 ? DESKTOP_PROMPT_NEW_FILE : DESKTOP_PROMPT_NEW_FOLDER);
                return true;
            }
            if (desktop_menu_submenu == 2)
            {
                desktop_open_selected(row != 0);
                return true;
            }
            if (desktop_selected_entry < 0)
            {
                desktop_menu_submenu = 1;
                return true;
            }

            switch (row)
            {
            case 0:
                desktop_open_selected(false);
                break;
            case 1:
                desktop_menu_submenu = 2;
                break;
            case 2:
                desktop_menu_submenu = 1;
                break;
            case 3:
                desktop_prompt_text[0] = '\0';
                desktop_start_prompt(DESKTOP_PROMPT_RENAME);
                break;
            case 4:
                desktop_prompt_text[0] = '\0';
                desktop_start_prompt(DESKTOP_PROMPT_DELETE);
                break;
            case 5:
                desktop_menu_open = false;
                desktop_properties_open = true;
                break;
            default:
                break;
            }
            return true;
        }
        desktop_menu_open = false;
        desktop_menu_submenu = 0;
        return true;
    }

    desktop_refresh_entries(false);
    const int entry = desktop_entry_at(mouse_x, mouse_y);
    if (entry < 0)
    {
        desktop_selected_entry = -1;
        desktop_selected_path[0] = '\0';
        desktop_last_click_entry = -1;
        desktop_set_status(nullptr);
        return false;
    }

    desktop_selected_entry = entry;
    desktop_build_path(desktop_selected_path, sizeof(desktop_selected_path),
                       desktop_directory, desktop_entries[entry].name);
    const uint64_t ticks = Timer::pit_get_ticks();
    if (desktop_last_click_entry == entry && ticks - desktop_last_click_tick <= 40)
    {
        desktop_open_selected(false);
        desktop_last_click_entry = -1;
    }
    else
    {
        desktop_last_click_entry = entry;
        desktop_last_click_tick = ticks;
    }
    desktop_set_status(nullptr);
    return true;
}

void desktop_handle_right_click(int mouse_x, int mouse_y)
{
    if (auth_current_username() == nullptr)
    {
        return;
    }

    desktop_refresh_entries(false);
    desktop_properties_open = false;
    desktop_prompt = DESKTOP_PROMPT_NONE;
    desktop_selected_entry = desktop_entry_at(mouse_x, mouse_y);
    desktop_last_click_entry = -1;
    if (desktop_selected_entry >= 0)
    {
        desktop_build_path(desktop_selected_path, sizeof(desktop_selected_path),
                           desktop_directory, desktop_entries[desktop_selected_entry].name);
    }
    else
    {
        desktop_selected_path[0] = '\0';
    }
    desktop_menu_submenu = 0;
    desktop_menu_x = mouse_x;
    desktop_menu_y = mouse_y;
    desktop_menu_open = true;
    desktop_set_status(nullptr);
}

void desktop_dismiss_overlays()
{
    desktop_menu_open = false;
    desktop_menu_submenu = 0;
    desktop_prompt = DESKTOP_PROMPT_NONE;
    desktop_properties_open = false;
    notification_panel_open = false;
    media_popup_open = false;
}