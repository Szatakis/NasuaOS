#pragma once
#include <cstdint>

// CMD Colors
extern const char* CMD_TEXT_WHITE;
extern const char* CMD_TEXT_RED;
extern const char* CMD_TEXT_GREEN;
extern const char* CMD_TEXT_BLUE;
extern const char* CMD_TEXT_YELLOW;
extern const char* CMD_TEXT_GRAY;
extern const char* CMD_TERM_INFO;
extern const char* CMD_TERM_WARN;
extern const char* CMD_TERM_ERROR;

// BASIC
inline constexpr uint32_t COLOR_BLACK               = 0xFF000000;
inline uint32_t COLOR_WHITE                         = 0xFFFFFFFF;
inline constexpr uint32_t COLOR_RED                 = 0xFFFF5555;
inline constexpr uint32_t COLOR_GREEN               = 0xFF59E81B;
inline constexpr uint32_t COLOR_BLUE                = 0xFF59AEED;
inline constexpr uint32_t COLOR_YELLOW              = 0xFFFFD966;
inline uint32_t COLOR_GRAY                          = 0xFFAAAAAA;
inline constexpr uint32_t COLOR_DARK_GRAY           = 0xFF555555;
inline constexpr uint32_t COLOR_LIGHT_GRAY          = 0xFFCCCCCC;

// NasuaOS UI CORE 
inline uint32_t COLOR_NASUA_BG                      = 0xFF121826;
inline uint32_t COLOR_NASUA_TASKBAR                 = 0xFF010102;
inline uint32_t COLOR_NASUA_START_MENU              = 0xFF1A1A24;
inline uint32_t COLOR_NASUA_START_MENU_P            = 0xFF101017;
inline uint32_t COLOR_NASUA_DARK                    = 0xFF1C242F;
inline uint32_t COLOR_NASUA_DARKER                  = 0xFF161E29;
inline uint32_t COLOR_NASUA_LIGHT                   = 0xFFE0E0E0;
inline uint32_t COLOR_NASUA_HIGHLIGHT               = 0xFFFFFFFF;
inline constexpr uint32_t COLOR_MOUSE               = 0xFFFFFFFF;

// WINDOW ELEMENTS 
inline uint32_t COLOR_TITLEBAR                    = 0xFF2B3140;
inline uint32_t COLOR_TITLEBAR_INACTIVE           = 0xFF333A4A;
inline uint32_t COLOR_WINDOW                      = 0xFF1A1F2C;
inline uint32_t COLOR_BORDER                      = 0xFF2D3748;
inline uint32_t COLOR_BUTTON_FACE                 = 0xFF262D3D;
inline uint32_t COLOR_BUTTON_SHADOW               = 0xFF11141C;
inline uint32_t COLOR_BUTTON_HL                   = 0xFF3B445B;

// TERMINAL COLORS 
inline constexpr uint32_t COLOR_TERM_INFO           = 0xFF7EC2D6;
inline constexpr uint32_t COLOR_TERM_WARN           = 0xFFEBCB8B;
inline constexpr uint32_t COLOR_TERM_ERROR          = 0xFFBF616A;

// SHADOWS / DEPTH 
inline uint32_t COLOR_SHADOW                        = 0xFF1C242F;
inline uint32_t COLOR_HARD_SHADOW                   = 0xFF161E29;

inline void set_gui_theme_colors(bool dark)
{
    COLOR_WHITE = dark ? 0xFFFFFFFF : 0xFF202833;
    COLOR_GRAY = dark ? 0xFFAAAAAA : 0xFF687383;

    COLOR_NASUA_BG = dark ? 0xFF121826 : 0xFFF1F4F8;
    COLOR_NASUA_TASKBAR = dark ? 0xFF010102 : 0xFFE2E8F0;
    COLOR_NASUA_START_MENU = dark ? 0xFF1A1A24 : 0xFFFFFFFF;
    COLOR_NASUA_START_MENU_P = dark ? 0xFF101017 : 0xFFF4F6F9;
    COLOR_NASUA_DARK = dark ? 0xFF1C242F : 0xFFE7ECF2;
    COLOR_NASUA_DARKER = dark ? 0xFF161E29 : 0xFFDCE3EB;
    COLOR_NASUA_LIGHT = dark ? 0xFFE0E0E0 : 0xFF303A48;
    COLOR_NASUA_HIGHLIGHT = dark ? 0xFFFFFFFF : 0xFF17212E;

    COLOR_TITLEBAR = dark ? 0xFF2B3140 : 0xFFE2E8F0;
    COLOR_TITLEBAR_INACTIVE = dark ? 0xFF333A4A : 0xFFD6DDE6;
    COLOR_WINDOW = dark ? 0xFF1A1F2C : 0xFFF8FAFC;
    COLOR_BORDER = dark ? 0xFF2D3748 : 0xFFB8C3D0;
    COLOR_BUTTON_FACE = dark ? 0xFF262D3D : 0xFFE5EAF1;
    COLOR_BUTTON_SHADOW = dark ? 0xFF11141C : 0xFFCBD4DF;
    COLOR_BUTTON_HL = dark ? 0xFF3B445B : 0xFFD4DDE8;
    COLOR_SHADOW = dark ? 0xFF1C242F : 0xFFE1E7EE;
    COLOR_HARD_SHADOW = dark ? 0xFF161E29 : 0xFFD2DAE4;
}