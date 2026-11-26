export module gui:layout;
import std;
import math;
import :ui_types;

export namespace hitagi::gui {

struct LayoutStyle {
    Direction                direction = Direction::Column;
    Length                   width = Length::Fit(), height = Length::Fit();
    float                    min_width = 0, max_width = std::numeric_limits<float>::max();
    float                    min_height = 0, max_height = std::numeric_limits<float>::max();
    Insets                   padding{}, margin{};
    float                    gap     = 0;
    Align                    align   = Align::Start;
    Justify                  justify = Justify::Start;
    bool                     scroll  = false;
    math::vec2f              scroll_offset{};
    math::vec4f              clip_radius{};
    std::optional<HudAnchor> anchor;
    bool                     anchor_viewport = false;
    math::vec2f              anchor_offset{};
};

using LayoutIndex                      = std::uint32_t;
inline constexpr LayoutIndex no_layout = std::numeric_limits<LayoutIndex>::max();
struct LayoutNode {
    LayoutStyle style;
    math::vec2f intrinsic{}, measured{}, content_size{};
    math::vec4f rect{}, clip_rect{}, clip_radius{};
    LayoutIndex parent = no_layout, first_child = no_layout, last_child = no_layout, next_sibling = no_layout;
};

// One bounded allocation at construction; BeginFrame and all node allocations use
// the supplied arena, with no heap fallback. Exceeding capacity throws bad_alloc.
class LayoutEngine {
public:
    explicit LayoutEngine(std::size_t capacity = 4096)
        : m_Capacity(capacity), m_Storage(capacity * sizeof(LayoutNode) + alignof(LayoutNode)) { BeginFrame(); }
    ~LayoutEngine() { std::destroy_n(m_Nodes.data(), m_Count); }
    void BeginFrame() {
        std::destroy_n(m_Nodes.data(), m_Count);
        m_Count = 0;
        // Recreate the resource to rewind its supplied buffer on every STL,
        // including implementations whose release() only releases upstream blocks.
        m_Arena.emplace(m_Storage.data(), m_Storage.size(), std::pmr::null_memory_resource());
        auto* storage = std::pmr::polymorphic_allocator<LayoutNode>(&*m_Arena).allocate(m_Capacity);
        m_Nodes       = std::span<LayoutNode>(storage, m_Capacity);
    }
    auto Add(LayoutIndex parent = no_layout, LayoutStyle style = {}, math::vec2f intrinsic = {}) -> LayoutIndex {
        if (m_Count == m_Capacity) throw std::bad_alloc();
        if (parent != no_layout && parent >= m_Count) throw std::out_of_range("UI layout parent");
        const auto index = static_cast<LayoutIndex>(m_Count++);
        std::construct_at(m_Nodes.data() + index, LayoutNode{.style = style, .intrinsic = intrinsic, .parent = parent});
        if (parent != no_layout) {
            auto& p = m_Nodes[parent];
            if (p.last_child != no_layout)
                m_Nodes[p.last_child].next_sibling = index;
            else
                p.first_child = index;
            p.last_child = index;
        }
        return index;
    }
    auto Node(LayoutIndex index) -> LayoutNode& {
        if (index >= m_Count) throw std::out_of_range("UI layout node");
        return m_Nodes[index];
    }
    auto Node(LayoutIndex index) const -> const LayoutNode& {
        if (index >= m_Count) throw std::out_of_range("UI layout node");
        return m_Nodes[index];
    }
    auto Size() const -> std::size_t { return m_Count; }
    void Layout(math::vec2f viewport) {
        m_Viewport = {0, 0, std::max(0.f, viewport.x), std::max(0.f, viewport.y)};
        for (LayoutIndex i = 0; i < Size(); ++i)
            if (Node(i).parent == no_layout) {
                Measure(i, viewport);
                Arrange(i, m_Viewport, m_Viewport, {});
            }
    }

private:
    static auto Resolve(Length length, float available, float fit) -> float {
        switch (length.kind) {
            case Length::Kind::Px:
                return std::max(0.f, length.value);
            case Length::Kind::Percent:
                return std::max(0.f, available * length.value * 0.01f);
            case Length::Kind::Grow:
                return 0;
            case Length::Kind::Fit:
                return fit;
        }
        return fit;
    }
    static auto Constrain(float v, float minimum, float maximum) -> float {
        return std::clamp(v, std::max(0.f, minimum), std::max({0.f, minimum, maximum}));
    }
    auto Measure(LayoutIndex index, math::vec2f available) -> math::vec2f {
        auto&             n = Node(index);
        const auto&       s = n.style;
        const math::vec2f padding{s.padding.left + s.padding.right, s.padding.top + s.padding.bottom};
        math::vec2f       inner{
            std::max(0.f, Resolve(s.width, available.x, available.x) - padding.x),
            std::max(0.f, Resolve(s.height, available.y, available.y) - padding.y)};
        if (s.width.kind == Length::Kind::Grow) inner.x = std::max(0.f, available.x - padding.x);
        if (s.height.kind == Length::Kind::Grow) inner.y = std::max(0.f, available.y - padding.y);
        math::vec2f content = n.intrinsic;
        unsigned    count   = 0;
        for (auto c = n.first_child; c != no_layout; c = Node(c).next_sibling) {
            auto        size = Measure(c, inner);
            const auto& cs   = Node(c).style;
            if (cs.anchor) continue;
            size += math::vec2f{cs.margin.left + cs.margin.right, cs.margin.top + cs.margin.bottom};
            if (s.direction == Direction::Overlay) {
                content.x = std::max(content.x, size.x);
                content.y = std::max(content.y, size.y);
            } else {
                const unsigned main = s.direction == Direction::Row ? 0 : 1;
                content[main] += size[main] + (count ? s.gap : 0);
                content[1 - main] = std::max(content[1 - main], size[1 - main]);
            }
            ++count;
        }
        n.measured = {
            Constrain(Resolve(s.width, available.x, content.x + padding.x), s.min_width, s.max_width),
            Constrain(Resolve(s.height, available.y, content.y + padding.y), s.min_height, s.max_height)};
        return n.measured;
    }
    static auto AnchorFraction(HudAnchor anchor) -> math::vec2f {
        switch (anchor) {
            case HudAnchor::TopLeft:
                return {0, 0};
            case HudAnchor::TopCenter:
                return {.5f, 0};
            case HudAnchor::TopRight:
                return {1, 0};
            case HudAnchor::CenterLeft:
                return {0, .5f};
            case HudAnchor::Center:
                return {.5f, .5f};
            case HudAnchor::CenterRight:
                return {1, .5f};
            case HudAnchor::BottomLeft:
                return {0, 1};
            case HudAnchor::BottomCenter:
                return {.5f, 1};
            case HudAnchor::BottomRight:
                return {1, 1};
        }
        return {};
    }
    void Arrange(LayoutIndex index, math::vec4f rect, math::vec4f clip, math::vec4f radius) {
        auto&       n = Node(index);
        const auto& s = n.style;
        n.rect        = rect;
        n.clip_rect   = clip;
        n.clip_radius = radius;
        const math::vec4f inner{rect.x + s.padding.left, rect.y + s.padding.top,
                                std::max(0.f, rect.z - s.padding.left - s.padding.right),
                                std::max(0.f, rect.w - s.padding.top - s.padding.bottom)};
        if (s.scroll) {
            const auto inherited_clip   = clip;
            const auto inherited_radius = radius;
            clip                        = {std::max(clip.x, rect.x), std::max(clip.y, rect.y),
                                           std::min(clip.z, rect.x + rect.z), std::min(clip.w, rect.y + rect.w)};
            clip.z                      = std::max(clip.x, clip.z);
            clip.w                      = std::max(clip.y, clip.w);
            // The GPU ABI carries one rounded clip. A nested scroll adopts its
            // own radii when its rectangle is wholly inside the inherited clip.
            if (clip.x == rect.x && clip.y == rect.y && clip.z == rect.x + rect.z && clip.w == rect.y + rect.w)
                radius = s.clip_radius;
            if (clip.x == inherited_clip.x && clip.y == inherited_clip.y && clip.z == inherited_clip.z && clip.w == inherited_clip.w)
                for (unsigned corner = 0; corner < 4; ++corner) radius[corner] = std::max(radius[corner], inherited_radius[corner]);
            n.clip_rect   = clip;
            n.clip_radius = radius;
        }
        const unsigned    main  = s.direction == Direction::Row ? 0 : 1;
        const unsigned    cross = 1 - main;
        const math::vec2f available{inner.z, inner.w};
        unsigned          count = 0;
        float             fixed = 0, weight = 0;
        for (auto c = n.first_child; c != no_layout; c = Node(c).next_sibling) {
            auto&             child     = Node(c);
            const auto&       cs        = child.style;
            const math::vec2f reference = cs.anchor_viewport ? math::vec2f{m_Viewport.z, m_Viewport.w} : available;
            // Resolve percentage sizes against the final parent allocation;
            // intrinsic Fit sizes were computed by the single measure pass.
            child.measured = {
                Constrain(Resolve(cs.width, reference.x, child.measured.x), cs.min_width, cs.max_width),
                Constrain(Resolve(cs.height, reference.y, child.measured.y), cs.min_height, cs.max_height)};
            if (child.style.anchor) continue;
            const auto  length = main == 0 ? cs.width : cs.height;
            const float margin = main == 0 ? cs.margin.left + cs.margin.right : cs.margin.top + cs.margin.bottom;
            fixed += margin;
            if (length.kind == Length::Kind::Grow)
                weight += std::max(0.f, length.value);
            else
                fixed += child.measured[main];
            ++count;
        }
        const float gaps = count > 1 ? s.gap * (count - 1) : 0;
        // Solve sum(clamp(weight * unit, min, max)) = free using bounded
        // bisection. This redistributes space after any grow child hits a limit.
        float low = 0, high = std::max(0.f, available[main] - fixed - gaps);
        if (weight > 0) {
            float min_weight = weight;
            for (auto c = n.first_child; c != no_layout; c = Node(c).next_sibling) {
                const auto& cs = Node(c).style;
                const auto  l  = main == 0 ? cs.width : cs.height;
                if (!cs.anchor && l.kind == Length::Kind::Grow && l.value > 0) min_weight = std::min(min_weight, l.value);
            }
            high /= min_weight;
        }
        for (int iteration = 0; weight > 0 && iteration < 32; ++iteration) {
            const float unit = (low + high) * .5f;
            float       sum  = 0;
            for (auto c = n.first_child; c != no_layout; c = Node(c).next_sibling) {
                const auto& cs = Node(c).style;
                const auto  l  = main == 0 ? cs.width : cs.height;
                if (!cs.anchor && l.kind == Length::Kind::Grow)
                    sum += Constrain(unit * std::max(0.f, l.value), main == 0 ? cs.min_width : cs.min_height, main == 0 ? cs.max_width : cs.max_height);
            }
            if (sum > available[main] - fixed - gaps)
                high = unit;
            else
                low = unit;
        }
        float       used = gaps;
        math::vec2f content{};
        for (auto c = n.first_child; c != no_layout; c = Node(c).next_sibling) {
            auto&             child = Node(c);
            const auto&       cs    = child.style;
            auto&             size  = child.measured;
            const math::vec2f margins{cs.margin.left + cs.margin.right, cs.margin.top + cs.margin.bottom};
            const auto        ml = main == 0 ? cs.width : cs.height;
            const auto        cl = cross == 0 ? cs.width : cs.height;
            if (s.direction != Direction::Overlay && !cs.anchor && ml.kind == Length::Kind::Grow)
                size[main] = Constrain(low * std::max(0.f, ml.value), main == 0 ? cs.min_width : cs.min_height, main == 0 ? cs.max_width : cs.max_height);
            if (s.direction == Direction::Overlay || cs.anchor) {
                if (cs.width.kind == Length::Kind::Grow || (s.direction == Direction::Overlay && s.align == Align::Stretch && cs.width.kind == Length::Kind::Fit))
                    size.x = Constrain(available.x - margins.x, cs.min_width, cs.max_width);
                if (cs.height.kind == Length::Kind::Grow) size.y = Constrain(available.y - margins.y, cs.min_height, cs.max_height);
            } else if (cl.kind == Length::Kind::Grow || (s.align == Align::Stretch && cl.kind == Length::Kind::Fit))
                size[cross] = Constrain(available[cross] - margins[cross], cross == 0 ? cs.min_width : cs.min_height, cross == 0 ? cs.max_width : cs.max_height);
            if (cs.anchor) continue;
            used += size[main] + margins[main];
            if (s.direction == Direction::Overlay) {
                content.x = std::max(content.x, size.x + margins.x);
                content.y = std::max(content.y, size.y + margins.y);
            } else
                content[cross] = std::max(content[cross], size[cross] + margins[cross]);
        }
        if (s.direction != Direction::Overlay) content[main] = used;
        n.content_size = content;
        if (s.scroll) {
            n.style.scroll_offset.x = std::clamp(s.scroll_offset.x, 0.f, std::max(0.f, content.x - available.x));
            n.style.scroll_offset.y = std::clamp(s.scroll_offset.y, 0.f, std::max(0.f, content.y - available.y));
        }
        const float spare  = std::max(0.f, available[main] - used);
        float       cursor = s.justify == Justify::Center ? spare * .5f : s.justify == Justify::End ? spare
                                                                                                    : 0;
        const float gap    = s.gap + (s.justify == Justify::SpaceBetween && count > 1 ? spare / (count - 1) : 0);
        for (auto c = n.first_child; c != no_layout; c = Node(c).next_sibling) {
            auto&       child = Node(c);
            const auto& cs    = child.style;
            const auto  size  = child.measured;
            math::vec2f position{inner.x + cs.margin.left, inner.y + cs.margin.top};
            if (cs.anchor) {
                const auto reference = cs.anchor_viewport ? m_Viewport : inner;
                const auto fraction  = AnchorFraction(*cs.anchor);
                position             = {reference.x + (reference.z - size.x) * fraction.x + cs.anchor_offset.x,
                                        reference.y + (reference.w - size.y) * fraction.y + cs.anchor_offset.y};
            } else {
                if (s.direction != Direction::Overlay)
                    position[main] += cursor;
                else {
                    const float main_margin = main == 0 ? cs.margin.left + cs.margin.right : cs.margin.top + cs.margin.bottom;
                    const float extra       = std::max(0.f, available[main] - size[main] - main_margin);
                    position[main] += s.justify == Justify::Center ? extra * .5f : s.justify == Justify::End ? extra
                                                                                                             : 0;
                }
                const float cross_margin = cross == 0 ? cs.margin.left + cs.margin.right : cs.margin.top + cs.margin.bottom;
                const float extra        = std::max(0.f, available[cross] - size[cross] - cross_margin);
                position[cross] += s.align == Align::Center ? extra * .5f : s.align == Align::End ? extra
                                                                                                  : 0;
                cursor += size[main] + (main == 0 ? cs.margin.left + cs.margin.right : cs.margin.top + cs.margin.bottom) + gap;
            }
            if (s.scroll && !cs.anchor_viewport) position -= s.scroll_offset;
            Arrange(c, {position.x, position.y, size.x, size.y}, clip, radius);
        }
    }
    std::size_t                                        m_Capacity;
    std::pmr::vector<std::byte>                        m_Storage;
    std::optional<std::pmr::monotonic_buffer_resource> m_Arena;
    std::span<LayoutNode>                              m_Nodes;
    std::size_t                                        m_Count = 0;
    math::vec4f                                        m_Viewport{};
};

}  // namespace hitagi::gui
