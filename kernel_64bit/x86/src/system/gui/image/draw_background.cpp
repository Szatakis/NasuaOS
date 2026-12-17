#include "system/gui/gui.hpp"
#include "system/gui/vars/colors.hpp"
#include "drivers/gpu/driver.hpp"
#include "drivers/memory/driver.hpp"
#include "drivers/uart/driver.hpp"
#include "system/filesystem/fat/fat.hpp"
#include "system/filesystem/clawfs/clawfs.hpp"
#include "system/authentication/authentication.hpp"
#include "system/sysfunc/logger/logger.hpp"
#include "libs/png/png.hpp"

extern fat_volume rootfs_volume;
extern bool rootfs_mounted;

namespace
{
    constexpr char WALLPAPER_LIGHT_PATH[] = "/home/user/images/background_light.png";
    constexpr char WALLPAPER_DARK_PATH[] = "/home/user/images/background_dark.png";

    uint32_t* background_buffer = nullptr;
    size_t background_pitch = 0;
    bool initialized = false;

    void* wallpaper_allocate(size_t size)
    {
        return Memory::heap::kmalloc(size);
    }

    void wallpaper_deallocate(void* memory)
    {
        Memory::heap::kfree(memory);
    }

    void report_wallpaper_error(const char* message)
    {
        Uart::puts("[GUI] ");
        Uart::puts(message);
        Uart::puts("\n");
        log(WARN, "GUI", message);
    }

    bool load_wallpaper()
    {
        if (background_buffer != nullptr && Gpu::fb != nullptr)
        {
            for (size_t y = 0; y < Gpu::fb->height; ++y)
            {
                for (size_t x = 0; x < background_pitch; ++x)
                {
                    background_buffer[y * background_pitch + x] = COLOR_NASUA_BG;
                }
            }
        }

        if (!rootfs_mounted)
        {
            report_wallpaper_error("Root filesystem unavailable; using solid background");
            return false;
        }

        const char* wallpaper_path = desktop_dark_mode
            ? WALLPAPER_DARK_PATH
            : WALLPAPER_LIGHT_PATH;

        fat_entry_info info{};
        if (!fat_stat(&rootfs_volume, wallpaper_path, &info) || info.directory ||
            info.size == 0)
        {
            report_wallpaper_error("Wallpaper PNG missing or invalid; using solid background");
            return false;
        }

        uint8_t* png = static_cast<uint8_t*>(Memory::heap::kmalloc(info.size));
        if (png == nullptr)
        {
            report_wallpaper_error("Unable to allocate wallpaper PNG buffer");
            return false;
        }

        uint32_t read_size = 0;
        if (!fat_read_file(&rootfs_volume, wallpaper_path, png, info.size, &read_size) ||
            read_size != info.size)
        {
            Memory::heap::kfree(png);
            report_wallpaper_error("Unable to read wallpaper PNG");
            return false;
        }

        const Nasua::Png::Allocator allocator =
        {
            wallpaper_allocate,
            wallpaper_deallocate
        };
        Nasua::Png::Image decoded{};
        if (!Nasua::Png::decode(png, info.size, allocator, &decoded))
        {
            Memory::heap::kfree(png);
            report_wallpaper_error("PNG wallpaper decoding failed");
            return false;
        }
        Memory::heap::kfree(png);

        const size_t width = Gpu::fb->width;
        const size_t height = Gpu::fb->height;
        for (size_t y = 0; y < height; ++y)
        {
            const uint32_t source_y = static_cast<uint32_t>(
                static_cast<uint64_t>(y) * decoded.height / height);
            for (size_t x = 0; x < width; ++x)
            {
                const uint32_t source_x = static_cast<uint32_t>(
                    static_cast<uint64_t>(x) * decoded.width / width);
                const uint64_t source_offset =
                    (static_cast<uint64_t>(source_y) * decoded.width + source_x) * 4;
                const uint8_t* rgba = decoded.rgba + source_offset;
                background_buffer[y * background_pitch + x] =
                    (static_cast<uint32_t>(rgba[3]) << 24) |
                    (static_cast<uint32_t>(rgba[0]) << 16) |
                    (static_cast<uint32_t>(rgba[1]) << 8) |
                    static_cast<uint32_t>(rgba[2]);
            }
        }

        Nasua::Png::release(&decoded, allocator);
        Uart::puts("[GUI] Decoded PNG wallpaper from rootfs\n");
        log(INFO, "GUI", "Decoded PNG wallpaper from rootfs");
        return true;
    }

