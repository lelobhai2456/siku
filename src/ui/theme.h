#pragma once
#include <d2d1.h>
#include <cstdint>

namespace zephyr::ui {

inline D2D1_COLOR_F hex_color(uint32_t rgb, float alpha = 1.0f) {
    return D2D1::ColorF(
        ((rgb >> 16) & 0xFF) / 255.0f,
        ((rgb >> 8) & 0xFF) / 255.0f,
        (rgb & 0xFF) / 255.0f,
        alpha
    );
}

struct Theme {
    bool is_dark;
    D2D1_COLOR_F bg_main;
    D2D1_COLOR_F bg_sidebar;
    D2D1_COLOR_F bg_elevated;
    D2D1_COLOR_F bg_hover;
    D2D1_COLOR_F bg_active_item;
    D2D1_COLOR_F bg_user_bubble;
    D2D1_COLOR_F bg_code;
    D2D1_COLOR_F bg_code_header;
    D2D1_COLOR_F bg_inline_code;
    D2D1_COLOR_F bg_composer;
    D2D1_COLOR_F bg_error;

    D2D1_COLOR_F border;
    D2D1_COLOR_F border_focus;

    D2D1_COLOR_F text_primary;
    D2D1_COLOR_F text_secondary;
    D2D1_COLOR_F text_muted;
    D2D1_COLOR_F text_error;
    D2D1_COLOR_F text_code;

    D2D1_COLOR_F accent;          // Frost Pink
    D2D1_COLOR_F accent_hover;
    D2D1_COLOR_F accent_alt;      // Ice Snow Blue
    D2D1_COLOR_F collar_red;      // Active Mic / Live Indicator
    D2D1_COLOR_F send_btn_bg;
    D2D1_COLOR_F send_btn_fg;
    D2D1_COLOR_F selection_bg;
    D2D1_COLOR_F link;
    D2D1_COLOR_F scrollbar;

    // Syntax highlighting palette (Pink & Winter Frost)
    D2D1_COLOR_F syn_keyword;
    D2D1_COLOR_F syn_type;
    D2D1_COLOR_F syn_string;
    D2D1_COLOR_F syn_comment;
    D2D1_COLOR_F syn_number;
    D2D1_COLOR_F syn_function;
    D2D1_COLOR_F syn_preproc;

