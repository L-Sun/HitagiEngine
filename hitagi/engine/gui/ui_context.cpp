export module gui:ui_context;
import std;
import core;
import platform;
import hid;
import gfx;
import math;
import :primitive;
import :ui_types;
import :layout;
import :motion;
import :text_edit;

export namespace hitagi::gui {

struct UiContextOptions {
    bool  desktop     = true;
    bool  single_step = false;
    float fixed_dt    = 1.f / 60.f;
};
struct UiOptions {
    LayoutStyle   layout;
    BoxStyle      box{.bg = {.12f, .14f, .18f, 1}, .corner_radius = {4, 4, 4, 4}};
    TextStyle     text;
    bool          enabled = true, active = false, selected = false;
    math::Color   fill_color{.2f, .65f, .95f, 1};
    math::Color   trail_color{1, .5f, .2f, .8f};
    MotionOptions motion{.kind = MotionKind::EaseOutCubic, .duration = .4f};
    float         inner_radius_ratio = 0;
    math::vec2f   text_padding{12, 6};
};
using ButtonOptions      = UiOptions;
using TextFieldOptions   = UiOptions;
using ProgressBarOptions = UiOptions;
struct TextFieldResult {
    bool changed = false, submitted = false, cancelled = false, focused = false;
};
struct TreeRowResult {
    bool clicked = false, toggle_collapse = false;
};

// String names are borrowed only for the duration of the declaration call.
struct UiControlId {
    UiId             id;
    std::string_view name;
    UiControlId(const char* value) : id(value), name(value) {}
    UiControlId(std::string_view value) : id(value), name(value) {}
    UiControlId(const std::string& value) : id(std::string_view(value)), name(value) {}
    UiControlId(const std::pmr::string& value) : id(std::string_view(value)), name(value) {}
    UiControlId(UiId value) : id(value) {}
    explicit UiControlId(std::uint64_t value) : id(value) {}
};

class UiContext {
public:
    explicit UiContext(platform::PlatformHost& app, ITextShaper* shaper = nullptr, UiContextOptions options = {})
        : m_App(app), m_Shaper(shaper ? *shaper : m_Fallback), m_Options(options) {}
    UiContext(platform::PlatformHost& app, UiContextOptions options) : UiContext(app, nullptr, options) {}
    ~UiContext() {
        if (m_Session) m_App.SetTextInputSession(0);
    }

    class Scope {
    public:
        explicit Scope(UiContext& context) : m_Context(&context) {}
        Scope(const Scope&)                    = delete;
        auto operator=(const Scope&) -> Scope& = delete;
        Scope(Scope&& other) noexcept : m_Context(std::exchange(other.m_Context, nullptr)) {}
        ~Scope() {
            if (m_Context) m_Context->End();
        }

    private:
        UiContext* m_Context;
    };

    void PushId(std::string_view name) {
        RequireFrame();
        m_Ids.Push(name);
        m_IdNames.emplace_back(name);
    }
    void PushId(std::uint64_t value) {
        RequireFrame();
        m_Ids.Push(value);
        m_IdNames.emplace_back(std::to_string(value));
    }
    void PopId() {
        m_Ids.Pop();
        m_IdNames.pop_back();
    }
    auto ScopedRow(LayoutStyle layout = {}, BoxStyle box = {}) -> Scope {
        BeginRow(layout, box);
        return Scope(*this);
    }
    auto ScopedColumn(LayoutStyle layout = {}, BoxStyle box = {}) -> Scope {
        BeginColumn(layout, box);
        return Scope(*this);
    }
    auto ScopedOverlay(LayoutStyle layout = {}, BoxStyle box = {}) -> Scope {
        BeginOverlay(layout, box);
        return Scope(*this);
    }