    bool build_settings_path(char* path, size_t capacity)
    {
        const char* username = auth_current_username();
        if (path == nullptr || capacity == 0 || username == nullptr)
        {
            return false;
        }

        constexpr char prefix[] = "/home/";
        constexpr char suffix[] = "/settings.cfg";
        size_t index = 0;
        for (size_t i = 0; prefix[i] != '\0'; ++i)
        {
            if (index + 1 >= capacity)
            {
                return false;
            }
            path[index++] = prefix[i];
        }
        for (size_t i = 0; username[i] != '\0'; ++i)
        {
            if (index + sizeof(suffix) >= capacity || username[i] == '/' || username[i] == '\\')
            {
                return false;
            }
            path[index++] = username[i];
        }
        for (size_t i = 0; suffix[i] != '\0'; ++i)
        {
            if (index + 1 >= capacity)
            {
                return false;
            }
            path[index++] = suffix[i];
        }
        path[index] = '\0';
        return true;
    }

    bool persist_desktop_settings()
    {
        char path[96];
        if (!build_settings_path(path, sizeof(path)))
        {
            return false;
        }
        const char* contents = desktop_dark_mode ? "theme=dark\n" : "theme=light\n";
        const uint32_t length = desktop_dark_mode ? 11 : 12;
        if (!clawfs_write_file(path, contents, length))
        {
            report_wallpaper_error("Unable to save desktop theme preference");
            return false;
        }
        return true;
    }

    bool matches_setting(const char* contents, uint32_t length,
                         const char* expected, uint32_t expected_length)
    {
        for (uint32_t i = 0; i < expected_length; ++i)
        {
            if (contents[i] != expected[i])
            {
                return false;
            }
        }
        return length == expected_length ||
            (length == expected_length + 1 && contents[expected_length] == '\n');
    }
}

size_t bar_h = 36;
size_t bar_h_scaled = 0;

bool desktop_dark_mode = true;

bool set_desktop_dark_mode(bool dark)
{
    const bool changed = dark != desktop_dark_mode;
    desktop_dark_mode = dark;
    set_gui_theme_colors(dark);
    if (changed && background_buffer != nullptr && Gpu::fb != nullptr)
    {
        load_wallpaper();
    }
    return persist_desktop_settings();
}

void load_desktop_settings()
{
    char path[96];
    if (!build_settings_path(path, sizeof(path)))
    {
        return;
    }

    char contents[32] = {};
    uint32_t length = 0;
    if (!clawfs_read_file(path, contents, sizeof(contents) - 1, &length) ||
        length >= sizeof(contents))
    {
        return;
    }
    contents[length] = '\0';

    bool dark = desktop_dark_mode;
    if (matches_setting(contents, length, "theme=light", 11))
    {
        dark = false;
    }
    else if (matches_setting(contents, length, "theme=dark", 10))
    {
        dark = true;
    }
    else
    {
        return;
    }

    const bool changed = dark != desktop_dark_mode;
    desktop_dark_mode = dark;
    set_gui_theme_colors(dark);
    if (changed && background_buffer != nullptr && Gpu::fb != nullptr)
    {
        load_wallpaper();
    }
}

void image_init()
{
    if (initialized)
    {
        return;
    }
    initialized = true;
    set_gui_theme_colors(desktop_dark_mode);

    if (Gpu::fb == nullptr)
    {
        report_wallpaper_error("Framebuffer unavailable; skipping wallpaper setup");
        return;
    }

    const size_t width = Gpu::fb->width;
    const size_t height = Gpu::fb->height;
    background_pitch = Gpu::get_backbuffer_pitch();
    if (width == 0 || height == 0 || background_pitch < width ||
        height > Gpu::get_backbuffer_height())
    {
        report_wallpaper_error("Unsupported framebuffer dimensions");
        return;
    }

    if (height > static_cast<size_t>(-1) / background_pitch / sizeof(uint32_t))
    {
        report_wallpaper_error("Framebuffer dimensions overflow background buffer");
        return;
    }
    const size_t background_size = background_pitch * height * sizeof(uint32_t);
    background_buffer = static_cast<uint32_t*>(Memory::heap::kmalloc(background_size));
    if (background_buffer == nullptr)
    {
        report_wallpaper_error("Unable to allocate background buffer");
        return;
    }

    bar_h_scaled = (bar_h * height) / 720;
    if (bar_h > bar_h_scaled)
    {
        bar_h = bar_h + bar_h_scaled;
        bar_h_scaled = bar_h - bar_h_scaled;
        bar_h = bar_h - bar_h_scaled;
    }

    for (size_t y = 0; y < height; ++y)
    {
        for (size_t x = 0; x < background_pitch; ++x)
        {
            background_buffer[y * background_pitch + x] = COLOR_NASUA_BG;
        }
    }

    load_wallpaper();
}

void draw_background()
{
    if (Gpu::fb == nullptr)
    {
        return;
    }

    uint32_t* backbuffer = Gpu::get_backbuffer();
    if (backbuffer == nullptr)
    {
        return;
    }
    if (background_buffer == nullptr)
    {
        Gpu::clear_screen(COLOR_NASUA_BG);
        return;
    }

    for (size_t y = 0; y < Gpu::fb->height; ++y)
    {
        Memory::memcpy(backbuffer + y * background_pitch,
                       background_buffer + y * background_pitch,
                       Gpu::fb->width * sizeof(uint32_t));
    }
}
