# NAPP API Reference

The `napp_api` structure provides legacy ring-0 NAPP applications with access
to kernel services. It is passed as a pointer to the application's `_start`
function. Ring-3 applications do not receive this kernel function table; they
use the bounded syscall interfaces described below.

## The napp_api Structure

```cpp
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
    const struct napp_gui* gui;          // GUI drawing functions (pointer)
    int argc;                            // Number of command-line arguments
    const char* const* argv;             // Array of argument strings (argv[0] = app name)
    const char* current_path;            // Current working directory path
    void (*set_cwd)(const char* path);   // Set current working directory
    uint32_t (*clawfs_get_sector)(const char* path);
    bool (*clawfs_read_sector)(uint32_t sector, void* buffer);
    bool (*clawfs_write_sector)(uint32_t sector, const void* buffer);
    void (*clawfs_mkdir)(const char* parent_path, const char* dir_name);
    void (*clawfs_rm)(const char* parent_path, const char* name, uint32_t type);
    void (*clawfs_create_file_in)(const char* path, const char* name);
    void (*clawfs_dir)(const char* path);
    int (*clawfs_get_entry_type)(const char* parent_path, const char* name);
    uint32_t (*clawfs_resolve_path)(const char* cur_path, const char* path);
    uint64_t (*get_ticks)(void);         // PIT timer ticks since boot (100 Hz = 10 ms/tick)
    void (*execute_command)(const char* cmd);
    void (*set_print_redirect)(void (*callback)(char));
    int32_t (*http_get)(const char* hostname, uint16_t port, const char* path,
                        char* response, uint32_t response_capacity, uint32_t timeout_ms);
    int32_t (*https_get)(const char* hostname, uint16_t port, const char* path,
                         char* response, uint32_t response_capacity, uint32_t timeout_ms);
    bool (*clawfs_read_file)(const char* path, void* buffer, uint32_t capacity, uint32_t* length);
    bool (*clawfs_write_file)(const char* path, const void* buffer, uint32_t length);
    uint32_t (*get_processes)(struct napp_process_info* output, uint32_t capacity);
    bool (*get_system_info)(struct napp_system_info* output);
    void (*set_print_redirect_colored)(void (*callback)(char, uint32_t));
};
```

The full structure is defined in `utilities/applications/include/napp.h`.
ABI 19 is the current NAPP format. ABI 11 added colored output redirection at
the end of the structure. ABI 10 added process snapshots and system
information; earlier ABI layouts retain their existing field offsets.

```cpp
struct napp_process_info
{
    uint32_t pid;
    uint32_t type;          // NAPP_PROCESS_SYSTEM/APPLICATION/COMMAND
    uint32_t state;         // NAPP_PROCESS_RUNNING/EXITED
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
```

## Function Pointer Fields

### Core I/O Functions

| Field        | Signature                | Description                                      |
|--------------|--------------------------|--------------------------------------------------|
| `abi_version`| `uint32_t`               | NAPP ABI version (currently 19)                  |
| `argc`       | `int`                    | Number of command-line arguments                 |
| `argv`       | `char**`                 | Array of argument strings (`argv[0]` = app name) |
| `print`      | `void (*)(const char*)`  | Print a string to the terminal/log               |
| `print_info` | `void (*)(const char*)`  | Print an INFO-level log message                  |
| `print_warn` | `void (*)(const char*)`  | Print a WARN-level log message                   |
| `print_error`| `void (*)(const char*)`  | Print an ERROR-level log message                 |
| `print_line` | `void (*)(const char*)`  | Print a string followed by a newline             |
| `print_dec`  | `void (*)(uint32_t)`     | Print a decimal integer                          |
| `print_hex`  | `void (*)(uint32_t)`     | Print a hex integer                              |
| `sleep_ms`   | `void (*)(uint32_t)`     | Sleep for the given number of milliseconds       |
| `serial_log` | `void (*)(const char*)`  | Send a string to the UART serial port            |

### GUI Functions

The `gui` field is a pointer to a `const napp_gui` virtual function table:

```cpp
struct napp_gui
{
    bool (*open_window)(const struct napp_window_config* config);
    void (*fill_block)(int x, int y, uint32_t color, int width, int height);
    void (*draw_text)(const char* text, int x, int y, uint32_t color);
    void (*resize_window)(int width, int height);
};
```

