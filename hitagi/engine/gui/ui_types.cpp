export module gui:ui_types;
import std;
import math;
import :primitive;

export namespace hitagi::gui {

struct UiId {
    static constexpr std::uint64_t seed  = 14695981039346656037ull;
    std::uint64_t                  value = seed;
    constexpr UiId()                     = default;
    constexpr UiId(std::string_view text, std::uint64_t scope = seed) : value(scope) {
        for (unsigned char c : text) value = (value ^ c) * 1099511628211ull;
    }
    constexpr UiId(const char* text) : UiId(std::string_view(text)) {}
    constexpr explicit UiId(std::uint64_t number, std::uint64_t scope = seed) : value(scope) {
        for (unsigned i = 0; i < 8; ++i) value = (value ^ ((number >> (i * 8)) & 255)) * 1099511628211ull;
    }
    constexpr auto operator<=>(const UiId&) const = default;
};

class UiIdStack {
public:
    auto Get(const char* name) const -> UiId { return Get(std::string_view(name)); }
    auto Get(std::string_view name) const -> UiId { return UiId(name, Seed()); }
    auto Get(std::uint64_t value) const -> UiId { return UiId(value, Seed()); }
    auto Get(UiId id) const -> UiId { return m_Stack.empty() ? id : Get(id.value); }
    // Encode each scope's length so ["ab", "c"] cannot alias ["a", "bc"].
    void Push(std::string_view name) { m_Stack.push_back(UiId(name.size(), Get(name).value)); }
    void Push(std::uint64_t value) { m_Stack.push_back(Get(value)); }
    void Pop() {
        if (m_Stack.empty()) throw std::logic_error("Unbalanced UI ID scope");
        m_Stack.pop_back();
    }
    void Clear() { m_Stack.clear(); }

private:
    auto                   Seed() const -> std::uint64_t { return m_Stack.empty() ? UiId::seed : m_Stack.back().value; }
    std::pmr::vector<UiId> m_Stack;
};

struct Length {
    enum class Kind { Px,
                      Percent,
                      Grow,
                      Fit };
    Kind                  kind  = Kind::Fit;
    float                 value = 0;
    static constexpr auto Px(float v) -> Length { return {.kind = Kind::Px, .value = v}; }
    // Percent uses 0..100, Grow uses a nonnegative weight.
    static constexpr auto Percent(float v) -> Length { return {.kind = Kind::Percent, .value = v}; }
    static constexpr auto Grow(float weight = 1) -> Length { return {.kind = Kind::Grow, .value = weight}; }
    static constexpr auto Fit() -> Length { return {}; }
};
struct Insets {
    float                 left = 0, top = 0, right = 0, bottom = 0;
    static constexpr auto All(float value) -> Insets { return {value, value, value, value}; }
};
enum class Direction { Row,
                       Column,
                       Overlay };
enum class Align { Start,
                   Center,
                   End,
                   Stretch };
enum class Justify { Start,
                     Center,
                     End,
                     SpaceBetween };
enum class HudAnchor { TopLeft,
                       TopCenter,
                       TopRight,
                       CenterLeft,
                       Center,
                       CenterRight,
                       BottomLeft,
                       BottomCenter,
                       BottomRight };

struct BoxStyle {
    math::Color bg{};
    math::Color bg_end{};
    math::Color border_color{};
    float       border_width = 0;
    math::vec4f corner_radius{};
    math::Color shadow_color{};
    float       shadow_blur = 0;
    math::vec2f shadow_offset{};
    float       skew_x  = 0;
    float       opacity = 1;
};
struct TextStyle {
    float       font_size = 16;
    math::Color color     = math::Color::White();
    Align       align     = Align::Start;
};
struct UiControlInfo {
    math::vec4f rect{};  // Logical x, y, width, height.
    bool        enabled = true;
};

class ITextShaper {
public:
    virtual void SetDpiScale(float) {}
    virtual ~ITextShaper()                                                                                    = default;
    virtual auto MeasureText(std::string_view text, float font_size) -> math::vec2f                           = 0;
    virtual auto LineHeight(float font_size) -> float                                                         = 0;
    virtual void EmitText(UiDrawData& data, std::string_view text, math::vec2f position,
                          float font_size, math::Color color, math::vec4f clip_rect, math::vec4f clip_radius) = 0;
};

// Headless fallback measures Unicode scalar boundaries; no atlas means no glyph draws.
class MonospaceTextShaper final : public ITextShaper {
public:
    auto MeasureText(std::string_view text, float font_size) -> math::vec2f final {
        std::size_t count = 0;
        for (unsigned char c : text) count += (c & 0xc0) != 0x80;
        return {static_cast<float>(count) * font_size * 0.6f, LineHeight(font_size)};
    }
    auto LineHeight(float font_size) -> float final { return font_size * 1.2f; }
    void EmitText(UiDrawData&, std::string_view, math::vec2f, float, math::Color, math::vec4f, math::vec4f) final {}
};

}  // namespace hitagi::gui
