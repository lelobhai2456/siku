#pragma once
#include <d2d1.h>
#include <cmath>

namespace zephyr::ui::icons {

inline void draw_plus(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.6f) {
    rt->DrawLine({cx - r, cy}, {cx + r, cy}, b, w);
    rt->DrawLine({cx, cy - r}, {cx, cy + r}, b, w);
}

inline void draw_send_arrow(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 2.0f) {
    rt->DrawLine({cx, cy + r * 0.75f}, {cx, cy - r * 0.75f}, b, w);
    rt->DrawLine({cx - r * 0.6f, cy - r * 0.1f}, {cx, cy - r * 0.75f}, b, w);
    rt->DrawLine({cx + r * 0.6f, cy - r * 0.1f}, {cx, cy - r * 0.75f}, b, w);
}

inline void draw_stop_square(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float half) {
    rt->FillRoundedRectangle(D2D1::RoundedRect({cx - half, cy - half, cx + half, cy + half}, 2.0f, 2.0f), b);
}

inline void draw_sidebar_toggle(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float half, float w = 1.4f) {
    rt->DrawRoundedRectangle(D2D1::RoundedRect({cx - half, cy - half * 0.8f, cx + half, cy + half * 0.8f}, 2.0f, 2.0f), b, w);
    float sx = cx - half * 0.35f;
    rt->DrawLine({sx, cy - half * 0.8f}, {sx, cy + half * 0.8f}, b, w);
}

inline void draw_copy(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.25f) {
    rt->DrawRoundedRectangle(D2D1::RoundedRect({cx - r * 0.35f, cy - r * 0.35f, cx + r * 0.8f, cy + r * 0.85f}, 1.5f, 1.5f), b, w);
    rt->DrawLine({cx - r * 0.8f, cy + r * 0.35f}, {cx - r * 0.8f, cy - r * 0.75f}, b, w);
    rt->DrawLine({cx - r * 0.8f, cy - r * 0.75f}, {cx + r * 0.3f, cy - r * 0.75f}, b, w);
}

inline void draw_check(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.6f) {
    rt->DrawLine({cx - r * 0.7f, cy + r * 0.05f}, {cx - r * 0.15f, cy + r * 0.6f}, b, w);
    rt->DrawLine({cx - r * 0.15f, cy + r * 0.6f}, {cx + r * 0.75f, cy - r * 0.55f}, b, w);
}

inline void draw_close_x(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.4f) {
    rt->DrawLine({cx - r, cy - r}, {cx + r, cy + r}, b, w);
    rt->DrawLine({cx + r, cy - r}, {cx - r, cy + r}, b, w);
}

inline void draw_regenerate(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.3f) {
    // Minimal circular refresh arc drawn as polyline
    const int segs = 12;
    const float start_a = -0.3f;
    const float end_a = 4.5f;
    D2D1_POINT_2F prev{};
    for (int i = 0; i <= segs; ++i) {
        float t = start_a + (end_a - start_a) * (static_cast<float>(i) / segs);
        D2D1_POINT_2F pt = {cx + std::cos(t) * r, cy + std::sin(t) * r};
        if (i > 0) rt->DrawLine(prev, pt, b, w);
        prev = pt;
    }
    // Arrowhead at end
    rt->DrawLine(prev, {prev.x - r * 0.35f, prev.y - r * 0.45f}, b, w);
    rt->DrawLine(prev, {prev.x + r * 0.48f, prev.y - r * 0.15f}, b, w);
}

inline void draw_gear(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.4f) {
    rt->DrawEllipse(D2D1::Ellipse({cx, cy}, r * 0.45f, r * 0.45f), b, w);
    rt->DrawEllipse(D2D1::Ellipse({cx, cy}, r * 0.8f, r * 0.8f), b, w * 0.9f);
    for (int i = 0; i < 6; ++i) {
        float a = i * (3.14159265f / 3.0f);
        rt->DrawLine(
            {cx + std::cos(a) * r * 0.72f, cy + std::sin(a) * r * 0.72f},
            {cx + std::cos(a) * r * 1.05f, cy + std::sin(a) * r * 1.05f},
            b, w * 1.2f
        );
    }
}

inline void draw_sun(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.4f) {
    rt->DrawEllipse(D2D1::Ellipse({cx, cy}, r * 0.45f, r * 0.45f), b, w);
    for (int i = 0; i < 8; ++i) {
        float a = i * (3.14159265f / 4.0f);
        rt->DrawLine(
            {cx + std::cos(a) * r * 0.72f, cy + std::sin(a) * r * 0.72f},
            {cx + std::cos(a) * r * 1.0f, cy + std::sin(a) * r * 1.0f},
            b, w
        );
    }
}

inline void draw_moon(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.4f) {
    // Stylized crescent using two arcs approximated cleanly
    const int segs = 12;
    D2D1_POINT_2F prev{};
    for (int i = 0; i <= segs; ++i) {
        float a = 0.6f + 4.9f * (static_cast<float>(i) / segs);
        D2D1_POINT_2F pt = {cx + std::cos(a) * r * 0.85f, cy + std::sin(a) * r * 0.85f};
        if (i > 0) rt->DrawLine(prev, pt, b, w);
        prev = pt;
    }
    D2D1_POINT_2F p1 = {cx + std::cos(0.6f) * r * 0.85f, cy + std::sin(0.6f) * r * 0.85f};
    D2D1_POINT_2F p2 = {cx + std::cos(5.5f) * r * 0.85f, cy + std::sin(5.5f) * r * 0.85f};
    D2D1_POINT_2F mid = {cx + r * 0.1f, cy - r * 0.1f};
    rt->DrawLine(p1, mid, b, w * 0.9f);
    rt->DrawLine(mid, p2, b, w * 0.9f);
}

inline void draw_sparkle(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.4f) {
    // Crisp 4-point anime star sparkle
    rt->DrawLine({cx, cy - r}, {cx, cy + r}, b, w);
    rt->DrawLine({cx - r, cy}, {cx + r, cy}, b, w);
    float d = r * 0.34f;
    rt->DrawLine({cx - d, cy - d}, {cx + d, cy + d}, b, w * 0.7f);
    rt->DrawLine({cx + d, cy - d}, {cx - d, cy + d}, b, w * 0.7f);
}

inline void draw_sakura_petal(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float angle_rad) {
    float ca = std::cos(angle_rad);
    float sa = std::sin(angle_rad);
    auto rot = [&](float lx, float ly) -> D2D1_POINT_2F {
        return { cx + lx * ca - ly * sa, cy + lx * sa + ly * ca };
    };
    D2D1_POINT_2F center = rot(0.0f, -r * 0.52f);
    rt->FillEllipse(D2D1::Ellipse(center, r * 0.36f, r * 0.56f), b);
    // Subtle tilted silhouette approximation via a pair of overlapping ellipses (lightweight, zero path alloc)
    D2D1_POINT_2F tip_l = rot(-r * 0.14f, -r * 0.85f);
    D2D1_POINT_2F tip_r = rot( r * 0.14f, -r * 0.85f);
    rt->FillEllipse(D2D1::Ellipse(tip_l, r * 0.16f, r * 0.2f), b);
    rt->FillEllipse(D2D1::Ellipse(tip_r, r * 0.16f, r * 0.2f), b);
}

inline void draw_snowflake(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.6f) {
    // Crisp 6-arm winter snowflake crystal
    for (int i = 0; i < 6; ++i) {
        float a = i * (3.14159265f / 3.0f);
        float ca = std::cos(a), sa = std::sin(a);
        rt->DrawLine({ cx, cy }, { cx + ca * r, cy + sa * r }, b, w);
        // Little frost branch ticks
        float br = r * 0.60f;
        float bx = cx + ca * br;
        float by = cy + sa * br;
        float bl = r * 0.28f;
        float a1 = a + 0.72f, a2 = a - 0.72f;
        rt->DrawLine({ bx, by }, { bx + std::cos(a1) * bl, by + std::sin(a1) * bl }, b, w * 0.8f);
        rt->DrawLine({ bx, by }, { bx + std::cos(a2) * bl, by + std::sin(a2) * bl }, b, w * 0.8f);
    }
}

inline void draw_zephyr_logo(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* b, D2D1_COLOR_F accent, D2D1_COLOR_F ice, float cx, float cy, float r) {
    // Layered winter-pink & ice-blue frost halos (pure vector, 0 KB RAM)
    if (r >= 16.0f) {
        b->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, 0.12f));
        rt->FillEllipse(D2D1::Ellipse({ cx, cy }, r * 1.66f, r * 1.66f), b);
        b->SetColor(D2D1::ColorF(ice.r, ice.g, ice.b, 0.18f));
        rt->FillEllipse(D2D1::Ellipse({ cx, cy }, r * 1.32f, r * 1.32f), b);
        b->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, 0.30f));
        rt->DrawEllipse(D2D1::Ellipse({ cx, cy }, r * 1.32f, r * 1.32f), b, 1.0f);
    } else {
        b->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, 0.16f));
        rt->FillEllipse(D2D1::Ellipse({ cx, cy }, r * 1.28f, r * 1.28f), b);
    }
    // Core pink frost disc
    b->SetColor(accent);
    rt->FillEllipse(D2D1::Ellipse({ cx, cy }, r, r), b);
    // Crisp white 6-point snowflake inside
    b->SetColor(D2D1::ColorF(D2D1::ColorF::White));
    draw_snowflake(rt, b, cx, cy, r * 0.66f, std::max(1.2f, r * 0.08f));
    // Delicate ice-blue winter sparkles around emblem
    if (r >= 16.0f) {
        b->SetColor(ice);
        draw_sparkle(rt, b, cx + r * 1.30f, cy - r * 0.90f, r * 0.26f, 1.4f);
        b->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, 0.85f));
        draw_sparkle(rt, b, cx - r * 1.26f, cy + r * 0.74f, r * 0.20f, 1.2f);
    }
}