    void ApplyInputRouting(const hid::InputRoutingState& routing, hid::InputLayerId layer) {
        const bool valid = layer != hid::InputLayerId::None;
        SetPointerInputEnabled(valid && routing.pointer_owner == layer);
        SetKeyboardNavigationEnabled(valid && routing.keyboard_owner == layer);
        m_TextEnabled = valid && routing.text_input_owner == layer;
        if (!m_TextEnabled && m_Session) {
            Blur();
            m_RoutingBlur = true;
        }
    }
    void SetPointerInputEnabled(bool enabled) {
        if (enabled == m_PointerEnabled) return;
        m_PointerEnabled = enabled;
        m_Pressed.reset();
        m_Click.reset();
        const auto& input = m_App.GetInputState();
        m_WaitForRelease  = input.GetBool(Key::MOUSE_L_BUTTON) || input.GetBoolNew(Key::MOUSE_L_BUTTON) || input.GetBoolReleased(Key::MOUSE_L_BUTTON);
    }
    void SetKeyboardNavigationEnabled(bool enabled) {
        if (enabled == m_KeyboardEnabled) return;
        m_KeyboardEnabled = enabled;
        const auto& input = m_App.GetInputState();
        for (std::size_t i = 0; i < navigation_keys.size(); ++i)
            m_BlockedKeys[i] |= input.GetBool(navigation_keys[i]) || input.GetBoolNew(navigation_keys[i]) || input.GetBoolReleased(navigation_keys[i]);
    }
    auto WantsTextInput() const noexcept -> bool { return m_Session != 0 || m_TextActiveThisFrame; }
    auto DisplayRect(math::vec4f rect) const -> math::vec4f {
        const float width = static_cast<float>(m_App.GetWindowWidth()), height = static_cast<float>(m_App.GetWindowHeight());
        const float scale = m_Options.desktop ? std::max(1.f, m_App.GetDpiRatio()) : std::min(width / 960.f, height / 540.f);
        const float x     = m_Options.desktop ? 0 : (width - 960 * scale) * .5f;
        const float y     = m_Options.desktop ? 0 : (height - 540 * scale) * .5f;
        return {x + rect.x * scale, y + rect.y * scale, rect.z * scale, rect.w * scale};
    }
    auto PointerIn(math::vec4f rect) const -> bool {
        if (!m_PointerEnabled || m_WaitForRelease) return false;
        const auto& input = m_App.GetInputState();
        return Contains(DisplayRect(rect), {input.GetFloat(hid::MouseEvent::MOVE_X), input.GetFloat(hid::MouseEvent::MOVE_Y)});
    }
    auto ConsumedPointer() const noexcept -> bool { return m_ConsumedPointer; }
    auto ConsumedWheel() const noexcept -> bool { return m_ConsumedWheel; }
    auto Controls() const noexcept -> const std::map<std::string, UiControlInfo>& { return m_Controls; }
    auto GetDrawData() const noexcept -> const UiDrawData& { return m_DrawData; }
    auto GetLayout() const noexcept -> const LayoutEngine& { return m_Layout; }

    // InputState is advanced by the host, once, before this call. Input is hit
    // tested against the last completed layout; results return during declaration.
    // Explicit dt is the simulation clock. The no-argument form uses fixed_dt.
    void BeginFrame() { BeginFrame(m_Options.fixed_dt); }
    void BeginFrame(float dt) {
        if (m_InFrame) throw std::logic_error("UI frame already open");
        if (!std::isfinite(dt) || dt < 0) throw std::invalid_argument("UI dt must be finite and nonnegative");
        m_Dt              = m_Options.single_step ? m_Options.fixed_dt : dt;
        m_InFrame         = true;
        m_ConsumedPointer = m_ConsumedWheel = false;
        m_TextActiveThisFrame               = m_Session != 0 || std::exchange(m_RoutingBlur, false);
        m_Click.reset();
        m_Hover.reset();
        m_TextEvents.clear();
        m_TextPointerPressed = false;
        m_TextPointerShift   = false;
        auto& input = m_App.GetInputState();
        if (m_Session && input.GetTextInputSession() != m_Session) Blur();
        if (m_TextEnabled) m_TextEvents = input.DrainTextInput();
        const auto origin = DisplayRect({0, 0, 1, 1});
        m_Scale           = origin.z;
        m_Shaper.SetDpiScale(m_Scale);
        m_Pointer          = m_Scale > 0 ? math::vec2f{(input.GetFloat(hid::MouseEvent::MOVE_X) - origin.x) / m_Scale,
                                                       (input.GetFloat(hid::MouseEvent::MOVE_Y) - origin.y) / m_Scale}
                                         : math::vec2f{-1, -1};
        const bool pointer = m_PointerEnabled && !m_WaitForRelease && m_Scale > 0;
        if (!input.GetBool(Key::MOUSE_L_BUTTON)) {
            m_WaitForRelease = false;
            m_TextDragging   = false;
        }
        if (pointer) {
            const Item* hit = nullptr;
            for (auto it = m_Previous.rbegin(); it != m_Previous.rend(); ++it) {
                if (Hit(*it) && Interactive(it->kind)) {
                    hit = &*it;
                    break;
                }
            }
            m_ConsumedPointer = hit != nullptr || m_Pressed.has_value();
            if (hit) m_Hover = hit->id;
            if (input.GetBoolNew(Key::MOUSE_L_BUTTON)) {
                if (!hit || hit->kind != Kind::Text || !hit->options.enabled || !m_TextEnabled) Blur();
                m_Pressed = hit && hit->options.enabled ? std::optional(hit->id) : std::nullopt;
                if (hit && hit->options.enabled) {
                    m_Focus = hit->id;
                    if (hit->kind == Kind::Text && m_TextEnabled) {
                        FocusText(hit->id);
                        m_TextPointerPressed = true;
                        m_TextDragging       = true;
                        m_TextDragLastX      = m_Pointer.x;
                        m_TextPointerShift   = input.GetBool(Key::KEY_SHIFT);
                    }
                } else
                    m_Focus.reset();
            }
            if (input.GetBoolReleased(Key::MOUSE_L_BUTTON)) {
                if (hit && hit->options.enabled && m_Pressed == hit->id) m_Click = hit->id;
                m_Pressed.reset();
                m_TextDragging = false;
            } else if (!input.GetBool(Key::MOUSE_L_BUTTON)) {
                m_Pressed.reset();  // focus-loss reset is cancellation
                m_TextDragging = false;
            }
            const float wheel = input.GetFloatDelta(hid::MouseEvent::SCROLL_Y);
            if (wheel != 0) {
                for (auto it = m_Previous.rbegin(); it != m_Previous.rend(); ++it) {
                    if (it->kind != Kind::Scroll || !it->options.enabled || !Hit(*it)) continue;
                    auto& offset    = m_Scroll[it->id];
                    offset.y        = std::clamp(offset.y - wheel * 32.f, 0.f, it->scroll_max.y);
                    m_ConsumedWheel = true;
                    break;
                }
            }
        } else
            m_Pressed.reset();
        Navigate(input);
        m_Layout.BeginFrame();
        m_Items.clear();
        m_Stack.clear();
        m_Ids.Clear();
        m_IdNames.clear();
        m_Declared.clear();
        const float dpi = std::max(1.f, m_App.GetDpiRatio());
        m_Viewport      = m_Options.desktop ? math::vec2f{m_App.GetWindowWidth() / dpi, m_App.GetWindowHeight() / dpi} : math::vec2f{960, 540};
        m_Stack.push_back(m_Layout.Add(no_layout, {.width = Length::Grow(), .height = Length::Grow()}));
    }

