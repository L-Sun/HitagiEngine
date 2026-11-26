export module gui:motion;
import std;
import math;
import :ui_types;

export namespace hitagi::gui {

enum class MotionKind { Spring,
                        EaseOutCubic,
                        Linear };
struct MotionOptions {
    MotionKind kind      = MotionKind::Spring;
    float      stiffness = 180, damping = 26.832816f;
    float      duration = .2f;
};

// Analytical damped oscillator: stable for large dt and no clock/substep state.
struct Motion {
    float         value = 0, target = 0, velocity = 0, start = 0, elapsed = 0;
    MotionOptions options;
    void          Retarget(float next, MotionOptions config = {}) {
        options = config;
        if (next == target) return;
        start   = value;
        target  = next;
        elapsed = 0;
    }
    void Step(float dt) {
        if (!std::isfinite(dt) || dt < 0) throw std::invalid_argument("Motion dt must be finite and nonnegative");
        if (dt == 0) return;
        if (options.kind != MotionKind::Spring) {
            elapsed += dt;
            float t = options.duration > 0 ? std::min(1.f, elapsed / options.duration) : 1;
            if (options.kind == MotionKind::EaseOutCubic) t = 1 - (1 - t) * (1 - t) * (1 - t);
            value    = start + (target - start) * t;
            velocity = 0;
            return;
        }
        const float k = std::max(0.f, options.stiffness), a = std::max(0.f, options.damping) * .5f;
        const float y            = value - target;
        const float discriminant = a * a - k;
        const float decay        = std::exp(-a * dt);
        if (std::abs(discriminant) < .0001f) {
            const float b = velocity + a * y;
            value         = target + (y + b * dt) * decay;
            velocity      = (velocity - a * b * dt) * decay;
        } else if (discriminant < 0) {
            const float w = std::sqrt(-discriminant), c = std::cos(w * dt), s = std::sin(w * dt);
            const float b = (velocity + a * y) / w;
            value         = target + decay * (y * c + b * s);
            velocity      = decay * (velocity * c - (a * b + w * y) * s);
        } else {
            const float d = std::sqrt(discriminant), r1 = -a + d, r2 = -a - d;
            const float c1 = (velocity - r2 * y) / (r1 - r2), c2 = y - c1;
            const float e1 = std::exp(r1 * dt), e2 = std::exp(r2 * dt);
            value    = target + c1 * e1 + c2 * e2;
            velocity = r1 * c1 * e1 + r2 * c2 * e2;
        }
    }
};

class MotionBank {
public:
    // Animate marks liveness for this frame. Step follows all declarations and
    // removes entries absent from those declarations. Value does not mark them.
    template <typename T>
    auto Animate(UiId id, T target, MotionOptions options = {}) -> T {
        static_assert(std::same_as<T, float> || std::same_as<T, math::vec2f> || std::same_as<T, math::Color>);
        constexpr auto count = Count<T>();
        auto [it, inserted]  = m_Entries.try_emplace(id);
        auto& entry          = it->second;
        if (!inserted && entry.components != count) throw std::logic_error("Motion ID changed type");
        entry.components = count;
        entry.visited    = true;
        for (unsigned i = 0; i < count; ++i) {
            const float next = Component(target, i);
            if (inserted)
                entry.motion[i] = {.value = next, .target = next, .start = next, .options = options};
            else
                entry.motion[i].Retarget(next, options);
        }
        return Value<T>(id);
    }
    template <typename T>
    auto Value(UiId id) const -> T {
        const auto& entry = m_Entries.at(id);
        if (entry.components != Count<T>()) throw std::logic_error("Motion ID type mismatch");
        T result{};
        for (unsigned i = 0; i < Count<T>(); ++i) {
            if constexpr (std::same_as<T, float>)
                result = entry.motion[i].value;
            else
                result[i] = entry.motion[i].value;
        }
        return result;
    }
    void Step(float dt) {
        if (!std::isfinite(dt) || dt < 0) throw std::invalid_argument("Motion dt must be finite and nonnegative");
        std::erase_if(m_Entries, [](const auto& pair) { return !pair.second.visited; });
        for (auto& [id, entry] : m_Entries) {
            for (unsigned i = 0; i < entry.components; ++i) entry.motion[i].Step(dt);
            entry.visited = false;
        }
    }
    auto Size() const -> std::size_t { return m_Entries.size(); }

private:
    template <typename T>
    static consteval auto Count() -> unsigned {
        if constexpr (std::same_as<T, float>)
            return 1;
        else if constexpr (std::same_as<T, math::vec2f>)
            return 2;
        else
            return 4;
    }
    template <typename T>
    static auto Component(const T& value, unsigned i) -> float {
        if constexpr (std::same_as<T, float>)
            return value;
        else
            return value[i];
    }
    struct Entry {
        std::array<Motion, 4> motion;
        unsigned              components = 0;
        bool                  visited    = false;
    };
    std::pmr::map<UiId, Entry> m_Entries;
};

}  // namespace hitagi::gui
