#include "usb.hpp"

#include "drivers/keyboard/driver.hpp"
#include "drivers/mouse/driver.hpp"

namespace Usb
{
    namespace
    {
        constexpr uint8_t MAX_HID_DEVICES = 8;

        struct KeyboardState
        {
            uint8_t modifiers;
            uint8_t keys[6];
        };

        static KeyboardState keyboard_states[MAX_HID_DEVICES] = {};

        static bool is_key_down(const uint8_t* keys, uint8_t usage)
        {
            for (uint8_t i = 0; i < 6; ++i)
            {
                if (keys[i] == usage)
                {
                    return true;
                }
            }
            return false;
        }

        static bool usage_to_scancode(uint8_t usage, uint8_t& scancode, bool& extended)
        {
            extended = false;
            switch (usage)
            {
                case 0x04: scancode = 0x1E; return true;
                case 0x05: scancode = 0x30; return true;
                case 0x06: scancode = 0x2E; return true;
                case 0x07: scancode = 0x20; return true;
                case 0x08: scancode = 0x12; return true;
                case 0x09: scancode = 0x21; return true;
                case 0x0A: scancode = 0x22; return true;
                case 0x0B: scancode = 0x23; return true;
                case 0x0C: scancode = 0x17; return true;
                case 0x0D: scancode = 0x24; return true;
                case 0x0E: scancode = 0x25; return true;
                case 0x0F: scancode = 0x26; return true;
                case 0x10: scancode = 0x32; return true;
                case 0x11: scancode = 0x31; return true;
                case 0x12: scancode = 0x18; return true;
                case 0x13: scancode = 0x19; return true;
                case 0x14: scancode = 0x10; return true;
                case 0x15: scancode = 0x13; return true;
                case 0x16: scancode = 0x1F; return true;
                case 0x17: scancode = 0x14; return true;
                case 0x18: scancode = 0x16; return true;
                case 0x19: scancode = 0x2F; return true;
                case 0x1A: scancode = 0x11; return true;
                case 0x1B: scancode = 0x2D; return true;
                case 0x1C: scancode = 0x15; return true;
                case 0x1D: scancode = 0x2C; return true;
                case 0x1E: scancode = 0x02; return true;
                case 0x1F: scancode = 0x03; return true;
                case 0x20: scancode = 0x04; return true;
                case 0x21: scancode = 0x05; return true;
                case 0x22: scancode = 0x06; return true;
                case 0x23: scancode = 0x07; return true;
                case 0x24: scancode = 0x08; return true;
                case 0x25: scancode = 0x09; return true;
                case 0x26: scancode = 0x0A; return true;
                case 0x27: scancode = 0x0B; return true;
                case 0x28: scancode = 0x1C; return true;
                case 0x29: scancode = 0x01; return true;
                case 0x2A: scancode = 0x0E; return true;
                case 0x2B: scancode = 0x0F; return true;
                case 0x2C: scancode = 0x39; return true;
                case 0x2D: scancode = 0x0C; return true;
                case 0x2E: scancode = 0x0D; return true;
                case 0x2F: scancode = 0x1A; return true;
                case 0x30: scancode = 0x1B; return true;
                case 0x31: scancode = 0x2B; return true;
                case 0x33: scancode = 0x27; return true;
                case 0x34: scancode = 0x28; return true;
                case 0x35: scancode = 0x29; return true;
                case 0x36: scancode = 0x33; return true;
                case 0x37: scancode = 0x34; return true;
                case 0x38: scancode = 0x35; return true;
                case 0x39: scancode = 0x3A; return true;
                case 0x3A: scancode = 0x3B; return true;
                case 0x3B: scancode = 0x3C; return true;
                case 0x3C: scancode = 0x3D; return true;
                case 0x3D: scancode = 0x3E; return true;
                case 0x3E: scancode = 0x3F; return true;
                case 0x3F: scancode = 0x40; return true;
                case 0x40: scancode = 0x41; return true;
                case 0x41: scancode = 0x42; return true;
                case 0x42: scancode = 0x43; return true;
                case 0x43: scancode = 0x44; return true;
                case 0x44: scancode = 0x57; return true;
                case 0x45: scancode = 0x58; return true;
                case 0x46: scancode = 0x37; extended = true; return true;
                case 0x47: scancode = 0x46; return true;
                case 0x49: scancode = 0x52; extended = true; return true;
                case 0x4A: scancode = 0x47; extended = true; return true;
                case 0x4B: scancode = 0x49; extended = true; return true;
                case 0x4C: scancode = 0x53; extended = true; return true;
                case 0x4D: scancode = 0x4F; extended = true; return true;
                case 0x4E: scancode = 0x51; extended = true; return true;
                case 0x4F: scancode = 0x4D; extended = true; return true;
                case 0x50: scancode = 0x4B; extended = true; return true;
                case 0x51: scancode = 0x50; extended = true; return true;
                case 0x52: scancode = 0x48; extended = true; return true;
                case 0x53: scancode = 0x45; return true;
                case 0x54: scancode = 0x35; extended = true; return true;
                case 0x55: scancode = 0x37; return true;
                case 0x56: scancode = 0x4A; return true;
                case 0x57: scancode = 0x4E; return true;
                case 0x58: scancode = 0x1C; extended = true; return true;
                default: return false;
            }
        }

