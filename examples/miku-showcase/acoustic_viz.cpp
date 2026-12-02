export module miku_showcase:acoustic_viz;

import std;
import core;
import gui;
import math;
import :cs_protocol;

export namespace hitagi::examples::miku {

struct AcousticHoverInfo {
    bool        valid       = false;
    double      time_sec    = 0.0;
    float       f0_hz       = 0.0f;
    bool        voiced      = false;
    float       xsy_soft    = 0.0f;
    float       xsy_solid   = 0.0f;
    float       brightness  = 0.0f;
    std::string phoneme;
};

class AcousticCanvasRenderer {
public:
    static constexpr std::uint64_t kTextureId = 0x4D494B55'41434F55ull;
    static constexpr std::uint32_t kWidth     = 1600;
    static constexpr std::uint32_t kHeight    = 440;

    // Vertical band fractions (shared with native FreeType track headers, ruler, phoneme chips, and GPU overlays)
    static constexpr int   kRulerTop     = 0;
    static constexpr int   kRulerBot     = 42;
    static constexpr int   kAudioTop     = 52;
    static constexpr int   kAudioBot     = 274;
    static constexpr int   kTimbreTop    = 286;
    static constexpr int   kTimbreBot    = 364;
    static constexpr int   kPhnTop       = 376;
    static constexpr int   kPhnBot       = 428;
    static constexpr int   kSignalTop    = kAudioTop;
    static constexpr int   kSignalBot    = kTimbreBot;
    static constexpr int   kSignalHeight = 468;  // 1.5x vertical Retina resolution for pull-up expanded timeline!
    static constexpr float kF0Min        = 170.0f;
    static constexpr float kF0Max        = 540.0f;

    AcousticCanvasRenderer();

    // Renders ONLY the pure-signal layers (clips, spectral wash, 1:1 waveform bars, F0 curve, timbre ribbons)
    // into an overscanned 1:1 Retina window around [view_start_sec, view_start_sec + view_span_sec].
    // Zero text, zero ruler, zero phoneme boxes -> zero stretch/blur at ANY zoom level (0.3x..8x)!
    // Reuses cached texture with 0 ms CPU / 0 B GPU upload during playback & scrolling inside the overscan margin.
    auto RenderSignalWindow(
        std::span<const TimelineClip> clips,
        std::uint64_t                 timeline_revision,
        double                        view_start_sec,
        double                        view_span_sec,
        float                         px_per_sec,
        float                         view_width_logical,
        float                         dpi_scale) -> std::shared_ptr<const gui::UiTextureData>;

    [[nodiscard]] auto CachedWinStartSec() const noexcept -> double { return m_WinStartSec; }
    [[nodiscard]] auto CachedWinEndSec() const noexcept -> double { return m_WinEndSec; }

    [[nodiscard]] static auto SampleHover(
        std::span<const TimelineClip> clips,
        double                        time_sec) -> AcousticHoverInfo;

    // Normalized [0, 1] vertical position of voiced F0 within the Audio band (0 = top, 1 = bottom, or -1 if unvoiced)
    [[nodiscard]] static auto SampleF0AudioFrac(
        std::span<const TimelineClip> clips,
        double                        time_sec) -> float;

private:
    std::uint64_t                             m_LastRevision = ~0ull;
    double                                    m_WinStartSec  = 0.0;
    double                                    m_WinEndSec    = 3.0;
    float                                     m_CachedPps    = 0.0f;
    int                                       m_CachedWidth  = 0;
    std::shared_ptr<const gui::UiTextureData> m_CachedTexture;
};

}  // namespace hitagi::examples::miku