inline void draw_chevron_down(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.4f) {
    rt->DrawLine({ cx - r, cy - r * 0.45f }, { cx, cy + r * 0.45f }, b, w);
    rt->DrawLine({ cx, cy + r * 0.45f }, { cx + r, cy - r * 0.45f }, b, w);
}

inline void draw_music_note(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.4f) {
    rt->DrawLine({ cx - r * 0.2f, cy + r * 0.48f }, { cx - r * 0.2f, cy - r * 0.70f }, b, w);
    rt->DrawLine({ cx - r * 0.2f, cy - r * 0.70f }, { cx + r * 0.62f, cy - r * 0.48f }, b, w);
    rt->DrawLine({ cx + r * 0.62f, cy - r * 0.48f }, { cx + r * 0.62f, cy + r * 0.28f }, b, w);
    rt->FillEllipse(D2D1::Ellipse({ cx - r * 0.44f, cy + r * 0.50f }, r * 0.28f, r * 0.22f), b);
    rt->FillEllipse(D2D1::Ellipse({ cx + r * 0.38f, cy + r * 0.30f }, r * 0.28f, r * 0.22f), b);
}

inline void draw_code_brackets(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.4f) {
    // <
    rt->DrawLine({ cx - r * 0.40f, cy - r * 0.46f }, { cx - r * 0.88f, cy }, b, w);
    rt->DrawLine({ cx - r * 0.88f, cy }, { cx - r * 0.40f, cy + r * 0.46f }, b, w);
    // >
    rt->DrawLine({ cx + r * 0.40f, cy - r * 0.46f }, { cx + r * 0.88f, cy }, b, w);
    rt->DrawLine({ cx + r * 0.88f, cy }, { cx + r * 0.40f, cy + r * 0.46f }, b, w);
    // /
    rt->DrawLine({ cx + r * 0.14f, cy - r * 0.58f }, { cx - r * 0.14f, cy + r * 0.58f }, b, w);
}

