#pragma once

#include <stdint.h>

#include <napp.h>

#define NAPP_MAX_APPLICATIONS 32
#define NAPP_MAX_NAME 64
#define NAPP_MAX_WINDOWS 8

// Mounts the rootfs image supplied by the bootloader as a module.
void napp_init(const void* rootfs_image, uint64_t rootfs_size);

bool napp_rootfs_available();

// Lists every application found in the rootfs /bin folder.
uint32_t napp_list(char names[][NAPP_MAX_NAME], uint32_t max_names);

// Reads Start Menu metadata for a /bin application. Legacy applications with
// no category retain the historical visibility behavior.
bool napp_get_start_menu_info(const char* name, bool* pinned,
                              char* category, uint32_t category_capacity);

// Returns whether the named /bin application should appear in the Start Menu.
bool napp_should_show_in_start_menu(const char* name);

// Advances periodic tick callbacks for all registered NAPP windows.
// Called from the kernel main loop.
void napp_update_ticks();

// Decodes /startup.wav ahead of time (call after napp_init, while booting).
void napp_prepare_startup_sound();

// Plays the prepared startup chime asynchronously (no-op when missing).
void napp_play_startup_sound();

// Releases an application's resident image and window slots when its last
// window is closed by the window manager.
void napp_process_window_closed(uint32_t process_id);
int64_t napp_user_gui_syscall(uint64_t number, uint64_t arg0, uint64_t arg1,
                              uint64_t arg2, uint64_t arg3, uint64_t arg4);
void napp_user_gui_task_exit(uint32_t task_id);

bool napp_exists(const char* name);

// Loads a flat binary from an absolute FAT rootfs path and runs it.
// Used by the shell to execute /bin/<name> and /sbin/<name> commands.
bool napp_run_path(const char* path, int argc, const char* const* argv, int* exit_code);
bool napp_exists_path(const char* path);

// Loads /bin/<name>/<name>.napp and runs it. Returns false when it cannot be started.
bool napp_run(const char* name, int* exit_code);
bool napp_run_with_args(const char* name, int argc, const char* const* argv,
                        int* exit_code);
bool napp_open_file_in_suaedit(const char* path);
bool napp_open_directory_in_file_explorer(const char* path);
bool napp_print_to_terminal(const char* text);

extern void (*napp_print_redirect_cb)(char);
extern void (*napp_print_redirect_colored_cb)(char, uint32_t);

// Lists flat-binary commands found in the rootfs /sbin folder.
// Fills descriptions[] and help_texts[] from each command's NAPP header.
// Older binaries without help text receive an empty help_texts[] entry.
uint32_t napp_list_sbin(char names[][NAPP_MAX_NAME],
                        char descriptions[][NAPP_MAX_NAME],
                        char help_texts[][NAPP_HELP_TEXT_LENGTH],
                        uint32_t max_names);

// Path sync between shell's current_path and napp runtime
const char* napp_get_current_path(void);
void napp_set_current_path(const char* path);
