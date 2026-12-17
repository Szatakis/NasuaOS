#pragma once

#include <stdint.h>

// NasuaOS application (.napp) binary format.
//
// A .napp file is a flat binary image: a napp_header at offset 0, directly
// followed by the application code, data and read only data. The kernel loads
// the whole image into memory and calls the entry point with a pointer to the
// napp_api structure.

#define NAPP_MAGIC 0x5050414E // 'N' 'A' 'P' 'P'
#define NAPP_ABI_VERSION 19
#define NAPP_ABI_MIN_VERSION 6
#define NAPP_NAME_LENGTH 32
#define NAPP_DESCRIPTION_LENGTH 48
#define NAPP_HELP_TEXT_LENGTH 256
#define NAPP_CATEGORY_LENGTH 32
#define NAPP_HEADER_SIZE 96
#define NAPP_ALIGNED_HEADER_SIZE ((sizeof(napp_header) + 63U) & ~63U)

struct napp_header
{
    uint32_t magic;
    uint32_t abi_version;
    uint32_t header_size;
    uint32_t entry_offset;

    char name[NAPP_NAME_LENGTH];
    char description[NAPP_DESCRIPTION_LENGTH];

    // ABI 13: true pins the application in the Start Menu.
    // Older ABIs use this field as Start Menu visibility.
    // Present only when header_size > NAPP_HEADER_SIZE; older binaries
    // default to true.
    bool show_in_start_menu;

    // Optional command usage and argument details, used by shell help.
    char help_text[NAPP_HELP_TEXT_LENGTH] = {};

    // ABI 12: user-mode images receive no kernel API pointers and use syscalls.
    bool user_mode = false;

    // ABI 13: applications may also appear under this Start Menu category.
    char category[NAPP_CATEGORY_LENGTH] = {};

    // Absolute pointers inside the flat image are stored as image-relative
    // offsets. When reloc_offset is nonzero it locates a relocation table:
    // a uint32 count followed by count uint32 image offsets, each marking a
    // 64-bit pointer the loader must rebase onto the load address.
    // Present only in binaries produced by the relocation-aware packer;
    // older binaries leave both fields zero (header padding).
    uint32_t reloc_offset = 0;
    uint32_t reloc_count = 0;
} __attribute__((packed));

// Colors of the system theme, usable by graphical applications.
#define NAPP_COLOR_BLACK      0xFF000000
#define NAPP_COLOR_WHITE      0xFFFFFFFF
#define NAPP_COLOR_GREEN      0xFF59E81B
#define NAPP_COLOR_GRAY       0xFFAAAAAA
#define NAPP_COLOR_WINDOW     0xFF1A1F2C
#define NAPP_COLOR_TITLEBAR   0xFF2B3140
#define NAPP_KEY_ESCAPE       ((char)0xF0)
#define NAPP_KEY_LEFT         ((char)0xF1)
#define NAPP_KEY_RIGHT        ((char)0xF2)
#define NAPP_KEY_UP           ((char)0xF3)
#define NAPP_KEY_DOWN         ((char)0xF4)
#define NAPP_KEY_F5           ((char)0xF5)
#define NAPP_KEY_CTRL         ((char)0xF6)
#define NAPP_KEY_SHIFT        ((char)0xF7)
#define NAPP_KEY_ALT          ((char)0xF8)
#define NAPP_KEY_OPEN_FILE    ((char)0xF9)
#define NAPP_KEY_OPEN_DIRECTORY ((char)0xFA)
#define NAPP_HTTP_ERROR_NETWORK  -1
#define NAPP_HTTP_ERROR_DNS      -2
#define NAPP_HTTP_ERROR_CONNECT -3
#define NAPP_HTTP_ERROR_TIMEOUT -4
#define NAPP_HTTP_ERROR_TOO_LARGE -5
#define NAPP_HTTP_ERROR_INVALID -6
#define NAPP_HTTPS_ERROR_TLS -7
#define NAPP_HTTPS_ERROR_CERTIFICATE -8
#define NAPP_HTTPS_ERROR_CLOCK -9
#define NAPP_HTTPS_ERROR_ENTROPY -10
#define NAPP_PROCESS_NAME_LENGTH 32
#define NAPP_MAX_PROCESSES 32

enum napp_process_type
{
    NAPP_PROCESS_SYSTEM,
    NAPP_PROCESS_APPLICATION,
    NAPP_PROCESS_COMMAND
};

enum napp_process_state
{
    NAPP_PROCESS_RUNNING,
    NAPP_PROCESS_EXITED
};

struct napp_process_info
{
    uint32_t pid;
    uint32_t type;
    uint32_t state;
    int32_t exit_code;
    uint32_t open_windows;
    uint64_t start_tick;
    char name[NAPP_PROCESS_NAME_LENGTH];
};

struct napp_system_info
{
    uint64_t memory_total_bytes;
    uint64_t storage_total_bytes;
    uint64_t framebuffer_width;
    uint64_t framebuffer_height;
    char architecture[32];
};

