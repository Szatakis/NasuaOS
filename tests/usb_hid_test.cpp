#include <assert.h>
#include <stddef.h>
#include <stdint.h>

#include "drivers/usb/functions/usb.hpp"

namespace
{
    uint8_t scancodes[32];
    size_t scancode_count = 0;
    int32_t mouse_dx = 0;
    int32_t mouse_dy = 0;
    uint8_t mouse_buttons = 0;
    int8_t mouse_wheel = 0;
}

namespace Keyboard
{
    void handle_scancode(uint8_t scancode)
    {
        assert(scancode_count < sizeof(scancodes));
        scancodes[scancode_count++] = scancode;
    }
}

namespace Mouse
{
    void handle_usb_report(int32_t dx, int32_t dy, uint8_t buttons, int8_t wheel)
    {
        mouse_dx = dx;
        mouse_dy = dy;
        mouse_buttons = buttons;
        mouse_wheel = wheel;
    }
}

int main()
{
    const uint8_t configuration[] = {
        9, 2, 59, 0, 2, 1, 0, 0x80, 50,
        9, 4, 0, 0, 1, 3, 1, 1, 0,
        9, 0x21, 0x11, 0x01, 0, 1, 0x22, 63, 0,
        7, 5, 0x81, 3, 8, 0, 10,
        9, 4, 1, 0, 1, 3, 1, 2, 0,
        9, 0x21, 0x11, 0x01, 0, 1, 0x22, 50, 0,
        7, 5, 0x82, 3, 4, 0, 8
    };
    Usb::BootHidEndpoint endpoints[2] = {};
    size_t endpoint_count = 0;
    assert(Usb::find_boot_hid_endpoints(configuration, sizeof(configuration),
                                        endpoints, 2, endpoint_count));
    assert(endpoint_count == 2);
    assert(endpoints[0].interface_number == 0);
    assert(endpoints[0].protocol == 1);
    assert(endpoints[0].endpoint_address == 0x81);
    assert(endpoints[0].max_packet_size == 8);
    assert(endpoints[0].interval == 10);
    assert(endpoints[1].interface_number == 1);
    assert(endpoints[1].protocol == 2);
    assert(endpoints[1].endpoint_address == 0x82);
    assert(endpoints[1].max_packet_size == 4);
    assert(endpoints[1].interval == 8);

    uint8_t malformed[sizeof(configuration)];
    for (size_t i = 0; i < sizeof(configuration); ++i)
    {
        malformed[i] = configuration[i];
    }
    malformed[9] = 1;
    assert(!Usb::find_boot_hid_endpoints(malformed, sizeof(malformed),
                                         endpoints, 2, endpoint_count));
    assert(!Usb::find_boot_hid_endpoints(configuration, sizeof(configuration),
                                         endpoints, 1, endpoint_count));

    assert(!Usb::handle_boot_keyboard_report(0, nullptr, 8));
    const uint8_t too_short[] = {0, 0, 4};
    assert(!Usb::handle_boot_keyboard_report(0, too_short, sizeof(too_short)));
    assert(!Usb::handle_boot_keyboard_report(8, too_short, sizeof(too_short)));

    const uint8_t pressed[] = {0x02, 0, 0x04, 0, 0, 0, 0, 0};
    assert(Usb::handle_boot_keyboard_report(0, pressed, sizeof(pressed)));
    assert(scancode_count == 2);
    assert(scancodes[0] == 0x2A);
    assert(scancodes[1] == 0x1E);

    const uint8_t released[] = {0x02, 0, 0, 0, 0, 0, 0, 0};
    assert(Usb::handle_boot_keyboard_report(0, released, sizeof(released)));
    assert(scancode_count == 3);
    assert(scancodes[2] == 0x9E);

    const uint8_t rollover[] = {0, 0, 1, 0, 0, 0, 0, 0};
    assert(!Usb::handle_boot_keyboard_report(0, rollover, sizeof(rollover)));
    assert(scancode_count == 3);

    Usb::reset_hid_state(0);
    assert(scancode_count == 4);
    assert(scancodes[3] == 0xAA);

    const uint8_t arrow_pressed[] = {0, 0, 0x52, 0, 0, 0, 0, 0};
    assert(Usb::handle_boot_keyboard_report(0, arrow_pressed, sizeof(arrow_pressed)));
    assert(scancodes[4] == 0xE0);
    assert(scancodes[5] == 0x48);

    const uint8_t mouse_report[] = {0x05, 3, 2, 1};
    assert(Usb::handle_boot_mouse_report(0, mouse_report, sizeof(mouse_report)));
    assert(mouse_dx == 3);
    assert(mouse_dy == -2);
    assert(mouse_buttons == 0x05);
    assert(mouse_wheel == 1);
    assert(!Usb::handle_boot_mouse_report(0, mouse_report, 2));
    assert(!Usb::handle_boot_mouse_report(8, mouse_report, sizeof(mouse_report)));
    return 0;
}