| Field         | Signature                                       | Description                                        |
|---------------|-------------------------------------------------|----------------------------------------------------|
| `open_window` | `bool (*)(const napp_window_config*)`           | Create and register a GUI window                   |
| `fill_block`  | `void (*)(int x, int y, uint32_t color, int width, int height)` | Fill a rectangular area with color |
| `draw_text`   | `void (*)(const char* text, int x, int y, uint32_t color)`  | Draw text at coordinates               |
| `resize_window`| `void (*)(int width, int height)`              | Resize the current window                          |

These function pointers are for legacy ring-0 applications only. Ring-3 NAPPs
must not call kernel callbacks or hand callback pointers to the kernel. Include
`nasua_user_gui.h` and call `nasua_user_gui_run()` with a `napp_window_config`.
The helper dispatches drawing, key, mouse, and close events in the application's
own ring-3 context. Periodic callbacks use timer events with intervals from
10 ms to 60,000 ms; the kernel queues events but never invokes a user callback.
The kernel accepts only bounded window metadata and copied draw commands.

The initial ring-3 GUI ABI supports one window per task, bounded text and
rectangle drawing, and a bounded input-event queue. Invalid pointers,
out-of-window drawing, oversized text, or a full command frame are rejected.
`calculator` is the first graphical NAPP using this interface. `bootcheck`
verifies that a timer callback is delivered in ring 3.

### Filesystem Functions

| Field                    | Signature                           | Description                                        |
|--------------------------|-------------------------------------|----------------------------------------------------|
| `current_path`           | `const char*`                       | Current working directory path                     |
| `set_cwd`                | `void (*)(const char*)`             | Set current working directory                      |
| `clawfs_get_sector`      | `uint32_t (*)(const char*)`         | Get the disk sector for a path                     |
| `clawfs_read_sector`     | `bool (*)(uint32_t, void*)`         | Read a 512-byte sector into a buffer               |
| `clawfs_write_sector`    | `bool (*)(uint32_t, const void*)`   | Write a 512-byte sector from a buffer              |
| `clawfs_mkdir`           | `void (*)(const char*, const char*)`| Create a directory in a parent path                |
| `clawfs_rm`              | `void (*)(const char*, const char*, uint32_t)` | Remove a file/dir (type: 0=file, 1=dir) |
| `clawfs_create_file_in`  | `void (*)(const char*, const char*)`| Create a file in a directory path                  |
| `clawfs_dir`             | `void (*)(const char*)`             | List directory contents                            |
| `clawfs_get_entry_type`  | `int (*)(const char*, const char*)` | Get entry type (0=file, 1=dir, -1=not found)       |
| `clawfs_resolve_path`    | `uint32_t (*)(const char*, const char*)` | Resolve a path to a sector                    |
| `clawfs_read_file`       | `bool (*)(const char*, void*, uint32_t, uint32_t*)` | Read a complete file; reports its byte length and fails if the buffer is too small |
| `clawfs_write_file`      | `bool (*)(const char*, const void*, uint32_t)` | Create or replace a file, up to 1 MiB; relative paths use `current_path` |

### Timer Functions

| Field      | Signature                | Description                                       |
|------------|--------------------------|---------------------------------------------------|
| `get_ticks`| `uint64_t (*)(void)`     | Get monotonic PIT timer ticks since boot (100 Hz) |

### Execution Functions

| Field                | Signature                  | Description                                                                                 |
|----------------------|----------------------------|---------------------------------------------------------------------------------------------|
| `sleep_ms`           | `void (*)(uint32_t)`       | Sleep for the specified number of milliseconds                                              |
| `execute_command`    | `void (*)(const char*)`    | Execute a shell command via the kernel                                                      |
| `set_print_redirect` | `void (*)(void (*)(char))` | Redirect kernel print output to an in-app callback; pass `nullptr` to restore normal output |
| `http_get` | `int32_t (*)(const char*, uint16_t, const char*, char*, uint32_t, uint32_t)` | Fetch a plain HTTP response over DNS/TCP |
| `https_get` | `int32_t (*)(const char*, uint16_t, const char*, char*, uint32_t, uint32_t)` | Fetch an HTTPS response over DNS/TCP with TLS 1.2 and certificate verification |