    void BeginRow(LayoutStyle layout = {}, BoxStyle box = {}) {
        layout.direction = Direction::Row;
        BeginContainer(layout, box);
    }
    void BeginColumn(LayoutStyle layout = {}, BoxStyle box = {}) {
        layout.direction = Direction::Column;
        BeginContainer(layout, box);
    }
    void BeginOverlay(LayoutStyle layout = {}, BoxStyle box = {}) {
        layout.direction = Direction::Overlay;
        BeginContainer(layout, box);
    }
    void BeginPanel(UiOptions options = {}) { BeginContainer(options.layout, options.box); }
    void BeginScrollArea(UiControlId id, UiOptions options = {}) {
        const auto resolved          = Resolve(id);
        options.layout.scroll        = true;
        options.layout.scroll_offset = m_Scroll.try_emplace(resolved, options.layout.scroll_offset).first->second;
        options.layout.clip_radius   = options.box.corner_radius;
        auto& item                   = Add(id, Kind::Scroll, "", options, {});
        m_Stack.push_back(item.node);
    }
    void BeginHudAnchor(HudAnchor anchor, math::vec2f offset = {}, LayoutStyle layout = {}, bool viewport = false) {
        layout.anchor          = anchor;
        layout.anchor_offset   = offset;
        layout.anchor_viewport = viewport;
        BeginContainer(layout, {});
    }
    void End() {
        if (!m_InFrame || m_Stack.size() <= 1) throw std::logic_error("Unbalanced UI container");
        m_Stack.pop_back();
    }
    void Label(std::string_view text, TextStyle style = {}) {
        UiOptions options{.box = {}, .text = style};
        AddAnonymous(Kind::Label, text, options, m_Shaper.MeasureText(text, style.font_size));
    }
    auto Button(UiControlId id, std::string_view label, UiOptions options = {}) -> bool {
        auto& item = Add(id, Kind::Button, label, options, TextSize(label, options));
        return Clicked(item);
    }
    // Hosts may resolve mutually exclusive state after processing all commands.
    void SetActive(UiControlId id, bool active) {
        RequireFrame();
        const auto resolved = Resolve(id);
        for (auto& item : m_Items)
            if (item.id == resolved) {
                item.options.active = active;
                return;
            }
        throw std::out_of_range("UI control was not declared");
    }
    auto Toggle(UiControlId id, std::string_view label, bool& value, UiOptions options = {}) -> bool {
        auto&      item    = Add(id, Kind::Toggle, label, options, TextSize(label, options));
        const bool changed = Clicked(item);
        if (changed) value = !value;
        item.options.selected = value;
        return changed;
    }
    auto Slider(UiControlId id, float& value, float minimum, float maximum, UiOptions options = {}) -> bool {
        if (!std::isfinite(minimum) || !std::isfinite(maximum) || maximum < minimum) throw std::invalid_argument("Invalid slider range");
        auto&       item   = Add(id, Kind::Slider, "", options, {160, 24});
        const float before = value;
        if (options.enabled && (m_Pressed == item.id || m_Click == item.id)) {
            if (const auto* previous = FindPrevious(item.id); previous && previous->rect.z > 0)
                value = minimum + (maximum - minimum) * std::clamp((m_Pointer.x - previous->rect.x) / previous->rect.z, 0.f, 1.f);
        }
        if (options.enabled && m_Focus == item.id && !WantsTextInput()) {
            if (m_NavLeft) value -= (maximum - minimum) * .01f;
            if (m_NavRight) value += (maximum - minimum) * .01f;
        }
        value      = std::clamp(value, minimum, maximum);
        item.value = maximum > minimum ? (value - minimum) / (maximum - minimum) : 0;
        return value != before;
    }
    auto TextField(UiControlId id, std::string& text, UiOptions options = {}) -> TextFieldResult {
        auto&           item = Add(id, Kind::Text, text, options, {180, std::max(24.f, m_Shaper.LineHeight(options.text.font_size) + 8)});
        TextFieldResult result;
        if (m_TextFocus != item.id) return result;
        if (!options.enabled || !m_TextEnabled) {
            Blur();
            return result;
        }
        if (m_EditOwner != item.id) {
            m_Edit.Begin(text);
            m_EditOwner   = item.id;
            m_TextScrollX = 0.f;
        }
        const bool drag_moved = m_TextDragging && !m_TextPointerPressed && std::abs(m_Pointer.x - m_TextDragLastX) > 0.5f;
        if ((m_TextPointerPressed || drag_moved) && m_Pressed == item.id) {
            if (const auto* prev = FindPrevious(item.id)) {
                if (m_Edit.composing) {
                    result.changed |= m_Edit.Replace(m_Edit.preedit);
                    m_Edit.CancelComposition();
                    m_App.SetTextInputSession(m_Session);
                }
                const float text_x0   = prev->rect.x + prev->options.text_padding.x - m_TextScrollX;
                const auto  hit_caret = HitTestTextCaret(m_Edit.text, options.text.font_size, m_Pointer.x - text_x0);
                m_Edit.cursor         = hit_caret;
#if defined(__ANDROID__)
                // Touch tap & thumb drag scrub the single caret cleanly without accidental selection.
                m_Edit.anchor = hit_caret;
#else
                if (m_TextPointerPressed && !m_TextPointerShift) {
                    m_Edit.anchor = hit_caret;
                }
#endif
                m_TextDragLastX = m_Pointer.x;
            }
        }
        for (const auto& event : m_TextEvents) {
            if (event.session != m_Session) continue;
            const auto edit = m_Edit.Handle(event);
            result.changed |= edit.changed;
            result.submitted |= edit.submitted;
            result.cancelled |= edit.cancelled;
            if (edit.blurred || edit.submitted || edit.cancelled) {
                Blur();
                break;
            }
        }
        if (result.changed) text.assign(m_Edit.text);
        item.label = text;
        if (m_TextFocus == item.id) {
            item.label = m_Edit.text;
            if (m_Edit.composing) {
                const auto [first, last] = m_Edit.Selection();
                item.label.replace(first, last - first, m_Edit.preedit);
                item.caret     = first + m_Edit.preedit_cursor;
                item.sel_start = first;
                item.sel_end   = first + m_Edit.preedit.size();
                item.composing = true;
            } else {
                const auto [first, last] = m_Edit.Selection();
                item.caret     = m_Edit.cursor;
                item.sel_start = first;
                item.sel_end   = last;
                item.composing = false;
            }
            item.editing = true;
            m_App.SyncTextInputState(item.label, item.caret, m_Edit.composing ? item.caret : m_Edit.anchor,
                                     item.composing, item.sel_start, item.sel_end);
        }
        result.focused = m_TextFocus == item.id;
        return result;
    }
    auto TreeRow(UiControlId id, std::string_view label, unsigned depth, bool selected, bool has_children,
                 bool collapsed, UiOptions options = {}) -> TreeRowResult {
        options.selected       = selected;
        auto& item             = Add(id, Kind::Tree, label, options, TextSize(label, options));
        item.indent            = depth * 16.f;
        item.has_children      = has_children;
        item.collapsed         = collapsed;
        const bool  clicked    = Clicked(item);
        const auto* previous   = FindPrevious(item.id);
        const bool  disclosure = clicked && has_children && previous && m_Pointer.x < previous->rect.x + item.indent + 20;
        return {.clicked = clicked && !disclosure, .toggle_collapse = disclosure};
    }
    void ProgressBar(UiControlId id, float fraction, UiOptions options = {}) {
        auto& item = Add(id, Kind::Progress, "", options, {160, 20});
        item.value = std::clamp(fraction, 0.f, 1.f);
        m_Motions.Animate<float>(UiId("trail", item.id.value), item.value, options.motion);
    }
    void RadialCooldown(UiControlId id, float remaining_ratio, UiOptions options = {}) {
        auto& item = Add(id, Kind::Radial, "", options, {48, 48});
        item.value = std::clamp(remaining_ratio, 0.f, 1.f);
    }
    void Viewport(UiControlId id, rg::TextureHandle texture, UiOptions options = {}) {
        auto& item   = Add(id, Kind::Viewport, "", options, {160, 90});
        item.texture = {.type = UiTextureSlot::Type::RenderGraph, .rg_texture = texture};
    }
    void Image(UiControlId id, rg::TextureHandle texture, UiOptions options = {}) { Viewport(id, texture, options); }
    void Image(UiControlId id, std::shared_ptr<const UiTextureData> texture, UiOptions options = {}) {
        if (!texture) throw std::invalid_argument("UI image texture is null");
        auto& item    = Add(id, Kind::Image, "", options, {static_cast<float>(texture->width), static_cast<float>(texture->height)});
        item.texture  = {.resource_id = texture->id, .linear = texture->linear};
        item.resource = std::move(texture);
    }