namespace hitagi::examples::miku::acoustic_viz_detail {

struct ColorF {
    float r = 0, g = 0, b = 0, a = 1;
};

inline void BlendPixel(std::uint8_t* px, int w, int h, int x, int y, ColorF c) {
    if (x < 0 || y < 0 || x >= w || y >= h || c.a <= 0.001f) return;
    const float   sa  = std::clamp(c.a, 0.0f, 1.0f);
    const float   inv = 1.0f - sa;
    std::uint8_t* p   = px + (static_cast<std::size_t>(y) * w + x) * 4;
    const float   r   = c.r * 255.0f * sa + static_cast<float>(p[0]) * inv;
    const float   g   = c.g * 255.0f * sa + static_cast<float>(p[1]) * inv;
    const float   b   = c.b * 255.0f * sa + static_cast<float>(p[2]) * inv;
    p[0]              = static_cast<std::uint8_t>(std::clamp(r + 0.5f, 0.0f, 255.0f));
    p[1]              = static_cast<std::uint8_t>(std::clamp(g + 0.5f, 0.0f, 255.0f));
    p[2]              = static_cast<std::uint8_t>(std::clamp(b + 0.5f, 0.0f, 255.0f));
    p[3]              = 255;
}

inline void FillRect(std::uint8_t* px, int w, int h, int x0, int y0, int x1, int y1, ColorF c) {
    const int cx0 = std::clamp(x0, 0, w);
    const int cx1 = std::clamp(x1, 0, w);
    const int cy0 = std::clamp(y0, 0, h);
    const int cy1 = std::clamp(y1, 0, h);
    for (int y = cy0; y < cy1; ++y) {
        for (int x = cx0; x < cx1; ++x) BlendPixel(px, w, h, x, y, c);
    }
}

inline void DrawHLine(std::uint8_t* px, int w, int h, int x0, int x1, int y, ColorF c) {
    if (y < 0 || y >= h) return;
    const int cx0 = std::clamp(x0, 0, w);
    const int cx1 = std::clamp(x1, 0, w);
    for (int x = cx0; x < cx1; ++x) BlendPixel(px, w, h, x, y, c);
}

inline void DrawVLine(std::uint8_t* px, int w, int h, int x, int y0, int y1, ColorF c) {
    if (x < 0 || x >= w) return;
    const int cy0 = std::clamp(y0, 0, h);
    const int cy1 = std::clamp(y1, 0, h);
    for (int y = cy0; y < cy1; ++y) BlendPixel(px, w, h, x, y, c);
}

inline void DrawRoundedBox(
    std::uint8_t* px, int w, int h,
    float x0, float y0, float x1, float y1,
    float radius, float border_w, ColorF fill, ColorF stroke) {
    if (x1 <= x0 || y1 <= y0) return;
    const float cx = 0.5f * (x0 + x1);
    const float cy = 0.5f * (y0 + y1);
    const float hx = 0.5f * (x1 - x0);
    const float hy = 0.5f * (y1 - y0);
    const float r  = std::min(radius, std::min(hx, hy));

    const int ix0 = std::max(0, static_cast<int>(std::floor(x0 - 1.0f)));
    const int ix1 = std::min(w - 1, static_cast<int>(std::ceil(x1 + 1.0f)));
    const int iy0 = std::max(0, static_cast<int>(std::floor(y0 - 1.0f)));
    const int iy1 = std::min(h - 1, static_cast<int>(std::ceil(y1 + 1.0f)));

    // Fast-path flat interior scanlines (avoids per-pixel sqrt() SDF on 95%+ of pixels!)
    const int inner_x0 = std::clamp(static_cast<int>(std::ceil(x0 + r + border_w + 1.0f)), ix0, ix1 + 1);
    const int inner_x1 = std::clamp(static_cast<int>(std::floor(x1 - r - border_w - 1.0f)), inner_x0, ix1 + 1);
    const int inner_y0 = std::clamp(static_cast<int>(std::ceil(y0 + r + border_w + 1.0f)), iy0, iy1 + 1);
    const int inner_y1 = std::clamp(static_cast<int>(std::floor(y1 - r - border_w - 1.0f)), inner_y0, iy1 + 1);

    if (fill.a > 0.001f && inner_x1 > inner_x0 && inner_y1 > inner_y0) {
        FillRect(px, w, h, inner_x0, inner_y0, inner_x1, inner_y1, fill);
    }

    const auto eval_px = [&](int x, int y, float dy) {
        const float dx   = std::abs((static_cast<float>(x) + 0.5f) - cx) - (hx - r);
        const float ox   = std::max(dx, 0.0f);
        const float oy   = std::max(dy, 0.0f);
        const float dist = std::sqrt(ox * ox + oy * oy) + std::min(std::max(dx, dy), 0.0f) - r;

        const float fill_cov = std::clamp(0.5f - dist, 0.0f, 1.0f);
        if (fill_cov > 0.001f && fill.a > 0.001f) {
            BlendPixel(px, w, h, x, y, {fill.r, fill.g, fill.b, fill.a * fill_cov});
        }
        if (border_w > 0.0f && stroke.a > 0.001f) {
            const float bd = std::abs(dist + 0.5f * border_w) - 0.5f * border_w;
            const float sc = std::clamp(0.5f - bd, 0.0f, 1.0f);
            if (sc > 0.001f) {
                BlendPixel(px, w, h, x, y, {stroke.r, stroke.g, stroke.b, stroke.a * sc});
            }
        }
    };

    for (int y = iy0; y <= iy1; ++y) {
        const float dy = std::abs((static_cast<float>(y) + 0.5f) - cy) - (hy - r);
        if (y >= inner_y0 && y < inner_y1 && inner_x1 > inner_x0) {
            for (int x = ix0; x < inner_x0; ++x) eval_px(x, y, dy);
            for (int x = inner_x1; x <= ix1; ++x) eval_px(x, y, dy);
        } else {
            for (int x = ix0; x <= ix1; ++x) eval_px(x, y, dy);
        }
    }
}

// Rounded box with a crisp NLE top accent bar (CapCut / Final Cut Pro clip block style)
inline void DrawClipBlock(
    std::uint8_t* px, int w, int h,
    float x0, float y0, float x1, float y1,
    float radius, float top_bar_h, ColorF fill, ColorF top_accent, ColorF stroke) {
    if (x1 <= x0 || y1 <= y0) return;
    const float cx = 0.5f * (x0 + x1);
    const float cy = 0.5f * (y0 + y1);
    const float hx = 0.5f * (x1 - x0);
    const float hy = 0.5f * (y1 - y0);
    const float r  = std::min(radius, std::min(hx, hy));

    const int ix0 = std::max(0, static_cast<int>(std::floor(x0 - 1.0f)));
    const int ix1 = std::min(w - 1, static_cast<int>(std::ceil(x1 + 1.0f)));
    const int iy0 = std::max(0, static_cast<int>(std::floor(y0 - 1.0f)));
    const int iy1 = std::min(h - 1, static_cast<int>(std::ceil(y1 + 1.0f)));

    const int inner_x0 = std::clamp(static_cast<int>(std::ceil(x0 + r + 2.0f)), ix0, ix1 + 1);
    const int inner_x1 = std::clamp(static_cast<int>(std::floor(x1 - r - 2.0f)), inner_x0, ix1 + 1);
    const int inner_y0 = std::clamp(static_cast<int>(std::ceil(y0 + std::max(r, top_bar_h) + 2.0f)), iy0, iy1 + 1);
    const int inner_y1 = std::clamp(static_cast<int>(std::floor(y1 - r - 2.0f)), inner_y0, iy1 + 1);

    if (fill.a > 0.001f && inner_x1 > inner_x0 && inner_y1 > inner_y0) {
        FillRect(px, w, h, inner_x0, inner_y0, inner_x1, inner_y1, fill);
    }

    const auto eval_px = [&](int x, int y, float dy, bool in_top_bar) {
        const float dx   = std::abs((static_cast<float>(x) + 0.5f) - cx) - (hx - r);
        const float ox   = std::max(dx, 0.0f);
        const float oy   = std::max(dy, 0.0f);
        const float dist = std::sqrt(ox * ox + oy * oy) + std::min(std::max(dx, dy), 0.0f) - r;

        const float fill_cov = std::clamp(0.5f - dist, 0.0f, 1.0f);
        if (fill_cov > 0.001f) {
            if (in_top_bar && top_accent.a > 0.001f) {
                BlendPixel(px, w, h, x, y, {top_accent.r, top_accent.g, top_accent.b, top_accent.a * fill_cov});
            } else if (fill.a > 0.001f) {
                BlendPixel(px, w, h, x, y, {fill.r, fill.g, fill.b, fill.a * fill_cov});
            }
        }
        if (stroke.a > 0.001f) {
            const float bd = std::abs(dist + 0.5f) - 0.5f;
            const float sc = std::clamp(0.5f - bd, 0.0f, 1.0f);
            if (sc > 0.001f) {
                BlendPixel(px, w, h, x, y, {stroke.r, stroke.g, stroke.b, stroke.a * sc});
            }
        }
    };

    for (int y = iy0; y <= iy1; ++y) {
        const float py         = static_cast<float>(y) + 0.5f;
        const float dy         = std::abs(py - cy) - (hy - r);
        const bool  in_top_bar = (py - y0) <= top_bar_h;
        if (y >= inner_y0 && y < inner_y1 && inner_x1 > inner_x0) {
            for (int x = ix0; x < inner_x0; ++x) eval_px(x, y, dy, in_top_bar);
            for (int x = inner_x1; x <= ix1; ++x) eval_px(x, y, dy, in_top_bar);
        } else {
            for (int x = ix0; x <= ix1; ++x) eval_px(x, y, dy, in_top_bar);
        }
    }
}

inline void DrawSegmentAA(
    std::uint8_t* px, int w, int h,
    float x0, float y0, float x1, float y1,
    float radius, ColorF c, float softness = 1.05f) {
    const float dx    = x1 - x0;
    const float dy    = y1 - y0;
    const float len2  = dx * dx + dy * dy;
    const float pad   = radius + softness + 1.0f;
    const int   min_x = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - pad)));
    const int   max_x = std::min(w - 1, static_cast<int>(std::ceil(std::max(x0, x1) + pad)));
    const int   min_y = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - pad)));
    const int   max_y = std::min(h - 1, static_cast<int>(std::ceil(std::max(y0, y1) + pad)));

    for (int y = min_y; y <= max_y; ++y) {
        const float py = static_cast<float>(y) + 0.5f;
        for (int x = min_x; x <= max_x; ++x) {
            const float px_f = static_cast<float>(x) + 0.5f;
            float       t    = 0.0f;
            if (len2 > 1e-6f) t = std::clamp(((px_f - x0) * dx + (py - y0) * dy) / len2, 0.0f, 1.0f);
            const float qx   = x0 + t * dx - px_f;
            const float qy   = y0 + t * dy - py;
            const float dist = std::sqrt(qx * qx + qy * qy);
            const float cov  = std::clamp((radius + 0.5f * softness - dist) / std::max(0.25f, softness), 0.0f, 1.0f);
            if (cov > 0.002f) {
                BlendPixel(px, w, h, x, y, {c.r, c.g, c.b, c.a * cov});
            }
        }
    }
}