inline void draw_tab_icon(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.3f) {
    rt->DrawRoundedRectangle(D2D1::RoundedRect({ cx - r * 0.85f, cy - r * 0.62f, cx + r * 0.85f, cy + r * 0.68f }, 2.0f, 2.0f), b, w);
    rt->DrawLine({ cx - r * 0.85f, cy - r * 0.20f }, { cx + r * 0.85f, cy - r * 0.20f }, b, w);
    // Tiny X on tab corner
    float xc = cx + r * 0.42f, yc = cy + r * 0.24f, xr = r * 0.20f;
    rt->DrawLine({ xc - xr, yc - xr }, { xc + xr, yc + xr }, b, w * 0.9f);
    rt->DrawLine({ xc + xr, yc - xr }, { xc - xr, yc + xr }, b, w * 0.9f);
}

inline void draw_bookmark_heart(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.3f) {
    rt->DrawLine({ cx - r * 0.52f, cy - r * 0.68f }, { cx + r * 0.52f, cy - r * 0.68f }, b, w);
    rt->DrawLine({ cx + r * 0.52f, cy - r * 0.68f }, { cx + r * 0.52f, cy + r * 0.72f }, b, w);
    rt->DrawLine({ cx + r * 0.52f, cy + r * 0.72f }, { cx, cy + r * 0.30f }, b, w);
    rt->DrawLine({ cx, cy + r * 0.30f }, { cx - r * 0.52f, cy + r * 0.72f }, b, w);
    rt->DrawLine({ cx - r * 0.52f, cy + r * 0.72f }, { cx - r * 0.52f, cy - r * 0.68f }, b, w);
}

