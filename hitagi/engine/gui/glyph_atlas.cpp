export module gui:glyph_atlas;
import std;
import core;
import math;
import :primitive;
import :ui_types;

export namespace hitagi::gui {

struct FontMetrics {
    float ascent   = 0;
    float descent  = 0;
    float line_gap = 0;
};
struct GlyphBitmap {
    std::uint32_t width = 0, height = 0;
    math::vec2f   bearing{};  // top-left offset from baseline
    float         advance = 0;
    core::Buffer  pixels;  // tightly packed R8 coverage
};
struct GlyphEntry {
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    math::vec2f   bearing{};
    float         advance = 0;
};
class IFontRasterizer {
public:
    virtual ~IFontRasterizer()                                               = default;
    virtual auto Metrics(float font_size) const -> FontMetrics               = 0;
    virtual auto Advance(char32_t codepoint, float font_size) const -> float = 0;
    virtual auto Kerning(char32_t, char32_t, float) const -> float { return 0; }
    virtual auto Rasterize(char32_t codepoint, float font_size) const -> GlyphBitmap = 0;
};

// A deliberately compact pixel-style UI face. Integrating the exact area of
// each design cell keeps fractional sizes antialiased and large sizes sharp.
// Other typefaces can implement IFontRasterizer without changing atlas/rendering.
class BuiltinFontRasterizer final : public IFontRasterizer {
public:
    auto Metrics(float font_size) const -> FontMetrics override;
    auto Advance(char32_t codepoint, float font_size) const -> float override;
    auto Rasterize(char32_t codepoint, float font_size) const -> GlyphBitmap override;
};

class GlyphAtlas {
public:
    explicit GlyphAtlas(std::uint32_t width = 2048, std::uint32_t height = 2048,
                        std::shared_ptr<const IFontRasterizer> rasterizer = {});
    // Fixed extent preserves UVs already emitted in this and earlier draw lists.
    // Full atlases throw length_error; choose capacity at creation, never evict
    // entries behind a caller's retained draw data.
    auto GetGlyph(char32_t codepoint, float font_size) -> const GlyphEntry&;
    auto MeasureText(std::string_view utf8, float font_size) const -> math::vec2f;
    auto LineHeight(float font_size) const -> float;
    void EmitText(UiDrawData& out, std::string_view utf8, math::vec2f pos, float font_size,
                  math::Color color, math::vec4f clip_rect = {}, math::vec4f clip_radius = {});
    auto Width() const noexcept -> std::uint32_t { return m_Width; }
    auto Height() const noexcept -> std::uint32_t { return m_Height; }
    auto UsedHeight() const noexcept -> std::uint32_t { return std::min(m_Height, m_Y + std::max(1u, m_ShelfHeight)); }
    auto Pixels() const noexcept -> std::span<const std::byte> { return m_Pixels.Span<std::byte>(); }
    auto Version() const noexcept -> std::uint64_t { return m_Version; }
    auto Dirty() const noexcept -> bool { return m_CleanVersion != m_Version; }
    void MarkClean(std::uint64_t uploaded_version) noexcept { m_CleanVersion = uploaded_version; }
    auto GlyphCount() const noexcept -> std::size_t { return m_Glyphs.size(); }

private:
    std::uint32_t                                      m_Width, m_Height;
    std::uint32_t                                      m_X = 1, m_Y = 1, m_ShelfHeight = 0;
    core::Buffer                                       m_Pixels;
    std::shared_ptr<const IFontRasterizer>             m_Rasterizer;
    std::pmr::unordered_map<std::uint64_t, GlyphEntry> m_Glyphs;
    std::uint64_t                                      m_Version = 0, m_CleanVersion = 0;
};

// Measurement is in logical pixels. EmitText receives display pixel positions,
// clip bounds and font size from UiContext, so glyphs rasterize at native DPI.
class GlyphAtlasTextShaper final : public ITextShaper {
public:
    explicit GlyphAtlasTextShaper(GlyphAtlas& atlas) : m_Atlas(atlas) {}
    void SetDpiScale(float scale) final { m_Scale = scale > 0 && std::isfinite(scale) ? scale : 1; }
    auto MeasureText(std::string_view text, float size) -> math::vec2f final { return m_Atlas.MeasureText(text, size * m_Scale) / m_Scale; }
    auto LineHeight(float size) -> float final { return m_Atlas.LineHeight(size * m_Scale) / m_Scale; }
    void EmitText(UiDrawData& data, std::string_view text, math::vec2f position, float size,
                  math::Color color, math::vec4f clip, math::vec4f radius) final {
        m_Atlas.EmitText(data, text, position, size, color, clip, radius);
    }

private:
    GlyphAtlas& m_Atlas;
    float       m_Scale = 1;
};

}  // namespace hitagi::gui