    auto EndFrame() -> const UiDrawData& {
        if (!m_InFrame || m_Stack.size() != 1 || !m_IdNames.empty()) throw std::logic_error("Unbalanced UI frame");
        m_Layout.Layout(m_Viewport);
        m_Motions.Step(m_Dt);
        m_DrawData.Clear();
        m_DrawData.textures.clear();
        m_DrawData.display_size = {static_cast<float>(m_App.GetWindowWidth()), static_cast<float>(m_App.GetWindowHeight())};
        m_DrawData.dpi_scale    = m_Scale;
        m_Controls.clear();
        bool focused_present = false;
        for (auto& item : m_Items) {
            const auto& node = m_Layout.Node(item.node);
            item.rect        = node.rect;
            item.clip        = node.clip_rect;
            item.radius      = node.clip_radius;
            if (!item.name.empty()) m_Controls.insert_or_assign(std::string(item.name), UiControlInfo{.rect = item.rect, .enabled = item.options.enabled});
            if (item.kind == Kind::Scroll) {
                m_Scroll[item.id] = node.style.scroll_offset;
                item.scroll_max   = {std::max(0.f, node.content_size.x - item.rect.z + node.style.padding.left + node.style.padding.right),
                                     std::max(0.f, node.content_size.y - item.rect.w + node.style.padding.top + node.style.padding.bottom)};
            }
            focused_present |= m_TextFocus == item.id && item.options.enabled;
            Emit(item);
        }
        if (m_TextFocus && !focused_present) Blur();
        if (m_Focus && !m_Declared.contains(*m_Focus)) m_Focus.reset();
        if (m_Pressed && !m_Declared.contains(*m_Pressed)) m_Pressed.reset();
        std::erase_if(m_Scroll, [&](const auto& pair) { return !m_Declared.contains(pair.first); });
        m_Previous.swap(m_Items);
        m_InFrame = false;
        return m_DrawData;
    }

private:
    using Key = hid::VirtualKeyCode;
    enum class Kind { Panel,
                      Scroll,
                      Label,
                      Button,
                      Toggle,
                      Slider,
                      Text,
                      Tree,
                      Progress,
                      Radial,
                      Viewport,
                      Image };
    struct Item {
        UiId                                 id;
        std::pmr::string                     name, label;
        Kind                                 kind = Kind::Panel;
        UiOptions                            options;
        LayoutIndex                          node = no_layout;
        math::vec4f                          rect{}, clip{}, radius{};
        math::vec2f                          scroll_max{};
        UiTextureSlot                        texture;
        std::shared_ptr<const UiTextureData> resource;
        float                                value = 0, indent = 0;
        std::size_t                          caret     = 0;
        std::size_t                          sel_start = 0;
        std::size_t                          sel_end   = 0;
        bool                                 editing = false, composing = false, has_children = false, collapsed = false;
    };
    static auto Contains(math::vec4f rect, math::vec2f point) -> bool {
        return point.x >= rect.x && point.y >= rect.y && point.x < rect.x + rect.z && point.y < rect.y + rect.w;
    }
    auto Hit(const Item& item) const -> bool {
        if (!Contains(item.rect, m_Pointer) || !Contains({item.clip.x, item.clip.y, item.clip.z - item.clip.x, item.clip.w - item.clip.y}, m_Pointer)) return false;
        const std::array<math::vec2f, 4> corners{{{item.clip.x, item.clip.y}, {item.clip.z, item.clip.y}, {item.clip.z, item.clip.w}, {item.clip.x, item.clip.w}}};
        for (unsigned i = 0; i < 4; ++i) {
            const float radius = std::max(0.f, std::min({item.radius[i], (item.clip.z - item.clip.x) * .5f, (item.clip.w - item.clip.y) * .5f}));
            const float x = std::abs(m_Pointer.x - corners[i].x), y = std::abs(m_Pointer.y - corners[i].y);
            if (x < radius && y < radius && (x - radius) * (x - radius) + (y - radius) * (y - radius) > radius * radius) return false;
        }
        return true;
    }
    static auto Interactive(Kind kind) -> bool {
        return kind == Kind::Button || kind == Kind::Toggle || kind == Kind::Slider || kind == Kind::Text || kind == Kind::Tree || kind == Kind::Viewport;
    }
    auto Resolve(UiControlId id) const -> UiId { return id.name.empty() ? m_Ids.Get(id.id) : m_Ids.Get(id.name); }
    auto FindPrevious(UiId id) const -> const Item* {
        for (const auto& item : m_Previous)
            if (item.id == id) return &item;
        return nullptr;
    }
    auto TextSize(std::string_view text, const UiOptions& options) -> math::vec2f {
        auto size = m_Shaper.MeasureText(text, options.text.font_size);
        return {size.x + options.text_padding.x * 2, std::max(22.f, size.y + options.text_padding.y * 2)};
    }
    void RequireFrame() const {
        if (!m_InFrame) throw std::logic_error("BeginFrame must precede UI declarations");
    }
    auto Add(UiControlId id, Kind kind, std::string_view label, UiOptions options, math::vec2f intrinsic) -> Item& {
        RequireFrame();
        const auto resolved = Resolve(id);
        if (!m_Declared.insert(resolved).second) throw std::logic_error("Duplicate UI ID; use PushId scopes");
        auto& item = m_Items.emplace_back();
        item.id    = resolved;
        if (!id.name.empty()) {
            for (const auto& scope : m_IdNames) {
                item.name += scope;
                item.name += '/';
            }
            item.name += id.name;
        }
        item.label   = label;
        item.kind    = kind;
        item.options = options;
        item.node    = m_Layout.Add(m_Stack.back(), options.layout, intrinsic);
        if (Interactive(kind)) {
            m_Motions.Animate<float>(UiId("hover", resolved.value), options.enabled && m_Hover == resolved ? 1.f : 0.f);
            m_Motions.Animate<float>(UiId("press", resolved.value), options.enabled && m_Pressed == resolved ? 1.f : 0.f);
        }
        return item;
    }
    void AddAnonymous(Kind kind, std::string_view label, UiOptions options, math::vec2f intrinsic) {
        RequireFrame();
        auto& item   = m_Items.emplace_back();
        item.kind    = kind;
        item.label   = label;
        item.options = options;
        item.node    = m_Layout.Add(m_Stack.back(), options.layout, intrinsic);
    }
    void BeginContainer(LayoutStyle layout, BoxStyle box) {
        AddAnonymous(Kind::Panel, "", {.layout = layout, .box = box}, {});
        m_Stack.push_back(m_Items.back().node);
    }
    auto Clicked(const Item& item) const -> bool { return item.options.enabled && m_Click == item.id; }
    auto HitTestTextCaret(std::string_view text, float font, float local_x) -> std::size_t {
        if (text.empty() || local_x <= 0.f) return 0;
        std::size_t pos    = 0;
        float       prev_x = 0.f;
        while (pos < text.size()) {
            const std::size_t next   = TextEditState::Next(text, pos);
            const float       next_x = m_Shaper.MeasureText(text.substr(0, next), font).x;
            if (local_x < (prev_x + next_x) * 0.5f) return pos;
            pos    = next;
            prev_x = next_x;
        }
        return text.size();
    }
    void FocusText(UiId id) {
        if (m_TextFocus == id) return;
        Blur();
        m_TextFocus = id;
        m_EditOwner.reset();
        m_TextScrollX = 0.f;
        m_Session     = ++m_NextSession;
        m_App.SetTextInputSession(m_Session);
        m_TextActiveThisFrame = true;
    }
    void Blur() {
        if (m_Session) {
            m_App.SetTextInputSession(0);
            m_TextActiveThisFrame = true;
        }
        m_TextFocus.reset();
        m_Session      = 0;
        m_TextScrollX  = 0.f;
        m_TextDragging = false;
        m_Edit.CancelComposition();
    }
    void Navigate(const hid::InputState& input) {
        std::array<bool, navigation_keys.size()> pressed{};
        for (std::size_t i = 0; i < navigation_keys.size(); ++i) {
            const auto key = navigation_keys[i];
            if (!m_KeyboardEnabled || WantsTextInput()) m_BlockedKeys[i] |= input.GetBool(key) || input.GetBoolNew(key);
            pressed[i] = m_KeyboardEnabled && !WantsTextInput() && !m_BlockedKeys[i] && input.GetBoolNew(key);
            m_BlockedKeys[i] &= input.GetBool(key);
        }
        m_NavLeft          = pressed[3];
        m_NavRight         = pressed[4];
        const bool forward = pressed[0] || pressed[2], backward = pressed[1];
        if (forward || backward) {
            std::pmr::vector<const Item*> controls;
            for (const auto& item : m_Previous)
                if (Interactive(item.kind) && item.kind != Kind::Viewport && item.options.enabled) controls.push_back(&item);
            if (!controls.empty()) {
                std::size_t index = backward ? 0 : controls.size() - 1;
                for (std::size_t i = 0; i < controls.size(); ++i)
                    if (m_Focus == controls[i]->id) index = i;
                index   = backward ? (index + controls.size() - 1) % controls.size() : (index + 1) % controls.size();
                m_Focus = controls[index]->id;
                if (controls[index]->kind == Kind::Text && m_TextEnabled) FocusText(*m_Focus);
            }
        }
        if ((pressed[5] || pressed[6]) && m_Focus && !WantsTextInput()) m_Click = m_Focus;
    }
    auto Primitive(const Item& item, math::vec4f rect, BoxStyle style) const -> UiPrimitive {
        const auto  clip    = DisplayRect({item.clip.x, item.clip.y, item.clip.z - item.clip.x, item.clip.w - item.clip.y});
        const float opacity = std::clamp(style.opacity, 0.f, 1.f) * (item.options.enabled ? 1.f : .45f);
        style.bg.a *= opacity;
        style.bg_end.a *= opacity;
        style.border_color.a *= opacity;
        style.shadow_color.a *= opacity;
        return {.bounds = DisplayRect(rect), .clip_rect = {clip.x, clip.y, clip.x + clip.z, clip.y + clip.w}, .clip_radius = item.radius * m_Scale, .corner_radius = style.corner_radius * m_Scale, .fill_color = style.bg, .fill_color_end = style.bg_end, .border_color = style.border_color, .shadow_color = style.shadow_color, .uv_rect = {0, 0, 1, 1}, .style_params = {style.border_width * m_Scale, style.shadow_blur * m_Scale, style.shadow_offset.x * m_Scale, style.shadow_offset.y * m_Scale}, .extra_params = {style.skew_x, style.bg_end.a > 0 ? 1.f : 0.f, 1, 0}};
    }
    void Emit(const Item& item) {
        auto style = item.options.box;
        if (Interactive(item.kind)) {
            const float hover = m_Motions.Value<float>(UiId("hover", item.id.value));
            const float press = m_Motions.Value<float>(UiId("press", item.id.value));
            if (item.options.active || item.options.selected) {
                style.bg           = {.169f, .329f, .502f, 1};
                style.bg_end       = {.141f, .282f, .431f, 1};
                style.border_color = {.290f, .494f, .710f, .9f};
                style.border_width = 1;
            }
            if (item.kind == Kind::Text && m_TextFocus == item.id) {
                style.border_color = {.290f, .494f, .710f, 1};
                style.border_width = 1;
            }
            const float add = .04f * hover + .025f * press;
            style.bg.r += add;
            style.bg.g += add;
            style.bg.b += add;
            if (style.bg_end.a > 0) {
                style.bg_end.r += add;
                style.bg_end.g += add;
                style.bg_end.b += add;
            }
        }
        auto primitive = Primitive(item, item.rect, style);
        if (item.kind == Kind::Viewport || item.kind == Kind::Image) {
            primitive.kind            = std::to_underlying(UiPrimitiveKind::Image);
            primitive.fill_color      = math::Color::White();
            primitive.fill_color.a    = std::clamp(style.opacity, 0.f, 1.f) * (item.options.enabled ? 1.f : .45f);
            primitive.texture_index   = static_cast<std::uint32_t>(m_DrawData.texture_slots.size() + 2);
            primitive.sampler_nearest = !item.texture.linear;
            m_DrawData.texture_slots.push_back(item.texture);
            if (item.resource) m_DrawData.textures.push_back(item.resource);
        } else if (item.kind == Kind::Radial) {
            primitive.kind       = std::to_underlying(UiPrimitiveKind::RadialFill);
            primitive.fill_color = item.options.fill_color;
            primitive.fill_color.a *= std::clamp(style.opacity, 0.f, 1.f) * (item.options.enabled ? 1.f : .45f);
            primitive.extra_params = {-std::numbers::pi_v<float> * .5f, item.value * 2 * std::numbers::pi_v<float>, std::clamp(item.options.inner_radius_ratio, 0.f, 1.f), 0};
        }
        if (item.kind != Kind::Label && (style.bg.a > 0 || style.border_width > 0 || style.shadow_color.a > 0 || item.kind == Kind::Image || item.kind == Kind::Viewport || item.kind == Kind::Radial))
            m_DrawData.primitives.push_back(primitive);
        if (item.kind == Kind::Progress || item.kind == Kind::Slider) {
            if (item.kind == Kind::Progress) {
                auto trail = item.rect;
                trail.z *= std::clamp(std::max(item.value, m_Motions.Value<float>(UiId("trail", item.id.value))), 0.f, 1.f);
                style.bg           = item.options.trail_color;
                style.bg_end       = {};
                style.shadow_color = {};
                style.border_width = 0;
                m_DrawData.primitives.push_back(Primitive(item, trail, style));
            }
            auto fill = item.rect;
            fill.z *= item.value;
            style.bg           = item.options.fill_color;
            style.bg_end       = {};
            style.shadow_color = {};
            style.border_width = 0;
            m_DrawData.primitives.push_back(Primitive(item, fill, style));
        }
        if (item.kind == Kind::Tree && item.has_children) {
            const float font     = item.options.text.font_size;
            const auto  position = DisplayRect({item.rect.x + item.indent + 4,
                                                item.rect.y + (item.rect.w - m_Shaper.LineHeight(font)) * .5f, 0, 0});
            m_Shaper.EmitText(m_DrawData, item.collapsed ? "▸" : "▾", {position.x, position.y}, font * m_Scale,
                              item.options.text.color, primitive.clip_rect, primitive.clip_radius);
        }
        if (item.label.empty() && !item.editing) return;
        const float font = item.options.text.font_size;
        const auto  size = m_Shaper.MeasureText(item.label, font);
        float       x    = item.rect.x + (item.kind == Kind::Label ? 0 : item.options.text_padding.x) + item.indent + (item.kind == Kind::Tree ? 16 : 0);
        if (item.options.text.align == Align::Center) x = item.rect.x + (item.rect.z - size.x) * .5f;
        if (item.options.text.align == Align::End) x = item.rect.x + item.rect.z - size.x - item.options.text_padding.x;
        if (item.kind == Kind::Text && item.editing) {
            const float inner_w   = std::max(1.f, item.rect.z - item.options.text_padding.x * 2.f);
            const float caret_off = m_Shaper.MeasureText(std::string_view(item.label).substr(0, item.caret), font).x;
            if (caret_off - m_TextScrollX > inner_w - 4.f) m_TextScrollX = caret_off - (inner_w - 4.f);
            if (caret_off - m_TextScrollX < 0.f) m_TextScrollX = caret_off;
            m_TextScrollX = std::clamp(m_TextScrollX, 0.f, std::max(0.f, size.x - (inner_w - 4.f)));
            x -= m_TextScrollX;
        }
        const float y              = item.rect.y + (item.rect.w - m_Shaper.LineHeight(font)) * .5f;
        auto        text_primitive = primitive;
        text_primitive.clip_rect   = {std::max(primitive.clip_rect.x, primitive.bounds.x), std::max(primitive.clip_rect.y, primitive.bounds.y),
                                      std::min(primitive.clip_rect.z, primitive.bounds.x + primitive.bounds.z), std::min(primitive.clip_rect.w, primitive.bounds.y + primitive.bounds.w)};
        if (text_primitive.clip_rect.z <= text_primitive.clip_rect.x || text_primitive.clip_rect.w <= text_primitive.clip_rect.y) return;
        if (item.editing && !item.composing && item.sel_end > item.sel_start) {
            const float s0 = x + m_Shaper.MeasureText(std::string_view(item.label).substr(0, item.sel_start), font).x;
            const float s1 = x + m_Shaper.MeasureText(std::string_view(item.label).substr(0, item.sel_end), font).x;
            if (s1 > s0) {
                auto sel      = Primitive(item, {s0, y, s1 - s0, m_Shaper.LineHeight(font)}, {.bg = {0.133f, 0.827f, 0.773f, 0.28f}});
                sel.clip_rect = text_primitive.clip_rect;
                m_DrawData.primitives.push_back(sel);
            }
        }
        const auto position = DisplayRect({x, y, 0, 0});
        auto       color    = item.options.text.color;
        color.a *= std::clamp(item.options.box.opacity, 0.f, 1.f) * (item.options.enabled ? 1.f : .45f);
        m_Shaper.EmitText(m_DrawData, item.label, {position.x, position.y}, font * m_Scale, color, text_primitive.clip_rect, primitive.clip_radius);
        if (item.editing && item.composing && item.sel_end > item.sel_start) {
            const float s0 = x + m_Shaper.MeasureText(std::string_view(item.label).substr(0, item.sel_start), font).x;
            const float s1 = x + m_Shaper.MeasureText(std::string_view(item.label).substr(0, item.sel_end), font).x;
            if (s1 > s0) {
                auto underline      = Primitive(item, {s0, y + m_Shaper.LineHeight(font) - 1.f, s1 - s0, 1.5f}, {.bg = {color.r, color.g, color.b, 0.65f}});
                underline.clip_rect = text_primitive.clip_rect;
                m_DrawData.primitives.push_back(underline);
            }
        }
        if (item.editing) {
            const float caret_x = x + m_Shaper.MeasureText(std::string_view(item.label).substr(0, item.caret), font).x;
            auto        caret   = Primitive(item, {caret_x, y, 1.5f, m_Shaper.LineHeight(font)}, {.bg = color});
            caret.clip_rect     = text_primitive.clip_rect;
            m_DrawData.primitives.push_back(caret);
            const auto caret_position = DisplayRect({caret_x, y + m_Shaper.LineHeight(font), 0, 0});
            m_App.SetInputScreenPosition({static_cast<unsigned>(std::max(0.f, caret_position.x)), static_cast<unsigned>(std::max(0.f, caret_position.y))});
        }
    }
    static constexpr auto                    navigation_keys = std::array{Key::KEY_TAB, Key::KEY_UP, Key::KEY_DOWN, Key::KEY_LEFT, Key::KEY_RIGHT, Key::KEY_ENTER, Key::KEY_SPACE};
    platform::PlatformHost&                  m_App;
    MonospaceTextShaper                      m_Fallback;
    ITextShaper&                             m_Shaper;
    UiContextOptions                         m_Options;
    LayoutEngine                             m_Layout;
    MotionBank                               m_Motions;
    UiIdStack                                m_Ids;
    TextEditState                            m_Edit;
    UiDrawData                               m_DrawData;
    std::pmr::vector<Item>                   m_Items, m_Previous;
    std::pmr::vector<LayoutIndex>            m_Stack;
    std::pmr::vector<std::pmr::string>       m_IdNames;
    std::pmr::set<UiId>                      m_Declared;
    std::pmr::map<UiId, math::vec2f>         m_Scroll;
    std::map<std::string, UiControlInfo>     m_Controls;
    std::pmr::vector<hid::TextInputEvent>    m_TextEvents;
    std::optional<UiId>                      m_Pressed, m_Click, m_Hover, m_Focus, m_TextFocus, m_EditOwner;
    std::array<bool, navigation_keys.size()> m_BlockedKeys{};
    math::vec2f                              m_Viewport{}, m_Pointer{};
    float                                    m_Dt = 0, m_Scale = 1, m_TextScrollX = 0, m_TextDragLastX = 0;
    std::uint64_t                            m_Session = 0, m_NextSession = 0;
    bool                                     m_InFrame = false, m_PointerEnabled = true, m_KeyboardEnabled = true, m_TextEnabled = true;
    bool                                     m_WaitForRelease = false, m_ConsumedPointer = false, m_ConsumedWheel = false;
    bool                                     m_TextActiveThisFrame = false, m_RoutingBlur = false, m_NavLeft = false, m_NavRight = false;
    bool                                     m_TextPointerPressed = false, m_TextDragging = false, m_TextPointerShift = false;
};

}  // namespace hitagi::gui