    // GDI colors for native EDIT controls & DWM titlebar
    COLORREF gdi_composer_bg;
    COLORREF gdi_composer_fg;
    COLORREF gdi_search_bg;
    COLORREF gdi_search_fg;
    COLORREF gdi_caption_bg;
};

// Siku — Frosted Pink Twilight (Dark Winter Mode)
inline Theme make_dark_theme() {
    Theme t{};
    t.is_dark        = true;
    t.bg_main        = hex_color(0x16111F);
    t.bg_sidebar     = hex_color(0x0F0B16);
    t.bg_elevated    = hex_color(0x231A30);
    t.bg_hover       = hex_color(0x2F2240);
    t.bg_active_item = hex_color(0x3B274C);
    t.bg_user_bubble = hex_color(0x3A2246);
    t.bg_code        = hex_color(0x0B0812);
    t.bg_code_header = hex_color(0x1B1427);
    t.bg_inline_code = hex_color(0x312340);
    t.bg_composer    = hex_color(0x221930);
    t.bg_error       = hex_color(0x451629);

    t.border         = hex_color(0x413054);
    t.border_focus   = hex_color(0xF472B6);

    t.text_primary   = hex_color(0xFFF5FA);
    t.text_secondary = hex_color(0xE2CFE6);
    t.text_muted     = hex_color(0xA48CB2);
    t.text_error     = hex_color(0xFDA4AF);
    t.text_code      = hex_color(0xF5E9FA);

    t.accent         = hex_color(0xF472B6); // Winter Frost Pink
    t.accent_hover   = hex_color(0xF9A8D4);
    t.accent_alt     = hex_color(0xBAE6FD); // Crisp Ice Snow Blue
    t.collar_red     = hex_color(0xFB7185); // Berry Rose Live Dot
    t.send_btn_bg    = hex_color(0xF472B6);
    t.send_btn_fg    = hex_color(0x16111F);
    t.selection_bg   = hex_color(0xF472B6, 0.30f);
    t.link           = hex_color(0x7DD3FC);
    t.scrollbar      = hex_color(0xF472B6, 0.40f);

    t.syn_keyword    = hex_color(0xF472B6); // Pink
    t.syn_type       = hex_color(0x7DD3FC); // Frost Cyan
    t.syn_string     = hex_color(0xA7F3D0); // Ice Mint
    t.syn_comment    = hex_color(0x816F94); // Winter Lavender
    t.syn_number     = hex_color(0xFDE68A); // Soft Gold
    t.syn_function   = hex_color(0xBAE6FD); // Snow Blue
    t.syn_preproc    = hex_color(0xE879F9); // Frost Orchid

    t.gdi_composer_bg = RGB(0x22, 0x19, 0x30);
    t.gdi_composer_fg = RGB(0xFF, 0xF5, 0xFA);
    t.gdi_search_bg   = RGB(0x1B, 0x14, 0x26);
    t.gdi_search_fg   = RGB(0xFF, 0xF5, 0xFA);
    t.gdi_caption_bg  = RGB(0x0F, 0x0B, 0x16);
    return t;
}

// Siku — Winter Sakura Snow (Light Frost Mode)
inline Theme make_light_theme() {
    Theme t{};
    t.is_dark        = false;
    t.bg_main        = hex_color(0xFFF6FA);
    t.bg_sidebar     = hex_color(0xFDECF3);
    t.bg_elevated    = hex_color(0xFFFFFF);
    t.bg_hover       = hex_color(0xFAE1EC);
    t.bg_active_item = hex_color(0xF6CCE0);
    t.bg_user_bubble = hex_color(0xFBE4EF);
    t.bg_code        = hex_color(0xF9F4FA);
    t.bg_code_header = hex_color(0xF3E6F0);
    t.bg_inline_code = hex_color(0xF5E3EE);
    t.bg_composer    = hex_color(0xFFFFFF);
    t.bg_error       = hex_color(0xFFF1F2);

    t.border         = hex_color(0xECC7D9);
    t.border_focus   = hex_color(0xDB2777);

    t.text_primary   = hex_color(0x2B1526);
    t.text_secondary = hex_color(0x5E3854);
    t.text_muted     = hex_color(0x986F8D);
    t.text_error     = hex_color(0xE11D48);
    t.text_code      = hex_color(0x361E32);

    t.accent         = hex_color(0xDB2777); // Vivid Rose Pink
    t.accent_hover   = hex_color(0xBE185D);
    t.accent_alt     = hex_color(0x0EA5E9); // Glacier Sky Blue
    t.collar_red     = hex_color(0xE11D48);
    t.send_btn_bg    = hex_color(0xDB2777);
    t.send_btn_fg    = hex_color(0xFFFFFF);
    t.selection_bg   = hex_color(0xDB2777, 0.20f);
    t.link           = hex_color(0x0284C7);
    t.scrollbar      = hex_color(0xEC4899, 0.38f);

    t.syn_keyword    = hex_color(0xBE185D);
    t.syn_type       = hex_color(0x0284C7);
    t.syn_string     = hex_color(0x15803D);
    t.syn_comment    = hex_color(0x9A7B92);
    t.syn_number     = hex_color(0xC2410C);
    t.syn_function   = hex_color(0x7C3AED);
    t.syn_preproc    = hex_color(0xC026D3);

    t.gdi_composer_bg = RGB(0xFF, 0xFF, 0xFF);
    t.gdi_composer_fg = RGB(0x2B, 0x15, 0x26);
    t.gdi_search_bg   = RGB(0xFF, 0xFF, 0xFF);
    t.gdi_search_fg   = RGB(0x2B, 0x15, 0x26);
    t.gdi_caption_bg  = RGB(0xFD, 0xEC, 0xF3);
    return t;
}

} // namespace zephyr::ui