inline void DrawCircleAA(std::uint8_t* px, int w, int h, float cx, float cy, float radius, ColorF c, float softness = 1.2f) {
    const float pad   = radius + softness + 1.0f;
    const int   min_x = std::max(0, static_cast<int>(std::floor(cx - pad)));
    const int   max_x = std::min(w - 1, static_cast<int>(std::ceil(cx + pad)));
    const int   min_y = std::max(0, static_cast<int>(std::floor(cy - pad)));
    const int   max_y = std::min(h - 1, static_cast<int>(std::ceil(cy + pad)));
    for (int y = min_y; y <= max_y; ++y) {
        const float dy = (static_cast<float>(y) + 0.5f) - cy;
        for (int x = min_x; x <= max_x; ++x) {
            const float dx   = (static_cast<float>(x) + 0.5f) - cx;
            const float dist = std::sqrt(dx * dx + dy * dy);
            const float cov  = std::clamp((radius + 0.5f * softness - dist) / std::max(0.25f, softness), 0.0f, 1.0f);
            if (cov > 0.002f) BlendPixel(px, w, h, x, y, {c.r, c.g, c.b, c.a * cov});
        }
    }
}

// Smooth vector stroke font (anti-aliased SDF segments — crisp at any scale, zero blocky bitmap pixels!)
struct StrokeSeg {
    float x0, y0, x1, y1;
};

