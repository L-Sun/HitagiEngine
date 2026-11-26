export module gui:freetype_font;
import std;
import core;
import interop.freetype;
import :glyph_atlas;

export namespace hitagi::gui {

// Owns each memory face's backing bytes. Add faces in fallback priority order;
// invalid/empty assets are rejected without disturbing the existing chain.
class FreeTypeFontRasterizer final : public IFontRasterizer {
public:
    FreeTypeFontRasterizer() {
        if (FT_Init_FreeType(&m_Library)) throw std::runtime_error("FreeType initialization failed");
    }
    ~FreeTypeFontRasterizer() override {
        m_Faces.clear();
        FT_Done_FreeType(m_Library);
    }
    FreeTypeFontRasterizer(const FreeTypeFontRasterizer&)                    = delete;
    auto operator=(const FreeTypeFontRasterizer&) -> FreeTypeFontRasterizer& = delete;

    auto AddFont(core::Buffer bytes) -> bool {
        std::scoped_lock lock(m_Mutex);
        if (bytes.Empty() || bytes.GetDataSize() > std::size_t(std::numeric_limits<FT_Long>::max())) return false;
        auto face   = std::make_unique<Face>();
        face->bytes = std::move(bytes);
        if (FT_New_Memory_Face(m_Library, reinterpret_cast<const unsigned char*>(face->bytes.GetData()),
                               static_cast<FT_Long>(face->bytes.GetDataSize()), 0, &face->handle)) return false;
        m_Faces.push_back(std::move(face));
        return true;
    }
    auto Metrics(float size) const -> FontMetrics override {
        std::scoped_lock lock(m_Mutex);
        const auto       pixels = PixelSize(size);
        for (const auto& face : m_Faces) {
            if (FT_Set_Pixel_Sizes(face->handle, 0, pixels)) continue;
            const auto& metrics = face->handle->size->metrics;
            const float ascent = metrics.ascender / 64.f, descent = -metrics.descender / 64.f;
            return {.ascent = ascent, .descent = descent, .line_gap = std::max(0.f, metrics.height / 64.f - ascent - descent)};
        }
        return m_Fallback.Metrics(size);
    }
    auto Advance(char32_t cp, float size) const -> float override {
        std::scoped_lock lock(m_Mutex);
        if (const auto face = Load(cp, size)) return face->glyph->advance.x / 64.f;
        return m_Fallback.Advance(cp, size);
    }
    auto Kerning(char32_t left, char32_t right, float size) const -> float override {
        std::scoped_lock lock(m_Mutex);
        const auto       pixels    = PixelSize(size);
        FT_Face          left_face = nullptr, right_face = nullptr;
        for (const auto& face : m_Faces) {
            if (!left_face && FT_Get_Char_Index(face->handle, left)) left_face = face->handle;
            if (!right_face && FT_Get_Char_Index(face->handle, right)) right_face = face->handle;
        }
        if (!left_face || left_face != right_face || FT_Set_Pixel_Sizes(left_face, 0, pixels)) return 0;
        FT_Vector delta{};
        if (FT_Get_Kerning(left_face, FT_Get_Char_Index(left_face, left), FT_Get_Char_Index(left_face, right), FT_KERNING_DEFAULT, &delta)) return 0;
        return delta.x / 64.f;
    }
    auto Rasterize(char32_t cp, float size) const -> GlyphBitmap override {
        std::scoped_lock lock(m_Mutex);
        const auto       face = Load(cp, size);
        if (!face) return m_Fallback.Rasterize(cp, size);
        const auto  slot   = face->glyph;
        const auto& source = slot->bitmap;
        if (source.width && source.rows && source.pixel_mode != FT_PIXEL_MODE_GRAY)
            return m_Fallback.Rasterize(cp, size);
        GlyphBitmap result{.width = source.width, .height = source.rows, .bearing = {float(slot->bitmap_left), -float(slot->bitmap_top)}, .advance = slot->advance.x / 64.f, .pixels = core::Buffer(std::size_t(source.width) * source.rows)};
        for (unsigned y = 0; y < source.rows && source.width; ++y) {
            const auto row = source.pitch >= 0 ? y : source.rows - y - 1;
            std::memcpy(result.pixels.GetData() + std::size_t(y) * source.width,
                        source.buffer + std::size_t(row) * std::abs(source.pitch), source.width);
        }
        return result;
    }

private:
    struct Face {
        core::Buffer bytes;
        FT_Face      handle = nullptr;
        ~Face() {
            if (handle) FT_Done_Face(handle);
        }
    };
    static auto PixelSize(float size) -> unsigned {
        if (!std::isfinite(size) || size <= 0 || size > 65535) throw std::invalid_argument("Invalid font size");
        return static_cast<unsigned>(std::max(1.f, std::round(size)));
    }
    auto Load(char32_t cp, float size) const -> FT_Face {
        const auto pixels = PixelSize(size);
        for (const auto& face : m_Faces) {
            const auto index = FT_Get_Char_Index(face->handle, cp);
            if (index && !FT_Set_Pixel_Sizes(face->handle, 0, pixels) &&
                !FT_Load_Glyph(face->handle, index, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL)) return face->handle;
        }
        return nullptr;
    }
    FT_Library                              m_Library = nullptr;
    std::pmr::vector<std::unique_ptr<Face>> m_Faces;
    BuiltinFontRasterizer                   m_Fallback;
    mutable std::mutex                      m_Mutex;
};

}  // namespace hitagi::gui