inline void draw_search(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.4f) {
    rt->DrawEllipse(D2D1::Ellipse({cx - r * 0.15f, cy - r * 0.15f}, r * 0.58f, r * 0.58f), b, w);
    rt->DrawLine({cx + r * 0.25f, cy + r * 0.25f}, {cx + r * 0.8f, cy + r * 0.8f}, b, w);
}

inline void draw_mic(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, float w = 1.4f) {
    // Capsule body
    rt->DrawRoundedRectangle(D2D1::RoundedRect({cx - r * 0.36f, cy - r * 0.85f, cx + r * 0.36f, cy + r * 0.15f}, r * 0.36f, r * 0.36f), b, w);
    // U-shaped stand arc (approximated cleanly)
    const int segs = 10;
    D2D1_POINT_2F prev{};
    for (int i = 0; i <= segs; ++i) {
        float a = 3.14159265f * (static_cast<float>(i) / segs);
        D2D1_POINT_2F pt = {cx + std::cos(a) * r * 0.68f, cy - r * 0.05f + std::sin(a) * r * 0.58f};
        if (i > 0) rt->DrawLine(prev, pt, b, w);
        prev = pt;
    }
    // Stem + base
    rt->DrawLine({cx, cy + r * 0.53f}, {cx, cy + r * 0.88f}, b, w);
    rt->DrawLine({cx - r * 0.4f, cy + r * 0.88f}, {cx + r * 0.4f, cy + r * 0.88f}, b, w);
}

inline void draw_speaker(ID2D1RenderTarget* rt, ID2D1Brush* b, float cx, float cy, float r, bool muted, float w = 1.4f) {
    // Speaker cone
    rt->DrawLine({cx - r * 0.78f, cy - r * 0.28f}, {cx - r * 0.38f, cy - r * 0.28f}, b, w);
    rt->DrawLine({cx - r * 0.38f, cy - r * 0.28f}, {cx + r * 0.05f, cy - r * 0.68f}, b, w);
    rt->DrawLine({cx + r * 0.05f, cy - r * 0.68f}, {cx + r * 0.05f, cy + r * 0.68f}, b, w);
    rt->DrawLine({cx + r * 0.05f, cy + r * 0.68f}, {cx - r * 0.38f, cy + r * 0.28f}, b, w);
    rt->DrawLine({cx - r * 0.38f, cy + r * 0.28f}, {cx - r * 0.78f, cy + r * 0.28f}, b, w);
    rt->DrawLine({cx - r * 0.78f, cy + r * 0.28f}, {cx - r * 0.78f, cy - r * 0.28f}, b, w);
    if (muted) {
        rt->DrawLine({cx + r * 0.32f, cy - r * 0.32f}, {cx + r * 0.82f, cy + r * 0.32f}, b, w);
        rt->DrawLine({cx + r * 0.82f, cy - r * 0.32f}, {cx + r * 0.32f, cy + r * 0.32f}, b, w);
    } else {
        rt->DrawLine({cx + r * 0.36f, cy - r * 0.28f}, {cx + r * 0.45f, cy}, b, w);
        rt->DrawLine({cx + r * 0.45f, cy}, {cx + r * 0.36f, cy + r * 0.28f}, b, w);
        rt->DrawLine({cx + r * 0.68f, cy - r * 0.52f}, {cx + r * 0.85f, cy}, b, w);
        rt->DrawLine({cx + r * 0.85f, cy}, {cx + r * 0.68f, cy + r * 0.52f}, b, w);
    }
}

} // namespace zephyr::ui::icons