inline void DrawVectorChar(
    std::uint8_t* px, int w, int h,
    float x, float y, float cw, float ch, char ch_in, float stroke_r, ColorF c) {
    if (ch_in >= 'a' && ch_in <= 'z') ch_in = static_cast<char>(ch_in - 'a' + 'A');
    const auto seg = [&](float ax, float ay, float bx, float by) {
        DrawSegmentAA(px, w, h, x + ax * cw, y + ay * ch, x + bx * cw, y + by * ch, stroke_r, c, 0.95f);
    };
    const auto poly = [&](std::initializer_list<std::pair<float, float>> pts) {
        auto it = pts.begin();
        if (it == pts.end()) return;
        auto prev = *it++;
        for (; it != pts.end(); ++it) {
            seg(prev.first, prev.second, it->first, it->second);
            prev = *it;
        }
    };

    switch (ch_in) {
        case '0': poly({{0.20f, 0.05f}, {0.80f, 0.05f}, {0.95f, 0.22f}, {0.95f, 0.78f}, {0.80f, 0.95f}, {0.20f, 0.95f}, {0.05f, 0.78f}, {0.05f, 0.22f}, {0.20f, 0.05f}}); break;
        case '1': poly({{0.25f, 0.22f}, {0.55f, 0.05f}, {0.55f, 0.95f}}); seg(0.22f, 0.95f, 0.85f, 0.95f); break;
        case '2': poly({{0.10f, 0.24f}, {0.26f, 0.06f}, {0.76f, 0.06f}, {0.92f, 0.22f}, {0.92f, 0.42f}, {0.10f, 0.95f}, {0.94f, 0.95f}}); break;
        case '3': poly({{0.12f, 0.16f}, {0.28f, 0.05f}, {0.78f, 0.05f}, {0.92f, 0.20f}, {0.92f, 0.38f}, {0.72f, 0.49f}, {0.38f, 0.49f}});
                  poly({{0.72f, 0.49f}, {0.94f, 0.62f}, {0.94f, 0.82f}, {0.78f, 0.95f}, {0.25f, 0.95f}, {0.10f, 0.84f}}); break;
        case '4': poly({{0.75f, 0.95f}, {0.75f, 0.06f}, {0.08f, 0.66f}, {0.96f, 0.66f}}); break;
        case '5': poly({{0.88f, 0.06f}, {0.16f, 0.06f}, {0.12f, 0.46f}, {0.74f, 0.46f}, {0.92f, 0.60f}, {0.92f, 0.82f}, {0.74f, 0.95f}, {0.24f, 0.95f}, {0.10f, 0.84f}}); break;
        case '6': poly({{0.84f, 0.12f}, {0.66f, 0.05f}, {0.28f, 0.05f}, {0.08f, 0.26f}, {0.08f, 0.78f}, {0.24f, 0.95f}, {0.76f, 0.95f}, {0.92f, 0.78f}, {0.92f, 0.58f}, {0.76f, 0.44f}, {0.24f, 0.44f}, {0.08f, 0.56f}}); break;
        case '7': poly({{0.08f, 0.06f}, {0.94f, 0.06f}, {0.42f, 0.95f}}); break;
        case '8': poly({{0.25f, 0.48f}, {0.10f, 0.36f}, {0.10f, 0.18f}, {0.25f, 0.05f}, {0.75f, 0.05f}, {0.90f, 0.18f}, {0.90f, 0.36f}, {0.75f, 0.48f}, {0.25f, 0.48f}, {0.08f, 0.62f}, {0.08f, 0.82f}, {0.25f, 0.95f}, {0.75f, 0.95f}, {0.92f, 0.82f}, {0.92f, 0.62f}, {0.75f, 0.48f}}); break;
        case '9': poly({{0.16f, 0.88f}, {0.34f, 0.95f}, {0.72f, 0.95f}, {0.92f, 0.74f}, {0.92f, 0.22f}, {0.76f, 0.05f}, {0.24f, 0.05f}, {0.08f, 0.22f}, {0.08f, 0.42f}, {0.24f, 0.56f}, {0.76f, 0.56f}, {0.92f, 0.44f}}); break;
        case 'A': poly({{0.08f, 0.95f}, {0.50f, 0.05f}, {0.92f, 0.95f}}); seg(0.24f, 0.64f, 0.76f, 0.64f); break;
        case 'B': poly({{0.14f, 0.06f}, {0.14f, 0.95f}, {0.72f, 0.95f}, {0.90f, 0.82f}, {0.90f, 0.62f}, {0.72f, 0.50f}, {0.14f, 0.50f}});
                  poly({{0.14f, 0.06f}, {0.68f, 0.06f}, {0.86f, 0.18f}, {0.86f, 0.38f}, {0.72f, 0.50f}}); break;
        case 'C': poly({{0.90f, 0.22f}, {0.74f, 0.06f}, {0.28f, 0.06f}, {0.10f, 0.26f}, {0.10f, 0.74f}, {0.28f, 0.95f}, {0.74f, 0.95f}, {0.90f, 0.78f}}); break;
        case 'D': poly({{0.14f, 0.06f}, {0.14f, 0.95f}, {0.66f, 0.95f}, {0.90f, 0.74f}, {0.90f, 0.26f}, {0.66f, 0.06f}, {0.14f, 0.06f}}); break;
        case 'E': poly({{0.88f, 0.06f}, {0.16f, 0.06f}, {0.16f, 0.95f}, {0.88f, 0.95f}}); seg(0.16f, 0.50f, 0.74f, 0.50f); break;
        case 'F': poly({{0.88f, 0.06f}, {0.16f, 0.06f}, {0.16f, 0.95f}}); seg(0.16f, 0.50f, 0.74f, 0.50f); break;
        case 'G': poly({{0.90f, 0.20f}, {0.72f, 0.06f}, {0.28f, 0.06f}, {0.10f, 0.26f}, {0.10f, 0.74f}, {0.28f, 0.95f}, {0.78f, 0.95f}, {0.92f, 0.78f}, {0.92f, 0.52f}, {0.54f, 0.52f}}); break;
        case 'H': seg(0.14f, 0.06f, 0.14f, 0.95f); seg(0.86f, 0.06f, 0.86f, 0.95f); seg(0.14f, 0.50f, 0.86f, 0.50f); break;
        case 'I': seg(0.24f, 0.06f, 0.76f, 0.06f); seg(0.50f, 0.06f, 0.50f, 0.95f); seg(0.24f, 0.95f, 0.76f, 0.95f); break;
        case 'J': poly({{0.76f, 0.06f}, {0.76f, 0.76f}, {0.58f, 0.95f}, {0.26f, 0.95f}, {0.12f, 0.78f}}); break;
        case 'K': seg(0.16f, 0.06f, 0.16f, 0.95f); poly({{0.88f, 0.06f}, {0.18f, 0.52f}, {0.88f, 0.95f}}); break;
        case 'L': poly({{0.18f, 0.06f}, {0.18f, 0.95f}, {0.88f, 0.95f}}); break;
        case 'M': poly({{0.10f, 0.95f}, {0.10f, 0.06f}, {0.50f, 0.62f}, {0.90f, 0.06f}, {0.90f, 0.95f}}); break;
        case 'N': poly({{0.14f, 0.95f}, {0.14f, 0.06f}, {0.86f, 0.95f}, {0.86f, 0.06f}}); break;
        case 'O': poly({{0.26f, 0.06f}, {0.74f, 0.06f}, {0.92f, 0.26f}, {0.92f, 0.74f}, {0.74f, 0.95f}, {0.26f, 0.95f}, {0.08f, 0.74f}, {0.08f, 0.26f}, {0.26f, 0.06f}}); break;
        case 'P': poly({{0.16f, 0.95f}, {0.16f, 0.06f}, {0.72f, 0.06f}, {0.90f, 0.20f}, {0.90f, 0.42f}, {0.72f, 0.54f}, {0.16f, 0.54f}}); break;
        case 'Q': poly({{0.26f, 0.06f}, {0.74f, 0.06f}, {0.92f, 0.26f}, {0.92f, 0.74f}, {0.74f, 0.95f}, {0.26f, 0.95f}, {0.08f, 0.74f}, {0.08f, 0.26f}, {0.26f, 0.06f}});
                  seg(0.58f, 0.68f, 0.96f, 0.98f); break;
        case 'R': poly({{0.16f, 0.95f}, {0.16f, 0.06f}, {0.72f, 0.06f}, {0.88f, 0.20f}, {0.88f, 0.40f}, {0.72f, 0.52f}, {0.16f, 0.52f}});
                  seg(0.54f, 0.52f, 0.90f, 0.95f); break;
        case 'S': poly({{0.88f, 0.18f}, {0.72f, 0.06f}, {0.28f, 0.06f}, {0.12f, 0.20f}, {0.12f, 0.36f}, {0.28f, 0.48f}, {0.74f, 0.54f}, {0.90f, 0.68f}, {0.90f, 0.82f}, {0.72f, 0.95f}, {0.26f, 0.95f}, {0.10f, 0.82f}}); break;
        case 'T': seg(0.08f, 0.06f, 0.92f, 0.06f); seg(0.50f, 0.06f, 0.50f, 0.95f); break;
        case 'U': poly({{0.14f, 0.06f}, {0.14f, 0.74f}, {0.30f, 0.95f}, {0.70f, 0.95f}, {0.86f, 0.74f}, {0.86f, 0.06f}}); break;
        case 'V': poly({{0.10f, 0.06f}, {0.50f, 0.95f}, {0.90f, 0.06f}}); break;
        case 'W': poly({{0.06f, 0.06f}, {0.26f, 0.95f}, {0.50f, 0.38f}, {0.74f, 0.95f}, {0.94f, 0.06f}}); break;
        case 'X': seg(0.12f, 0.06f, 0.88f, 0.95f); seg(0.88f, 0.06f, 0.12f, 0.95f); break;
        case 'Y': poly({{0.10f, 0.06f}, {0.50f, 0.52f}, {0.90f, 0.06f}}); seg(0.50f, 0.52f, 0.50f, 0.95f); break;
        case 'Z': poly({{0.12f, 0.06f}, {0.88f, 0.06f}, {0.12f, 0.95f}, {0.88f, 0.95f}}); break;
        case '.': DrawCircleAA(px, w, h, x + 0.50f * cw, y + 0.88f * ch, stroke_r * 1.15f, c, 0.8f); break;
        case ':': DrawCircleAA(px, w, h, x + 0.50f * cw, y + 0.30f * ch, stroke_r * 1.1f, c, 0.8f);
                  DrawCircleAA(px, w, h, x + 0.50f * cw, y + 0.76f * ch, stroke_r * 1.1f, c, 0.8f); break;
        case '-': seg(0.18f, 0.52f, 0.82f, 0.52f); break;
        case '\'': seg(0.52f, 0.06f, 0.42f, 0.34f); break;
        case '\\': seg(0.18f, 0.08f, 0.82f, 0.92f); break;
        case '/': seg(0.82f, 0.08f, 0.18f, 0.92f); break;
        default: break;
    }
}

inline auto MeasureVectorText(std::string_view text, float cw, float gap) -> float {
    float width = 0.0f;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        const float adv = (ch == '.' || ch == ':' || ch == '\'') ? (cw * 0.52f) : (ch == ' ' ? cw * 0.55f : cw);
        width += adv;
        if (i + 1 < text.size()) width += gap;
    }
    return width;
}

inline void DrawVectorText(
    std::uint8_t* px, int w, int h,
    float x0, float y0, std::string_view text, float cw, float ch, float gap, float stroke_r, ColorF c) {
    float cx = x0;
    for (char ch_in : text) {
        if (ch_in == ' ') {
            cx += cw * 0.55f + gap;
            continue;
        }
        const float adv = (ch_in == '.' || ch_in == ':' || ch_in == '\'') ? (cw * 0.52f) : cw;
        DrawVectorChar(px, w, h, cx, y0, adv, ch, ch_in, stroke_r, c);
        cx += adv + gap;
    }
}