// One directory entry returned by napp_api::list_directory.
// type: 0 = file, 1 = directory.
#define NAPP_DIRENT_NAME_LENGTH 40
struct napp_dirent
{
    char name[NAPP_DIRENT_NAME_LENGTH];
    uint32_t type;
};

// A window owned by an application. The kernel keeps the geometry up to date
// before every callback; the application only reads it.
struct napp_window
{
    int pos_x;
    int pos_y;
    int width;
    int height;
    int title_height;

    void* userdata;
};

typedef void (*napp_window_draw)(struct napp_window* window);
typedef void (*napp_window_key)(struct napp_window* window, char key);
typedef void (*napp_window_key_event)(struct napp_window* window, char key, bool pressed);
typedef void (*napp_window_close)(struct napp_window* window);
typedef void (*napp_window_mouse)(struct napp_window* window, int mouse_x, int mouse_y);

// Button-enabled mouse callback. The button parameter is 0 for left click,
// 1 for right click, and 2 for middle click. Called for all mouse buttons
// when mouse_button is set; otherwise mouse (left-click only) is used.
typedef void (*napp_window_mouse_button)(struct napp_window* window, int mouse_x, int mouse_y, int button);

// Periodic callback. Legacy ring-0 NAPPs invoke it from the kernel; ring-3
// NAPPs receive a timer event and invoke it in user mode.
// Only called while the window is visible and the game/application is active.
typedef void (*napp_window_tick)(struct napp_window* window);

struct napp_window_config
{
    const char* title;

    int width;
    int height;

    bool resizable;
    bool can_maximize;

    void* userdata;

    napp_window_draw draw;
    napp_window_key key;
    napp_window_mouse mouse;
    napp_window_mouse_button mouse_button;

    // Optional periodic callback, invoked every tick_interval_ms milliseconds.
    // When tick is nullptr or tick_interval_ms <= 0, no periodic callback is
    // registered and the field is simply ignored.
    napp_window_tick tick;
    int tick_interval_ms;

    // Optional press/release events, available in NAPP ABI version 7.
    // When set, key receives both transitions instead of the legacy key callback.
    napp_window_key_event key_event;
    napp_window_close close;

    // ABI 14: route arrows to this window unless Alt is held.
    bool capture_arrow_keys;
};

// Drawing and window services, only usable while a window callback runs or to
// open a window from the entry point.
struct napp_gui
{
    bool (*open_window)(const struct napp_window_config* config);
    void (*fill_block)(int x, int y, uint32_t color, int width, int height);
    void (*draw_text)(const char* text, int x, int y, uint32_t color);
    void (*resize_window)(int width, int height);
};

// Services the kernel exposes to a running application.
struct napp_api
{
    uint32_t abi_version;

    void (*print)(const char* text);
    void (*print_info)(const char* text);
    void (*print_warn)(const char* text);
    void (*print_error)(const char* text);
    void (*print_line)(const char* text);
    void (*print_dec)(uint32_t value);
    void (*print_hex)(uint32_t value);
    void (*sleep_ms)(uint32_t milliseconds);
    void (*serial_log)(const char* text);

    const struct napp_gui* gui;

    // Arguments passed by the shell
    int argc;
    const char* const* argv;

    // Filesystem additions for system commands
    const char* current_path;
    void (*set_cwd)(const char* path);
    uint32_t (*clawfs_get_sector)(const char* path);
    bool (*clawfs_read_sector)(uint32_t sector, void* buffer);
    bool (*clawfs_write_sector)(uint32_t sector, const void* buffer);
    void (*clawfs_mkdir)(const char* parent_path, const char* dir_name);
    void (*clawfs_rm)(const char* parent_path, const char* name, uint32_t type);
    void (*clawfs_create_file_in)(const char* path, const char* name);
    void (*clawfs_dir)(const char* path);
    int (*clawfs_get_entry_type)(const char* parent_path, const char* name);
    uint32_t (*clawfs_resolve_path)(const char* cur_path, const char* path);

    // Monotonic tick counter (PIT ticks, 100 Hz = 10 ms per tick).
    // Returns the number of timer ticks since boot.
    uint64_t (*get_ticks)(void);

    // Execute a shell command (for terminal applications)
    void (*execute_command)(const char* cmd);

    // Redirect Gpu::print output to an in-app callback. Pass nullptr to
    // restore normal output to the screen. Only one redirect can be active
    // at a time; the last call wins.
    void (*set_print_redirect)(void (*callback)(char));

    // Perform a plain HTTP GET. The response buffer includes headers and must
    // reserve one byte for the trailing NUL. Returns the response byte count
    // or one of the NAPP_HTTP_ERROR_* values.
    int32_t (*http_get)(const char* hostname, uint16_t port, const char* path, char* response, uint32_t response_capacity, uint32_t timeout_ms);
    int32_t (*https_get)(const char* hostname, uint16_t port, const char* path, char* response, uint32_t response_capacity, uint32_t timeout_ms);

