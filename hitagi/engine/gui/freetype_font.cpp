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
        face->has_kerning = (face->handle->face_flags & FT_FACE_FLAG_KERNING) != 0;
        m_AnyKerning      = m_AnyKerning || face->has_kerning;
        m_Faces.push_back(std::move(face));
        m_MetricsCache.clear();
        m_AdvanceCache.clear();
        m_KerningCache.clear();
        return true;
    }
    auto Metrics(float size) const -> FontMetrics override {
        std::scoped_lock lock(m_Mutex);
        const auto       pixels = PixelSize(size);
        if (const auto it = m_MetricsCache.find(pixels); it != m_MetricsCache.end()) return it->second;
        for (const auto& face : m_Faces) {
            if (!SetPixelSize(*face, pixels)) continue;
            const auto&       metrics = face->handle->size->metrics;
            const float       ascent = metrics.ascender / 64.f, descent = -metrics.descender / 64.f;
            const FontMetrics result{.ascent = ascent, .descent = descent, .line_gap = std::max(0.f, metrics.height / 64.f - ascent - descent)};
            m_MetricsCache.emplace(pixels, result);
            return result;
        }
        return m_Fallback.Metrics(size);
    }
    auto Advance(char32_t cp, float size) const -> float override {
        std::scoped_lock  lock(m_Mutex);
        const auto        pixels = PixelSize(size);
        const std::uint64_t key  = (std::uint64_t(pixels) << 32) | static_cast<std::uint32_t>(cp);
        if (const auto it = m_AdvanceCache.find(key); it != m_AdvanceCache.end()) return it->second;
        float result = 0.0f;
        bool  found  = false;
        for (const auto& face : m_Faces) {
            const auto index = FT_Get_Char_Index(face->handle, cp);
            if (index && SetPixelSize(*face, pixels) &&
                !FT_Load_Glyph(face->handle, index, FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP)) {
                result = face->handle->glyph->advance.x / 64.f;
                found  = true;
                break;
            }
        }
        if (!found) result = m_Fallback.Advance(cp, size);
        m_AdvanceCache.emplace(key, result);
        return result;
    }
    auto Kerning(char32_t left, char32_t right, float size) const -> float override {
        std::scoped_lock lock(m_Mutex);
        const auto       pixels = PixelSize(size);
        if (!m_AnyKerning) return 0;
        const std::uint64_t key =
            (std::uint64_t(pixels) << 42) | ((static_cast<std::uint64_t>(left) & 0x1FFFFFull) << 21) | (static_cast<std::uint64_t>(right) & 0x1FFFFFull);
        if (const auto it = m_KerningCache.find(key); it != m_KerningCache.end()) return it->second;
        const Face* left_face  = nullptr;
        const Face* right_face = nullptr;
        FT_UInt     left_idx = 0, right_idx = 0;
        for (const auto& face : m_Faces) {
            if (!left_face) {
                if (const auto idx = FT_Get_Char_Index(face->handle, left)) {
                    left_face = face.get();
                    left_idx  = idx;
                }
            }
            if (!right_face) {
                if (const auto idx = FT_Get_Char_Index(face->handle, right)) {
                    right_face = face.get();
                    right_idx  = idx;
                }
            }
            if (left_face && right_face) break;
        }
        float kern = 0.0f;
        if (left_face && left_face == right_face && left_face->has_kerning && SetPixelSize(*left_face, pixels)) {
            FT_Vector delta{};
            if (!FT_Get_Kerning(left_face->handle, left_idx, right_idx, FT_KERNING_DEFAULT, &delta)) {
                kern = delta.x / 64.f;
            }
        }
        m_KerningCache.emplace(key, kern);
        return kern;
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
        core::Buffer     bytes;
        FT_Face          handle             = nullptr;
        bool             has_kerning        = false;
        mutable unsigned current_pixel_size = 0;
        ~Face() {
            if (handle) FT_Done_Face(handle);
        }
    };
    static auto PixelSize(float size) -> unsigned {
        if (!std::isfinite(size) || size <= 0 || size > 65535) throw std::invalid_argument("Invalid font size");
        return static_cast<unsigned>(std::max(1.f, std::round(size)));
    }
    static bool SetPixelSize(const Face& face, unsigned pixels) {
        if (face.current_pixel_size == pixels) return true;
        if (FT_Set_Pixel_Sizes(face.handle, 0, pixels)) return false;
        face.current_pixel_size = pixels;
        return true;
    }
    auto Load(char32_t cp, float size) const -> FT_Face {
        const auto pixels = PixelSize(size);
        for (const auto& face : m_Faces) {
            const auto index = FT_Get_Char_Index(face->handle, cp);
            if (index && SetPixelSize(*face, pixels) &&
                !FT_Load_Glyph(face->handle, index, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL)) return face->handle;
        }
        return nullptr;
    }
    FT_Library                                             m_Library    = nullptr;
    std::pmr::vector<std::unique_ptr<Face>>                m_Faces;
    bool                                                   m_AnyKerning = false;
    BuiltinFontRasterizer                                  m_Fallback;
    mutable std::mutex                                     m_Mutex;
    mutable std::unordered_map<unsigned, FontMetrics>      m_MetricsCache;
    mutable std::unordered_map<std::uint64_t, float>       m_AdvanceCache;
    mutable std::unordered_map<std::uint64_t, float>       m_KerningCache;
};

}  // namespace hitagi::gui