namespace hitagi::gui {

// A version identifies a complete immutable upload snapshot even if a new
// atlas later occupies the same CPU address as a destroyed atlas.
std::atomic<std::uint64_t> next_atlas_version{1};

auto FontSize(float size) -> float {
    if (!std::isfinite(size) || size <= 0 || size > 65535)
        throw std::invalid_argument("Font size must be finite and in (0, 65535]");
    return std::max(1.0f / 64, std::round(size * 64) / 64);
}

// Invalid UTF-8 consumes one byte and produces a replacement box. Reject
// overlong encodings, UTF-16 surrogates, truncation and values above U+10FFFF.
auto DecodeUiUtf8(std::string_view text, std::size_t& offset) -> char32_t {
    const auto first = static_cast<unsigned char>(text[offset++]);
    if (first < 0x80) return first;
    unsigned count = first >= 0xC2 && first <= 0xDF ? 1 : first >= 0xE0 && first <= 0xEF ? 2
                                                      : first >= 0xF0 && first <= 0xF4   ? 3
                                                                                         : 0;
    if (!count || offset + count > text.size()) return U'\uFFFD';
    char32_t cp = first & (0x7F >> count);
    for (unsigned i = 0; i < count; ++i) {
        const auto c = static_cast<unsigned char>(text[offset + i]);
        if ((c & 0xC0) != 0x80) return U'\uFFFD';
        cp = (cp << 6) | (c & 0x3F);
    }
    if ((count == 1 && cp < 0x80) || (count == 2 && cp < 0x800) ||
        (count == 3 && cp < 0x10000) || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return U'\uFFFD';
    offset += count;
    return cp;
}

auto BuiltinRows(char32_t cp) -> std::array<std::uint8_t, 7> {
    // Five design cells per row; original geometric block letter designs.
    static constexpr std::array<std::array<std::uint8_t, 7>, 95> ascii{{{0, 0, 0, 0, 0, 0, 0}, {4, 4, 4, 4, 4, 0, 4}, {10, 10, 10, 0, 0, 0, 0}, {10, 31, 10, 10, 31, 10, 0}, {4, 15, 20, 14, 5, 30, 4}, {24, 25, 2, 4, 8, 19, 3}, {12, 18, 20, 8, 21, 18, 13}, {4, 4, 8, 0, 0, 0, 0}, {2, 4, 8, 8, 8, 4, 2}, {8, 4, 2, 2, 2, 4, 8}, {0, 21, 14, 31, 14, 21, 0}, {0, 4, 4, 31, 4, 4, 0}, {0, 0, 0, 0, 0, 4, 8}, {0, 0, 0, 31, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 4}, {1, 2, 2, 4, 8, 8, 16}, {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14}, {14, 17, 1, 2, 4, 8, 31}, {30, 1, 1, 14, 1, 1, 30}, {2, 6, 10, 18, 31, 2, 2}, {31, 16, 16, 30, 1, 1, 30}, {14, 16, 16, 30, 17, 17, 14}, {31, 1, 2, 4, 8, 8, 8}, {14, 17, 17, 14, 17, 17, 14}, {14, 17, 17, 15, 1, 1, 14}, {0, 4, 0, 0, 4, 0, 0}, {0, 4, 0, 0, 4, 4, 8}, {1, 2, 4, 8, 4, 2, 1}, {0, 0, 31, 0, 31, 0, 0}, {16, 8, 4, 2, 4, 8, 16}, {14, 17, 1, 2, 4, 0, 4}, {14, 17, 23, 21, 23, 16, 14}, {14, 17, 17, 31, 17, 17, 17}, {30, 17, 17, 30, 17, 17, 30}, {14, 17, 16, 16, 16, 17, 14}, {30, 17, 17, 17, 17, 17, 30}, {31, 16, 16, 30, 16, 16, 31}, {31, 16, 16, 30, 16, 16, 16}, {14, 17, 16, 23, 17, 17, 15}, {17, 17, 17, 31, 17, 17, 17}, {14, 4, 4, 4, 4, 4, 14}, {7, 2, 2, 2, 2, 18, 12}, {17, 18, 20, 24, 20, 18, 17}, {16, 16, 16, 16, 16, 16, 31}, {17, 27, 21, 21, 17, 17, 17}, {17, 25, 21, 19, 17, 17, 17}, {14, 17, 17, 17, 17, 17, 14}, {30, 17, 17, 30, 16, 16, 16}, {14, 17, 17, 17, 21, 18, 13}, {30, 17, 17, 30, 20, 18, 17}, {15, 16, 16, 14, 1, 1, 30}, {31, 4, 4, 4, 4, 4, 4}, {17, 17, 17, 17, 17, 17, 14}, {17, 17, 17, 17, 17, 10, 4}, {17, 17, 17, 21, 21, 27, 17}, {17, 17, 10, 4, 10, 17, 17}, {17, 17, 10, 4, 4, 4, 4}, {31, 1, 2, 4, 8, 16, 31}, {14, 8, 8, 8, 8, 8, 14}, {16, 8, 8, 4, 2, 2, 1}, {14, 2, 2, 2, 2, 2, 14}, {4, 10, 17, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 31}, {8, 4, 2, 0, 0, 0, 0}, {0, 0, 14, 1, 15, 17, 15}, {16, 16, 30, 17, 17, 17, 30}, {0, 0, 14, 17, 16, 17, 14}, {1, 1, 15, 17, 17, 17, 15}, {0, 0, 14, 17, 31, 16, 14}, {6, 8, 8, 28, 8, 8, 8}, {0, 0, 15, 17, 15, 1, 14}, {16, 16, 30, 17, 17, 17, 17}, {4, 0, 12, 4, 4, 4, 14}, {2, 0, 6, 2, 2, 18, 12}, {16, 16, 18, 20, 24, 20, 18}, {12, 4, 4, 4, 4, 4, 14}, {0, 0, 26, 21, 21, 21, 21}, {0, 0, 30, 17, 17, 17, 17}, {0, 0, 14, 17, 17, 17, 14}, {0, 0, 30, 17, 30, 16, 16}, {0, 0, 15, 17, 15, 1, 1}, {0, 0, 22, 25, 16, 16, 16}, {0, 0, 15, 16, 14, 1, 30}, {8, 8, 28, 8, 8, 9, 6}, {0, 0, 17, 17, 17, 19, 13}, {0, 0, 17, 17, 17, 10, 4}, {0, 0, 17, 17, 21, 21, 10}, {0, 0, 17, 10, 4, 10, 17}, {0, 0, 17, 17, 15, 1, 14}, {0, 0, 31, 2, 4, 8, 31}, {2, 4, 4, 8, 4, 4, 2}, {4, 4, 4, 4, 4, 4, 4}, {8, 4, 4, 2, 4, 4, 8}, {0, 0, 9, 22, 0, 0, 0}}};
    if (cp >= 32 && cp <= 126) return ascii[cp - 32];
    switch (cp) {
        case U'\u25BE':
            return {0, 0, 31, 14, 4, 0, 0};
        case U'\u25B8':
            return {0, 8, 12, 14, 12, 8, 0};
        case U'\u2713':
            return {0, 1, 2, 20, 8, 0, 0};
        case U'\u00D7':
            return {0, 17, 10, 4, 10, 17, 0};
        case U'\u25B6':
            return {16, 24, 28, 30, 28, 24, 16};
        case U'\u23F8':
            return {27, 27, 27, 27, 27, 27, 27};
        case U'\u2212':
            return {0, 0, 0, 31, 0, 0, 0};
        default:
            return {31, 17, 21, 21, 21, 17, 31};
    }
}

auto BuiltinFontRasterizer::Metrics(float font_size) const -> FontMetrics {
    const float size = FontSize(font_size);
    return {.ascent = size * 0.875f, .descent = size * 0.125f, .line_gap = size * 0.25f};
}
auto BuiltinFontRasterizer::Advance(char32_t, float font_size) const -> float { return FontSize(font_size) * 0.75f; }
auto BuiltinFontRasterizer::Rasterize(char32_t codepoint, float font_size) const -> GlyphBitmap {
    const float size = FontSize(font_size), cell = size / 8;
    GlyphBitmap bitmap{.bearing = {0, -size * 0.875f}, .advance = Advance(codepoint, size)};
    if (codepoint == U' ') return bitmap;
    bitmap.width      = static_cast<std::uint32_t>(std::ceil(cell * 5));
    bitmap.height     = static_cast<std::uint32_t>(std::ceil(cell * 7));
    bitmap.pixels     = core::Buffer(std::size_t(bitmap.width) * bitmap.height);
    auto       pixels = bitmap.pixels.Span<std::uint8_t>();
    const auto rows   = BuiltinRows(codepoint);
    for (unsigned y = 0; y < bitmap.height; ++y) {
        for (unsigned x = 0; x < bitmap.width; ++x) {
            float          area      = 0;
            const unsigned row_begin = std::min(7u, static_cast<unsigned>(y / cell));
            const unsigned row_end   = std::min(7u, static_cast<unsigned>(std::ceil((y + 1) / cell)));
            const unsigned col_begin = std::min(5u, static_cast<unsigned>(x / cell));
            const unsigned col_end   = std::min(5u, static_cast<unsigned>(std::ceil((x + 1) / cell)));
            for (unsigned row = row_begin; row < row_end; ++row)
                for (unsigned col = col_begin; col < col_end; ++col)
                    if (rows[row] & (1u << (4 - col)))
                        area += std::max(0.0f, std::min(float(x + 1), (col + 1) * cell) - std::max(float(x), col * cell)) *
                                std::max(0.0f, std::min(float(y + 1), (row + 1) * cell) - std::max(float(y), row * cell));
            pixels[y * bitmap.width + x] = static_cast<std::uint8_t>(std::round(std::clamp(area, 0.0f, 1.0f) * 255));
        }
    }
    return bitmap;
}

GlyphAtlas::GlyphAtlas(std::uint32_t width, std::uint32_t height, std::shared_ptr<const IFontRasterizer> rasterizer)
    : m_Width(width), m_Height(height), m_Rasterizer(rasterizer ? std::move(rasterizer) : std::make_shared<BuiltinFontRasterizer>()) {
    if (width < 4 || height < 4 || width > 16384 || height > 16384)
        throw std::invalid_argument("Glyph atlas extent must be in [4, 16384]");
    m_Pixels = core::Buffer(std::size_t(width) * height);
    std::ranges::fill(m_Pixels.Span<std::byte>(), std::byte{0});
    m_Version = next_atlas_version.fetch_add(1);
}
auto GlyphAtlas::GetGlyph(char32_t cp, float font_size) -> const GlyphEntry& {
    const float size = FontSize(font_size);
    const auto  key  = (std::uint64_t(static_cast<std::uint32_t>(size * 64)) << 32) | std::uint32_t(cp);
    if (const auto found = m_Glyphs.find(key); found != m_Glyphs.end()) return found->second;
    // Bound allocation before calling the built-in rasterizer; custom providers
    // must likewise keep their output within the requested atlas capacity.
    if (size > std::max(m_Width, m_Height) * 2.0f) throw std::length_error("Glyph exceeds atlas capacity");
    const auto bitmap = m_Rasterizer->Rasterize(cp, size);
    if (bitmap.width > m_Width - 2 || bitmap.height > m_Height - 2 ||
        bitmap.pixels.GetDataSize() != std::size_t(bitmap.width) * bitmap.height)
        throw std::length_error("Invalid glyph bitmap or glyph exceeds atlas capacity");
    GlyphEntry entry{.width = bitmap.width, .height = bitmap.height, .bearing = bitmap.bearing, .advance = bitmap.advance};
    if (bitmap.width && bitmap.height) {
        unsigned x = m_X, y = m_Y, shelf = m_ShelfHeight;
        if (x + bitmap.width + 1 > m_Width) {
            x = 1;
            y += shelf;
            shelf = 0;
        }
        if (y + bitmap.height + 1 > m_Height) throw std::length_error("Glyph atlas is full");
        entry.x = x;
        entry.y = y;
        // Allocate the cache entry before mutating shelf state or pixels.
        const auto [it, inserted] = m_Glyphs.emplace(key, entry);
        for (unsigned row = 0; row < bitmap.height; ++row)
            std::memcpy(m_Pixels.GetData() + (y + row) * m_Width + x,
                        bitmap.pixels.GetData() + row * bitmap.width, bitmap.width);
        m_X           = x + bitmap.width + 2;
        m_Y           = y;
        m_ShelfHeight = std::max(shelf, bitmap.height + 2);
        m_Version     = next_atlas_version.fetch_add(1);
        return it->second;
    }
    return m_Glyphs.emplace(key, entry).first->second;
}
auto GlyphAtlas::LineHeight(float font_size) const -> float {
    const auto metrics = m_Rasterizer->Metrics(FontSize(font_size));
    return metrics.ascent + metrics.descent + metrics.line_gap;
}
auto GlyphAtlas::MeasureText(std::string_view utf8, float font_size) const -> math::vec2f {
    const float size = FontSize(font_size), line = LineHeight(size);
    if (utf8.empty()) return {};
    float    x = 0, width = 0, height = line;
    char32_t previous = 0;
    for (std::size_t offset = 0; offset < utf8.size();) {
        const auto cp = DecodeUiUtf8(utf8, offset);
        if (cp == U'\r') continue;
        if (cp == U'\n') {
            width = std::max(width, x);
            x     = 0;
            height += line;
            previous = 0;
        } else {
            if (previous && cp != U'\t') x += m_Rasterizer->Kerning(previous, cp, size);
            x += m_Rasterizer->Advance(cp == U'\t' ? U' ' : cp, size) * (cp == U'\t' ? 4 : 1);
            previous = cp == U'\t' ? 0 : cp;
        }
    }
    return {std::max(width, x), height};
}
void GlyphAtlas::EmitText(UiDrawData& out, std::string_view utf8, math::vec2f pos, float font_size,
                          math::Color color, math::vec4f clip_rect, math::vec4f clip_radius) {
    const float size = FontSize(font_size), line = LineHeight(size);
    math::vec2f pen      = {pos.x, pos.y + m_Rasterizer->Metrics(size).ascent};
    char32_t    previous = 0;
    for (std::size_t offset = 0; offset < utf8.size();) {
        const auto cp = DecodeUiUtf8(utf8, offset);
        if (cp == U'\r') continue;
        if (cp == U'\n') {
            pen.x = pos.x;
            pen.y += line;
            previous = 0;
            continue;
        }
        if (cp == U'\t') {
            pen.x += m_Rasterizer->Advance(U' ', size) * 4;
            previous = 0;
            continue;
        }
        if (previous) pen.x += m_Rasterizer->Kerning(previous, cp, size);
        previous          = cp;
        const auto& glyph = GetGlyph(cp, size);
        if (glyph.width && glyph.height)
            out.primitives.push_back({.bounds        = {pen.x + glyph.bearing.x, pen.y + glyph.bearing.y, float(glyph.width), float(glyph.height)},
                                      .clip_rect     = clip_rect,
                                      .clip_radius   = clip_radius,
                                      .fill_color    = {color.x, color.y, color.z, color.w},
                                      .uv_rect       = {float(glyph.x) / m_Width, float(glyph.y) / m_Height,
                                                        float(glyph.x + glyph.width) / m_Width, float(glyph.y + glyph.height) / m_Height},
                                      .kind          = static_cast<std::uint32_t>(UiPrimitiveKind::Glyph),
                                      .texture_index = 1});
        pen.x += glyph.advance;
    }
}

}  // namespace hitagi::gui