inline auto SampleTrackF(const std::vector<float>& v, float norm_t, float fallback = 0.0f) -> float {
    if (v.empty()) return fallback;
    const float f  = std::clamp(norm_t, 0.0f, 1.0f) * static_cast<float>(v.size() - 1);
    const int   i0 = static_cast<int>(std::floor(f));
    const int   i1 = std::min(static_cast<int>(v.size()) - 1, i0 + 1);
    const float a  = f - static_cast<float>(i0);
    return v[i0] * (1.0f - a) + v[i1] * a;
}

inline auto FramePeriodSec(const AcousticSnapshot& snap, std::size_t n_frames, double clip_dur_sec) -> double {
    if (snap.frame_period_ms > 0.1) return snap.frame_period_ms * 0.001;
    const double base_dur = (snap.duration_ms > 1.0) ? (snap.duration_ms * 0.001) : clip_dur_sec;
    return base_dur / static_cast<double>(std::max<std::size_t>(1, n_frames));
}

inline auto SampleTrackAtSec(const std::vector<float>& v, double local_sec, double dt_sec, float fallback = 0.0f) -> float {
    if (v.empty() || dt_sec <= 1e-6) return fallback;
    const double total_t = static_cast<double>(v.size()) * dt_sec;
    if (local_sec < 0.0 || local_sec > total_t) return fallback;
    const double f  = std::clamp(local_sec / dt_sec - 0.5, 0.0, static_cast<double>(v.size() - 1));
    const int    i0 = static_cast<int>(std::floor(f));
    const int    i1 = std::min(static_cast<int>(v.size()) - 1, i0 + 1);
    const float  a  = static_cast<float>(f - static_cast<double>(i0));
    return v[i0] * (1.0f - a) + v[i1] * a;
}

}  // namespace hitagi::examples::miku::acoustic_viz_detail