        static void emit_key(uint8_t usage, bool pressed)
        {
            uint8_t scancode = 0;
            bool extended = false;
            if (!usage_to_scancode(usage, scancode, extended))
            {
                return;
            }

#if defined(__x86_64__)
            if (extended)
            {
                Keyboard::handle_scancode(0xE0);
            }
            Keyboard::handle_scancode(pressed ? scancode : static_cast<uint8_t>(scancode | 0x80));
#else
            (void)pressed;
#endif
        }

        static void emit_modifier(uint8_t index, bool pressed)
        {
            static constexpr uint8_t scancodes[8] = {
                0x1D, 0x2A, 0x38, 0x5B, 0x1D, 0x36, 0x38, 0x5C
            };
            static constexpr bool extended[8] = {
                false, false, false, true, true, false, true, true
            };
            if (extended[index])
            {
#if defined(__x86_64__)
                Keyboard::handle_scancode(0xE0);
#endif
            }
#if defined(__x86_64__)
            Keyboard::handle_scancode(
                pressed ? scancodes[index]
                        : static_cast<uint8_t>(scancodes[index] | 0x80));
#else
            (void)pressed;
#endif
        }
    }

    bool handle_boot_keyboard_report(uint8_t device_slot, const uint8_t* report,
                                     size_t length)
    {
        if (device_slot >= MAX_HID_DEVICES || report == nullptr || length < 8)
        {
            return false;
        }

        for (size_t i = 2; i < 8; ++i)
        {
            if (report[i] == 1)
            {
                return false;
            }
        }

        KeyboardState& state = keyboard_states[device_slot];
        for (uint8_t bit = 0; bit < 8; ++bit)
        {
            const bool was_pressed = (state.modifiers & (1u << bit)) != 0;
            const bool is_pressed = (report[0] & (1u << bit)) != 0;
            if (was_pressed != is_pressed)
            {
                emit_modifier(bit, is_pressed);
            }
        }

        for (uint8_t i = 0; i < 6; ++i)
        {
            const uint8_t usage = state.keys[i];
            bool duplicate = false;
            for (uint8_t previous = 0; previous < i; ++previous)
            {
                duplicate |= state.keys[previous] == usage;
            }
            if (usage != 0 && !duplicate && !is_key_down(report + 2, usage))
            {
                emit_key(usage, false);
            }
        }
        for (uint8_t i = 0; i < 6; ++i)
        {
            const uint8_t usage = report[i + 2];
            bool duplicate = false;
            for (uint8_t previous = 0; previous < i; ++previous)
            {
                duplicate |= report[previous + 2] == usage;
            }
            if (usage != 0 && !duplicate && !is_key_down(state.keys, usage))
            {
                emit_key(usage, true);
            }
        }

        state.modifiers = report[0];
        for (uint8_t i = 0; i < 6; ++i)
        {
            state.keys[i] = report[i + 2];
        }
        return true;
    }

    bool handle_boot_mouse_report(uint8_t device_slot, const uint8_t* report,
                                  size_t length)
    {
        if (device_slot >= MAX_HID_DEVICES || report == nullptr || length < 3)
        {
            return false;
        }

        const int8_t wheel = length >= 4 ? static_cast<int8_t>(report[3]) : 0;
        const int32_t dx = static_cast<int8_t>(report[1]);
        const int32_t dy = -static_cast<int32_t>(static_cast<int8_t>(report[2]));
        Mouse::handle_usb_report(dx, dy, report[0], wheel);
        return true;
    }

    void reset_hid_state(uint8_t device_slot)
    {
        if (device_slot < MAX_HID_DEVICES)
        {
            KeyboardState& state = keyboard_states[device_slot];
            for (uint8_t bit = 0; bit < 8; ++bit)
            {
                if ((state.modifiers & (1u << bit)) != 0)
                {
                    emit_modifier(bit, false);
                }
            }
            for (uint8_t i = 0; i < 6; ++i)
            {
                if (state.keys[i] != 0)
                {
                    emit_key(state.keys[i], false);
                }
            }
            keyboard_states[device_slot] = {};
        }
    }
}
