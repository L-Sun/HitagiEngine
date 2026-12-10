export module gui:primitive;
import std;
import core;
import gfx;
import math;

export namespace hitagi::gui {

enum class UiPrimitiveKind : std::uint32_t {
    Rect       = 0,
    Glyph      = 1,
    Image      = 2,
    NineSlice  = 3,
    RadialFill = 4,
};

struct alignas(16) UiPrimitive {
    math::vec4f bounds{};
    math::vec4f clip_rect{};
    math::vec4f clip_radius{};
    math::vec4f corner_radius{};
    math::vec4f fill_color{};
    math::vec4f fill_color_end{};
    math::vec4f border_color{};
    math::vec4f shadow_color{};
    math::vec4f uv_rect{};
    math::vec4f style_params{};
    // Rect: shear (x += skew * centered_y), gradient, opacity, reserved.
    // NineSlice: left/top/right/bottom source pixel margins.
    // RadialFill: start/signed sweep in radians (clockwise on screen), inner ratio, reserved.
    math::vec4f   extra_params{};
    std::uint32_t kind            = 0;
    std::uint32_t texture_index   = 0;
    std::uint32_t sampler_nearest = 0;
    std::uint32_t _pad            = 0;
};
static_assert(sizeof(UiPrimitive) == 192);

struct UiTextureData {
    std::uint64_t id     = 0;
    std::uint32_t width  = 0;
    std::uint32_t height = 0;
    bool          linear = true;
    core::Buffer  pixels;  // RGBA8_UNORM; immutable once published.
};

struct UiTextureSlot {
    enum class Type : std::uint8_t { Resource,
                                     RenderGraph };
    Type              type        = Type::Resource;
    rg::TextureHandle rg_texture  = {};
    std::uint64_t     resource_id = 0;
    bool              linear      = true;
};

struct UiDrawData {
    math::vec2f                                            display_pos  = {0.0f, 0.0f};
    math::vec2f                                            display_size = {0.0f, 0.0f};
    float                                                  dpi_scale    = 1.0f;
    std::pmr::vector<UiPrimitive>                          primitives;
    std::pmr::vector<UiTextureSlot>                        texture_slots;
    std::pmr::vector<std::shared_ptr<const UiTextureData>> textures;

    auto Empty() const noexcept -> bool { return primitives.empty(); }
    void Clear() noexcept {
        primitives.clear();
        texture_slots.clear();
    }
};

}  // namespace hitagi::gui