namespace hitagi::examples::miku {

AcousticCanvasRenderer::AcousticCanvasRenderer() = default;

auto AcousticCanvasRenderer::SampleHover(
    std::span<const TimelineClip> clips,
    double                        time_sec) -> AcousticHoverInfo {
    AcousticHoverInfo info;
    if (time_sec < 0.0) return info;

    for (const auto& clip : clips) {
        if (!clip.snapshot || clip.end_sec <= clip.start_sec + 1e-4) continue;
        if (time_sec < clip.start_sec || time_sec > clip.end_sec) continue;
        const auto*  snapshot  = clip.snapshot.get();
        const double clip_dur  = clip.end_sec - clip.start_sec;
        const double local_sec = std::clamp(time_sec - clip.start_sec, 0.0, clip_dur);
        const double dt_sec    = acoustic_viz_detail::FramePeriodSec(*snapshot, snapshot->f0_hz.size(), clip_dur);
        info.valid             = true;
        info.time_sec          = time_sec;

        if (!snapshot->f0_hz.empty() && dt_sec > 1e-6) {
            const int idx = static_cast<int>(std::floor(local_sec / dt_sec));
            if (idx >= 0 && idx < static_cast<int>(snapshot->f0_hz.size())) {
                info.voiced = idx < static_cast<int>(snapshot->voiced.size()) && snapshot->voiced[idx] != 0 && snapshot->f0_hz[idx] > 60.0f;
                info.f0_hz  = info.voiced ? snapshot->f0_hz[idx] : 0.0f;
            }
        }
        info.xsy_soft   = acoustic_viz_detail::SampleTrackAtSec(snapshot->xsy_soft, local_sec, dt_sec, 0.0f);
        info.xsy_solid  = acoustic_viz_detail::SampleTrackAtSec(snapshot->xsy_solid, local_sec, dt_sec, 0.0f);
        info.brightness = acoustic_viz_detail::SampleTrackAtSec(snapshot->brightness_delta, local_sec, dt_sec, 0.0f);

        const double t_ms = local_sec * 1000.0;
        for (const auto& sp : snapshot->spans) {
            if (t_ms >= sp.start_ms && t_ms <= sp.end_ms) {
                info.phoneme = sp.label;
                break;
            }
        }
        return info;
    }
    return info;
}

auto AcousticCanvasRenderer::SampleF0AudioFrac(
    std::span<const TimelineClip> clips,
    double                        time_sec) -> float {
    if (time_sec < 0.0) return -1.0f;
    for (const auto& clip : clips) {
        if (!clip.snapshot || clip.end_sec <= clip.start_sec + 1e-4) continue;
        if (time_sec < clip.start_sec || time_sec > clip.end_sec) continue;
        const auto* snapshot = clip.snapshot.get();
        if (snapshot->f0_hz.size() < 2) return -1.0f;
        const double clip_dur  = clip.end_sec - clip.start_sec;
        const double local_sec = time_sec - clip.start_sec;
        const double dt_sec    = acoustic_viz_detail::FramePeriodSec(*snapshot, snapshot->f0_hz.size(), clip_dur);
        const int    nf        = static_cast<int>(snapshot->f0_hz.size());
        if (dt_sec <= 1e-6 || local_sec < 0.0 || local_sec > static_cast<double>(nf) * dt_sec) return -1.0f;
        const float f  = static_cast<float>(std::clamp(local_sec / dt_sec - 0.5, 0.0, static_cast<double>(nf - 1)));
        const int   i0 = std::clamp(static_cast<int>(std::floor(f)), 0, nf - 1);
        const int   i1 = std::min(nf - 1, i0 + 1);
        const bool  v0 = i0 < static_cast<int>(snapshot->voiced.size()) && snapshot->voiced[i0] != 0 && snapshot->f0_hz[i0] > 60.0f;
        const bool  v1 = i1 < static_cast<int>(snapshot->voiced.size()) && snapshot->voiced[i1] != 0 && snapshot->f0_hz[i1] > 60.0f;
        if (!v0 && !v1) return -1.0f;
        const float a  = f - static_cast<float>(i0);
        const float hz = (v0 && v1) ? (snapshot->f0_hz[i0] * (1.0f - a) + snapshot->f0_hz[i1] * a)
                                    : (v0 ? snapshot->f0_hz[i0] : snapshot->f0_hz[i1]);
        const float n  = std::clamp((hz - kF0Min) / (kF0Max - kF0Min), 0.0f, 1.0f);
        return (208.0f - n * 188.0f) / 222.0f;
    }
    return -1.0f;
}

auto AcousticCanvasRenderer::RenderSignalWindow(
    std::span<const TimelineClip> clips,
    std::uint64_t                 timeline_revision,
    double                        view_start_sec,
    double                        view_span_sec,
    float                         px_per_sec,
    float                         view_width_logical,
    float                         dpi_scale) -> std::shared_ptr<const gui::UiTextureData> {
    using namespace acoustic_viz_detail;

    const float  safe_pps     = std::clamp(px_per_sec, 40.0f, 3200.0f);
    const float  safe_vw      = std::clamp(view_width_logical, 240.0f, 2400.0f);
    const float  retina       = std::clamp(dpi_scale, 1.0f, 2.0f);
    const double safe_span    = std::max(0.10, view_span_sec);
    const double safe_start   = std::max(0.0, view_start_sec);
    // Align width to 64 px (256 bytes/row) so BOTH Vulkan and DX12 use zero-stall async RenderGraph CopyPass!
    const int    raw_w        = std::clamp(static_cast<int>(std::lround(safe_vw * retina * 2.10f)), 1024, 2048);
    const int    W            = (raw_w + 63) & ~63;
    const double tex_pps      = static_cast<double>(safe_pps) * static_cast<double>(retina);
    const double win_span     = static_cast<double>(W) / std::max(10.0, tex_pps);
    const double margin_guard = safe_span * 0.06;

    const bool zoom_ok  = m_CachedPps > 1.0f && (std::abs(safe_pps - m_CachedPps) / m_CachedPps) < 0.018f;
    const bool width_ok = (W == m_CachedWidth);
    // Fix: when m_WinStartSec == 0.0, left edge cannot shift earlier than 0.0, so never miss cache while scrolling away from 0!
    const bool left_ok  = (m_WinStartSec <= 1e-4) || (safe_start >= m_WinStartSec + margin_guard);
    const bool right_ok = (safe_start + safe_span <= m_WinEndSec - margin_guard);

    if (m_CachedTexture && timeline_revision == m_LastRevision && zoom_ok && width_ok && left_ok && right_ok) {
        return m_CachedTexture;
    }

    const double extra     = std::max(0.0, win_span - safe_span);
    const double win_start = std::max(0.0, safe_start - 0.20 * extra);
    const double win_end   = win_start + win_span;

    m_LastRevision = timeline_revision;
    m_WinStartSec  = win_start;
    m_WinEndSec    = win_end;
    m_CachedPps    = safe_pps;
    m_CachedWidth  = W;

    // Render ONLY the pure Audio + Timbre signal strip at 1.5x vertical Retina resolution (468px tall)
    // maintaining exact 222:12:78 -> 333:18:117 proportions so pull-up expansion stays razor-sharp!
    constexpr int H          = kSignalHeight;   // 468
    constexpr int kLAudioTop = 0;
    constexpr int kLAudioBot = 333;
    constexpr int kLAudioMid = (kLAudioTop + kLAudioBot) / 2;
    constexpr int kLTimTop   = 351;
    constexpr int kLTimBot   = 468;
    constexpr int kLTimMid   = (kLTimTop + kLTimBot) / 2;

    core::Buffer buf(static_cast<std::size_t>(W) * H * 4);
    auto*        px = reinterpret_cast<std::uint8_t*>(buf.GetData());

    // 1. Neutral NLE obsidian timeline bed (#0C0C0F)
    for (int i = 0; i < W * H; ++i) {
        px[i * 4 + 0] = 12;
        px[i * 4 + 1] = 12;
        px[i * 4 + 2] = 15;
        px[i * 4 + 3] = 255;
    }

    // Subtle full-width track lane beds
    FillRect(px, W, H, 0, kLAudioTop, W, kLAudioBot, {0.055f, 0.057f, 0.068f, 0.65f});
    DrawHLine(px, W, H, 0, W, kLAudioTop, {1.0f, 1.0f, 1.0f, 0.035f});
    DrawHLine(px, W, H, 0, W, kLAudioBot - 1, {1.0f, 1.0f, 1.0f, 0.035f});

    FillRect(px, W, H, 0, kLTimTop, W, kLTimBot, {0.060f, 0.060f, 0.072f, 0.75f});
    DrawHLine(px, W, H, 0, W, kLTimTop, {1.0f, 1.0f, 1.0f, 0.035f});
    DrawHLine(px, W, H, 0, W, kLTimMid, {1.0f, 1.0f, 1.0f, 0.045f});
    DrawHLine(px, W, H, 0, W, kLTimBot - 1, {1.0f, 1.0f, 1.0f, 0.035f});

    const auto f0_to_y = [&](float hz) -> float {
        const float n = std::clamp((hz - kF0Min) / (kF0Max - kF0Min), 0.0f, 1.0f);
        return static_cast<float>(kLAudioTop) + ((208.0f - n * 188.0f) / 222.0f) * static_cast<float>(kLAudioBot - kLAudioTop);
    };
    for (float hz : {200.0f, 300.0f, 400.0f, 500.0f}) {
        const int y = static_cast<int>(std::lround(f0_to_y(hz)));
        DrawHLine(px, W, H, 0, W, y, {1.0f, 1.0f, 1.0f, 0.038f});
    }

    const auto sec_to_x = [&](double t) -> float {
        return static_cast<float>((t - win_start) * tex_pps);
    };

    bool any_audio = false;
    for (const auto& clip : clips) {
        const bool has_pcm  = clip.pcm && !clip.pcm->empty() && clip.sample_rate > 0;
        const bool has_snap = clip.snapshot && !clip.snapshot->wave_max.empty();
        if ((!has_pcm && !has_snap) || clip.end_sec <= clip.start_sec + 1e-4) continue;
        any_audio = true;
        if (clip.end_sec < win_start || clip.start_sec > win_end) continue;

        const auto* snapshot = clip.snapshot.get();
        const float raw_x0   = sec_to_x(clip.start_sec);
        const float raw_x1   = sec_to_x(clip.end_sec);
        const float clip_w   = std::max(1.0f, raw_x1 - raw_x0);
        const int   vis_x0   = std::clamp(static_cast<int>(std::floor(raw_x0)), 0, W);
        const int   vis_x1   = std::clamp(static_cast<int>(std::ceil(raw_x1)), 0, W);
        if (vis_x1 <= vis_x0 + 1) continue;

        // 2. Fast Audio & Timbre Clip Cards (flat scanline interior + corner-only AA!)
        const float card_x0 = std::max(-16.0f, raw_x0);
        const float card_x1 = std::min(static_cast<float>(W) + 16.0f, raw_x1);
        DrawClipBlock(
            px, W, H,
            card_x0, static_cast<float>(kLAudioTop),
            card_x1, static_cast<float>(kLAudioBot),
            12.0f, 3.5f,
            {0.068f, 0.118f, 0.130f, 0.90f},
            {0.145f, 0.835f, 0.765f, 0.84f},
            {1.0f, 1.0f, 1.0f, 0.075f});

        DrawRoundedBox(
            px, W, H,
            card_x0, static_cast<float>(kLTimTop),
            card_x1, static_cast<float>(kLTimBot),
            10.0f, 1.0f,
            {0.078f, 0.078f, 0.096f, 0.94f},
            {1.0f, 1.0f, 1.0f, 0.065f});

        // 3. Restrained Subtle Spectral Energy Wash (2-row stepped for 2x CPU speed, strictly aligned to snapshot->duration_ms!)
        if (snapshot && snapshot->spec_cols > 1 && snapshot->spec_rows > 1 &&
            snapshot->spec_mag.size() >= static_cast<std::size_t>(snapshot->spec_cols) * snapshot->spec_rows) {
            const int    cols         = static_cast<int>(snapshot->spec_cols);
            const int    rows         = static_cast<int>(snapshot->spec_rows);
            const int    b1_h         = (kLAudioBot - 6) - (kLAudioTop + 6);
            const int    sx0          = std::max(vis_x0, static_cast<int>(std::ceil(raw_x0 + 4.0f)));
            const int    sx1          = std::min(vis_x1, static_cast<int>(std::floor(raw_x1 - 4.0f)));
            const double snap_dur_sec = (snapshot->duration_ms > 1.0) ? (snapshot->duration_ms * 0.001) : (clip.end_sec - clip.start_sec);
            for (int y = kLAudioTop + 6; y < kLAudioBot - 6; y += 2) {
                const float v_norm = 1.0f - static_cast<float>(y - (kLAudioTop + 6)) / static_cast<float>(std::max(1, b1_h));
                const float rf     = v_norm * static_cast<float>(rows - 1);
                const int   r0     = std::clamp(static_cast<int>(std::floor(rf)), 0, rows - 1);
                const int   r1     = std::min(rows - 1, r0 + 1);
                const float ry     = rf - static_cast<float>(r0);
                for (int x = sx0; x < sx1; ++x) {
                    const double local_sec = win_start + (static_cast<double>(x) + 0.5) / tex_pps - clip.start_sec;
                    if (local_sec < 0.0 || local_sec > snap_dur_sec) continue;
                    const float u_norm = static_cast<float>(std::clamp(local_sec / std::max(1e-4, snap_dur_sec), 0.0, 1.0));
                    const float cf     = u_norm * static_cast<float>(cols - 1);
                    const int   c0     = std::clamp(static_cast<int>(std::floor(cf)), 0, cols - 1);
                    const int   c1     = std::min(cols - 1, c0 + 1);
                    const float cx     = cf - static_cast<float>(c0);

                    const float m00 = snapshot->spec_mag[static_cast<std::size_t>(c0) * rows + r0];
                    const float m10 = snapshot->spec_mag[static_cast<std::size_t>(c1) * rows + r0];
                    const float m01 = snapshot->spec_mag[static_cast<std::size_t>(c0) * rows + r1];
                    const float m11 = snapshot->spec_mag[static_cast<std::size_t>(c1) * rows + r1];
                    const float mag = (m00 * (1.0f - cx) + m10 * cx) * (1.0f - ry) + (m01 * (1.0f - cx) + m11 * cx) * ry;
                    if (mag > 0.14f) {
                        const float  a   = std::clamp((mag - 0.14f) * 0.14f, 0.0f, 0.11f);
                        const ColorF col = {0.14f + 0.10f * mag, 0.65f + 0.25f * mag, 0.78f + 0.16f * mag, a};
                        BlendPixel(px, W, H, x, y, col);
                        if (y + 1 < kLAudioBot - 6) BlendPixel(px, W, H, x, y + 1, col);
                    }
                }
            }
        }

        // 4. True Sample-Accurate 44.1kHz Raw PCM Waveform (Audacity / Logic Pro style — real detail emerges on zoom!)
        const int   wx0      = std::max(vis_x0, static_cast<int>(std::ceil(raw_x0 + 4.0f)));
        const int   wx1      = std::min(vis_x1, static_cast<int>(std::floor(raw_x1 - 4.0f)));
        const float wave_amp = static_cast<float>(kLAudioBot - kLAudioTop) * 0.43f;
        if (wx1 > wx0) DrawHLine(px, W, H, wx0, wx1, kLAudioMid, {1.0f, 1.0f, 1.0f, 0.08f});

        if (has_pcm && wx1 > wx0) {
            const auto&       pcm    = *clip.pcm;
            const std::size_t n_samp = pcm.size();
            const double      sr     = static_cast<double>(clip.sample_rate);
            const int         y_min_b = kLAudioTop + 6;
            const int         y_max_b = kLAudioBot - 6;
            bool              has_prev_pt = false;
            float             prev_wx     = 0.0f;
            float             prev_wy     = 0.0f;

            for (int x = wx0; x < wx1; ++x) {
                const double t0 = win_start + static_cast<double>(x) / tex_pps - clip.start_sec;
                const double t1 = win_start + static_cast<double>(x + 1) / tex_pps - clip.start_sec;
                const auto   s0 = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(std::floor(t0 * sr)), 0, static_cast<std::ptrdiff_t>(n_samp) - 1));
                const auto   s1 = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(std::ceil(t1 * sr)), static_cast<std::ptrdiff_t>(s0) + 1, static_cast<std::ptrdiff_t>(n_samp)));
                const std::size_t count = s1 - s0;