    // Read or replace a complete ClawFS file. The length is stored in
    // ClawFS metadata, so files can span multiple sectors.
    bool (*clawfs_read_file)(const char* path, void* buffer, uint32_t capacity, uint32_t* length);
    bool (*clawfs_write_file)(const char* path, const void* buffer, uint32_t length);

    // ABI 7 additions.
    void* (*allocate)(uint32_t size);
    void (*deallocate)(void* memory);
    bool (*clawfs_get_file_size)(const char* path, uint32_t* size);
    bool (*clawfs_read_file_range)(const char* path, uint32_t offset,
                                   void* buffer, uint32_t length);
    bool (*enable_fpu)(void);

    // ABI 9 addition.
    const char* (*get_username)(void);

    // ABI 10 additions.
    uint32_t (*get_processes)(struct napp_process_info* output, uint32_t capacity);
    bool (*get_system_info)(struct napp_system_info* output);

    // ABI 11 addition. The callback receives the resolved foreground color
    // for every redirected character.
    void (*set_print_redirect_colored)(void (*callback)(char, uint32_t));

    // ABI 15 addition. Runs local GGUF generation in the kernel NAI backend.
    // Returns the number of generated bytes, or zero on failure or cancellation.
    bool (*nai_generate)(const char* prompt, char* output,
                         uint32_t output_capacity,
                         uint32_t max_tokens);

    // ABI 16 additions. Asynchronous NAI generation: nai_generate_start
    // hands the prompt to a kernel worker task and returns a job id
    // (0 on failure, e.g. another job is already running). Poll it with
    // nai_generate_poll, which returns 0 while the job runs, 1 when it
    // finished (the generated text is copied into output) and -1 on
    // failure. Because the work happens on a separate scheduled task, the
    // calling application and the rest of the system stay responsive.
    uint32_t (*nai_generate_start)(const char* prompt, uint32_t max_tokens);
    int32_t (*nai_generate_poll)(uint32_t job, char* output,
                                 uint32_t output_capacity);

    // ABI 17 addition. Returns statistics of the most recently finished NAI
    // generation job: the number of generated tokens and the wall-clock
    // time in milliseconds. Returns false when no completed job has stats
    // recorded yet.
    bool (*nai_generate_stats)(uint32_t* tokens, uint64_t* elapsed_ms);

    // ABI 18 additions.
    // Lists the entries of a directory (ClawFS first, FAT rootfs fallback).
    // Returns the number of entries written, or 0 on failure.
    uint32_t (*list_directory)(const char* path, struct napp_dirent* entries,
                               uint32_t max_entries);

    // Audio playback through the kernel sound driver (HDA / AC'97).
    // audio_play_wav loads and parses a WAV file, then plays it on a kernel
    // worker task; it returns a job id (0 on failure). Only one job runs at
    // a time. audio_play_poll returns 0 while playing, 1 when finished and
    // -1 on failure or stop. audio_play_stop requests the current playback
    // to stop. audio_set_volume takes a percentage 0-100.
    bool (*audio_available)(void);
    uint32_t (*audio_play_wav)(const char* path);
    int32_t (*audio_play_poll)(uint32_t job);
    void (*audio_play_stop)(void);
    bool (*audio_set_volume)(uint32_t percent);

    // ABI 19 additions.
    bool (*get_desktop_dark_mode)(void);
    bool (*set_desktop_dark_mode)(bool dark);
};

typedef int (*napp_entry)(const struct napp_api* api);

// The linker aligns the header section to 64 bytes before placing the entry.
// The third parameter pins the application in the Start Menu. Applications
// can also be listed under a category supplied in the optional trailing
// header initializers.
#define NAPP_APPLICATION(app_name, app_description, app_pin_in_menu, ...)   \
    extern "C" __attribute__((section(".napp_entry"), used))                \
    int _start(const napp_api* api);                                        \
                                                                            \
    __attribute__((section(".napp_header"), used))                          \
    const napp_header napp_application_header =                             \
    {                                                                       \
        NAPP_MAGIC,                                                         \
        NAPP_ABI_VERSION,                                                   \
        NAPP_ALIGNED_HEADER_SIZE,                                           \
        NAPP_ALIGNED_HEADER_SIZE,                                           \
        app_name,                                                           \
        app_description,                                                    \
        app_pin_in_menu __VA_OPT__(,) __VA_ARGS__                           \
    }

#define NAPP_USER_APPLICATION(app_name, app_description, app_pin_in_menu, ...) \
    extern "C" __attribute__((section(".napp_entry"), used))                \
    int _start(void);                                                       \
                                                                            \
    __attribute__((section(".napp_header"), used))                          \
    const napp_header napp_application_header =                             \
    {                                                                       \
        NAPP_MAGIC,                                                         \
        NAPP_ABI_VERSION,                                                   \
        NAPP_ALIGNED_HEADER_SIZE,                                           \
        NAPP_ALIGNED_HEADER_SIZE,                                           \
        app_name,                                                           \
        app_description,                                                    \
        app_pin_in_menu,                                                    \
        {},                                                                 \
        true __VA_OPT__(,) __VA_ARGS__                                      \
    }