### System Information (ABI 10)

`get_processes(output, capacity)` copies up to `capacity` entries and returns
the number copied. Each `napp_process_info` includes the PID, process type and
state, exit code, open-window count, start tick, and name. Process entries are
the kernel's logical process registry; they do not represent isolated or
independently scheduled applications.

`get_system_info(output)` fills a `napp_system_info` with total memory and
storage sizes, framebuffer dimensions, and the CPU architecture string. It
returns false when passed a null output pointer.

### HTTP networking

`http_get` performs a synchronous HTTP/1.0 GET request. It resolves the host
through the configured DNS server, opens a TCP connection, and reads the
response until the server closes the connection. The response buffer must
reserve one byte for a trailing NUL; its capacity includes that byte. The
function returns the number of response bytes received, or a negative
`NAPP_HTTP_ERROR_*` value for network unavailable, DNS failure, connect
failure, timeout, an oversized response, or invalid input. The timeout is in
milliseconds (zero selects the default).

The TCP client handles one active request at a time and has a bounded response
buffer supplied by the caller.

### HTTPS networking

`https_get` has the same arguments and response format as `http_get`, but uses
TLS 1.2. It validates the certificate chain against the bundled Mozilla CA
trust anchors, checks the requested hostname, and validates certificate dates
against the system RTC. Certificate validation is never disabled. HTTPS
therefore fails if the RTC date is invalid or the CPU does not provide RDRAND
for cryptographically secure handshake entropy. The TCP/TLS client and response
are bounded, allow one request at a time, and support IPv4 only. A zero timeout
uses the 15-second default; larger timeouts are capped at 30 seconds.

HTTPS errors use the same values as HTTP for network, DNS, connect, timeout,
response-size, and input failures. `NAPP_HTTPS_ERROR_TLS` indicates a TLS
handshake or I/O failure, `NAPP_HTTPS_ERROR_CERTIFICATE` indicates certificate
validation failure, `NAPP_HTTPS_ERROR_CLOCK` indicates an unusable RTC date,
and `NAPP_HTTPS_ERROR_ENTROPY` indicates that secure handshake entropy is
unavailable.

### Download file catalog format

The `download` system command fetches files from HTTPS repositories using
`https_get`. For GitHub links it reads from `raw.githubusercontent.com`; other
HTTPS links are treated as compatible file-server roots. The root
`catalog.txt` starts with
`NASUA-FILE-CATALOG-1`; each following non-empty line contains four
pipe-separated fields:

```text
filename|version|sha256-lowercase|files/path/to/file
```

Each repository file must be under `files/`. The command checks the downloaded
file's SHA-256 and saves it to `/home/user/downloads/<filename>` in ClawFS.
Files are capped at 60,000 bytes, and existing destination files are not
overwritten. HTTPS plus a catalog hash verifies transport and integrity but is
not a digital publisher signature; download only from repositories you trust.

#### Output Redirect for Integrated Terminals

The `set_print_redirect` function allows a NAPP application (such as an editor
with an integrated terminal) to capture all output produced by `execute_command`
directly into its own terminal buffer.  The callback receives one character at
a time (ANSI colour escape sequences are already consumed by the kernel's
`print` layer before the callback is invoked).  Pass `nullptr` to the same
function to stop redirecting output back to the screen.

ABI 11 adds `set_print_redirect_colored`, whose callback receives each
redirected character and its resolved foreground color. Applications can use
it to preserve the kernel's INFO, WARN, ERROR, and ordinary text colors in
integrated terminal output. Setting either redirect replaces the other.

## Window Configuration

Applications that want a graphical window call `gui->open_window(&config)` with a
`napp_window_config` struct:

```cpp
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
    napp_window_mouse_button mouse_button;  // Optional
    napp_window_tick tick;                 // Optional periodic callback
    int tick_interval_ms;                  // Interval in ms (kernel is 100 Hz = 10 ms/tick)
};
```

## Callback Typedefs

Callbacks registered in `napp_window_config` receive a pointer to a `napp_window`
struct (a read-only view of the window's geometry, updated by the kernel before
each callback). The `napp_window` struct is defined in `napp.h`:

```cpp
struct napp_window
{
    int pos_x;          // Window X position on screen
    int pos_y;          // Window Y position on screen
    int width;          // Window width
    int height;         // Window height
    int title_height;   // Height of the title bar
    void* userdata;     // User-provided pointer from config
};
```

The callback signatures are:

```cpp
typedef void (*napp_window_draw)(struct napp_window* window);
typedef void (*napp_window_key)(struct napp_window* window, char key);
typedef void (*napp_window_mouse)(struct napp_window* window, int mouse_x, int mouse_y);
typedef void (*napp_window_mouse_button)(struct napp_window* window, int mouse_x, int mouse_y, int button);
typedef void (*napp_window_tick)(struct napp_window* window);
```

| Callback Type             | Parameters                              | Description                                                 |
|---------------------------|-----------------------------------------|-------------------------------------------------------------|
| `napp_window_draw`        | `(napp_window* window)`                 | Drawing callback (called each frame)                        |
| `napp_window_key`         | `(napp_window* window, char key)`       | Keyboard input callback                                     |
| `napp_window_mouse`       | `(napp_window* window, int x, int y)`   | Mouse movement callback                                     |
| `napp_window_mouse_button`| `(napp_window* window, int x, int y, int button)` | Mouse button callback (0=left, 1=right, 2=middle) |
| `napp_window_tick`        | `(napp_window* window)`                 | Periodic callback at `tick_interval_ms`                     |

### Tick Callback

For legacy ring-0 NAPPs, the kernel invokes `tick` at `tick_interval_ms`
intervals while the window is visible. For ring-3 NAPPs, the kernel queues
bounded timer events and `nasua_user_gui_run()` invokes `tick` in user mode.
Ring-3 intervals must be 10–60,000 ms; a null callback or non-positive interval
disables timer events. This is useful for games and animations.

### Mouse Button Callback

The `mouse_button` callback is called for all mouse buttons (left, right, middle)
when set. If only left-click handling is needed, the simpler `mouse` callback
can be used instead. The `button` parameter is `0` for left click, `1` for right
click, and `2` for middle click.

## Example Usage

```cpp
#include <napp.h>

NAPP_APPLICATION("my_app", "A brief description of the app", true);

static const napp_gui* gui = nullptr;
static const napp_api* app_api = nullptr;

void on_draw(napp_window* win)
{
    gui->fill_block(win->pos_x, win->pos_y, NAPP_COLOR_WINDOW, win->width, win->height);
    gui->draw_text("Hello from NAPP!", 10, 10, NAPP_COLOR_WHITE);
}

void on_key(napp_window* win, char key)
{
    if (key == 'q')
    {
        app_api->serial_log("Application shutting down\n");
    }
}

void on_mouse(napp_window* win, int mouse_x, int mouse_y)
{
    // Handle mouse movement
}

int _start(const napp_api* api)
{
    if (api == nullptr || api->abi_version != NAPP_ABI_VERSION || api->gui == nullptr)
    {
        return 1;
    }

    app_api = api;
    gui = api->gui;

    napp_window_config config = {};
    config.title = "My App";
    config.width = 800;
    config.height = 600;
    config.resizable = true;
    config.can_maximize = true;
    config.userdata = nullptr;
    config.draw = on_draw;
    config.key = on_key;
    config.mouse = on_mouse;
    config.mouse_button = nullptr;
    config.tick = nullptr;
    config.tick_interval_ms = 0;

    if (!gui->open_window(&config))
    {
        api->serial_log("[MyApp] Failed to open window\n");
        return 1;
    }

    api->serial_log("[MyApp] Window opened\n");
    return 0;
}
```

### Desktop theme (ABI 19)

`get_desktop_dark_mode()` returns whether the active desktop theme is dark.
`set_desktop_dark_mode(dark)` applies the light or dark theme immediately and
saves it for the authenticated user on ClawFS. It returns false when the
preference cannot be persisted (for example, when ClawFS is unavailable or
read-only); the theme still changes for the current session.

## Error Handling

NAPP applications return an `int` from `_start`. A return value of `0` indicates success; non-zero indicates an error. The kernel logs the return code when the application exits.

Applications should always check that `api` is not null and that `api->abi_version` matches `NAPP_ABI_VERSION` before using the API:

```cpp
if (api == nullptr || api->abi_version != NAPP_ABI_VERSION || api->gui == nullptr)
{
    return 1;
}
```