                if (count <= 2) {
                    // Deep zoom: continuous sample-level waveform trace!
                    const float v  = std::clamp(pcm[s0], -1.0f, 1.0f);
                    const float wy = std::clamp(static_cast<float>(kLAudioMid) - v * wave_amp, static_cast<float>(y_min_b), static_cast<float>(y_max_b));
                    if (has_prev_pt) {
                        DrawSegmentAA(px, W, H, prev_wx, prev_wy, static_cast<float>(x), wy, 1.15f, {0.38f, 0.88f, 0.98f, 0.88f}, 0.8f);
                    }
                    prev_wx     = static_cast<float>(x);
                    prev_wy     = wy;
                    has_prev_pt = true;
                } else {
                    has_prev_pt      = false;
                    float       lo   = 0.0f;
                    float       hi   = 0.0f;
                    float       sum2 = 0.0f;
                    std::size_t cnt  = 0;
                    const std::size_t stride = (count > 96) ? (count / 48) : 1;
                    for (std::size_t s = s0; s < s1; s += stride) {
                        const float v = pcm[s];
                        if (v < lo) lo = v;
                        if (v > hi) hi = v;
                        sum2 += v * v;
                        ++cnt;
                    }
                    const float rms  = (cnt > 0) ? std::sqrt(sum2 / static_cast<float>(cnt)) : 0.0f;
                    const int   y_hi = std::clamp(static_cast<int>(std::lround(static_cast<float>(kLAudioMid) - std::clamp(hi, 0.0f, 1.0f) * wave_amp)), y_min_b, y_max_b);
                    const int   y_lo = std::clamp(static_cast<int>(std::lround(static_cast<float>(kLAudioMid) - std::clamp(lo, -1.0f, 0.0f) * wave_amp)), y_min_b, y_max_b);
                    if (y_lo >= y_hi) {
                        DrawVLine(px, W, H, x, y_hi, y_lo + 1, {0.28f, 0.78f, 0.96f, 0.36f});
                    }
                    const int h_rms = static_cast<int>(std::lround(std::clamp(rms, 0.0f, 1.0f) * wave_amp));
                    if (h_rms >= 1) {
                        const int yr0 = std::max(y_min_b, kLAudioMid - h_rms);
                        const int yr1 = std::min(y_max_b, kLAudioMid + h_rms);
                        DrawVLine(px, W, H, x, yr0, yr1 + 1, {0.38f, 0.88f, 0.98f, 0.56f});
                    }
                }
            }
        } else if (snapshot && std::min(snapshot->wave_min.size(), snapshot->wave_max.size()) >= 2 && wx1 > wx0) {
            // Fallback when raw PCM is absent (e.g. deterministic E2E snapshot override)
            const int y_min_b = kLAudioTop + 8;
            const int y_max_b = kLAudioBot - 8;
            for (int x = wx0; x < wx1; x += 2) {
                const float u    = std::clamp((static_cast<float>(x) - raw_x0) / clip_w, 0.0f, 1.0f);
                const float hi   = std::clamp(SampleTrackF(snapshot->wave_max, u, 0.0f), 0.0f, 1.0f);
                const float lo   = std::clamp(-SampleTrackF(snapshot->wave_min, u, 0.0f), 0.0f, 1.0f);
                const int   y_hi = std::max(y_min_b, static_cast<int>(std::lround(static_cast<float>(kLAudioMid) - hi * wave_amp)));
                const int   y_lo = std::min(y_max_b, static_cast<int>(std::lround(static_cast<float>(kLAudioMid) + lo * wave_amp)));
                DrawVLine(px, W, H, x, y_hi, y_lo + 1, {0.32f, 0.82f, 0.96f, 0.48f});
            }
        }

        // 5. Crisp Constant-Thickness F0 Pitch Automation Curve (strict frame_period_ms alignment!)
        if (snapshot) {
            const double clip_dur_sec = clip.end_sec - clip.start_sec;
            const int    nf           = static_cast<int>(snapshot->f0_hz.size());
            if (nf >= 2) {
                const double dt_sec = FramePeriodSec(*snapshot, snapshot->f0_hz.size(), clip_dur_sec);
                bool         has_prev = false;
                float        prev_x   = 0.0f;
                float        prev_y   = 0.0f;
                for (int i = 0; i < nf; ++i) {
                    const bool v = i < static_cast<int>(snapshot->voiced.size()) && snapshot->voiced[i] != 0 && snapshot->f0_hz[i] > 60.0f;
                    if (!v) {
                        has_prev = false;
                        continue;
                    }
                    const double t_sec = clip.start_sec + (static_cast<double>(i) + 0.5) * dt_sec;
                    if (t_sec > clip.end_sec + 1e-4) break;
                    const float x = sec_to_x(t_sec);
                    const float y = f0_to_y(snapshot->f0_hz[i]);
                    if (has_prev && std::max(prev_x, x) >= -8.0f && std::min(prev_x, x) <= static_cast<float>(W) + 8.0f) {
                        DrawSegmentAA(px, W, H, prev_x, prev_y, x, y, 4.0f, {0.13f, 0.83f, 0.77f, 0.16f}, 3.2f);
                        DrawSegmentAA(px, W, H, prev_x, prev_y, x, y, 1.80f, {0.36f, 0.96f, 0.88f, 0.94f}, 1.0f);
                    }
                    prev_x   = x;
                    prev_y   = y;
                    has_prev = true;
                }
            }

            // 6. Track 2: Crisp 1:1 Timbre Automation Curves (XSY Soft, XSY Solid, Brightness — strict frame_period_ms alignment!)
            const auto draw_ribbon = [&](const std::vector<float>& track, float min_v, float max_v,
                                         ColorF fill_col, ColorF stroke_col, bool fill_to_bottom) {
                if (track.size() < 2) return;
                const double dt_sec = FramePeriodSec(*snapshot, track.size(), clip_dur_sec);
                const float  span   = std::max(1e-4f, max_v - min_v);
                const auto   val_to_y = [&](float val) -> float {
                    const float n = std::clamp((val - min_v) / span, 0.0f, 1.0f);
                    return static_cast<float>(kLTimBot - 8) - n * static_cast<float>((kLTimBot - kLTimTop) - 16);
                };

                const int tx0 = std::max(vis_x0, static_cast<int>(std::ceil(raw_x0 + 4.0f)));
                const int tx1 = std::min(vis_x1, static_cast<int>(std::floor(raw_x1 - 4.0f)));
                if (tx1 <= tx0 + 1) return;

                if (fill_col.a > 0.001f) {
                    const int y_base = fill_to_bottom ? (kLTimBot - 5) : kLTimMid;
                    for (int x = tx0; x < tx1; ++x) {
                        const double local_sec = win_start + (static_cast<double>(x) + 0.5) / tex_pps - clip.start_sec;
                        const int    yv        = static_cast<int>(std::lround(val_to_y(SampleTrackAtSec(track, local_sec, dt_sec, 0.0f))));
                        const int    ya        = std::min(yv, y_base);
                        const int    yb        = std::max(yv, y_base);
                        if (yb > ya) DrawVLine(px, W, H, x, ya, yb, fill_col);
                    }
                }

                constexpr int kStep = 4;
                float         lx    = static_cast<float>(tx0);
                float         ly    = val_to_y(SampleTrackAtSec(track, win_start + (static_cast<double>(lx) + 0.5) / tex_pps - clip.start_sec, dt_sec, 0.0f));
                for (int x = tx0 + kStep; x <= tx1; x += kStep) {
                    const double local_sec = win_start + (static_cast<double>(x) + 0.5) / tex_pps - clip.start_sec;
                    const float  y         = val_to_y(SampleTrackAtSec(track, local_sec, dt_sec, 0.0f));
                    DrawSegmentAA(px, W, H, lx, ly, static_cast<float>(x), y, 1.50f, stroke_col, 1.0f);
                    lx = static_cast<float>(x);
                    ly = y;
                }
            };

            if (snapshot->backend == SynthBackend::Vsynth && snapshot->xsy_enabled) {
                draw_ribbon(snapshot->xsy_soft, 0.0f, 1.0f,
                            {0.66f, 0.55f, 0.98f, 0.11f}, {0.72f, 0.63f, 0.99f, 0.86f}, true);
                draw_ribbon(snapshot->xsy_solid, 0.0f, 1.0f,
                            {0.98f, 0.57f, 0.24f, 0.11f}, {0.99f, 0.67f, 0.38f, 0.88f}, true);
            }
            draw_ribbon(snapshot->brightness_delta, -1.0f, 1.0f,
                        {0.90f, 0.91f, 0.94f, 0.035f}, {0.88f, 0.89f, 0.93f, 0.56f}, false);
        }
    }

    if (!any_audio) {
        for (int x = 24; x < W - 24; x += 6) {
            const float u    = static_cast<float>(x) / static_cast<float>(std::max(1, W));
            const float env  = std::sin(u * std::numbers::pi_v<float>) * (0.35f + 0.65f * std::abs(std::sin(u * 19.0f)));
            const int   hbar = static_cast<int>(std::lround(6.0f + env * 44.0f));
            DrawVLine(px, W, H, x, kLAudioMid - hbar, kLAudioMid + hbar, {0.22f, 0.78f, 0.85f, 0.30f});
            DrawVLine(px, W, H, x + 1, kLAudioMid - hbar, kLAudioMid + hbar, {0.22f, 0.78f, 0.85f, 0.30f});
        }
    }

    auto tex = std::make_shared<gui::UiTextureData>(gui::UiTextureData{
        .id     = kTextureId,
        .width  = static_cast<std::uint32_t>(W),
        .height = static_cast<std::uint32_t>(H),
        .linear = true,
        .pixels = std::move(buf),
    });
    m_CachedTexture = tex;
    return tex;
}

}  // namespace hitagi::examples::miku
