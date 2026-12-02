export module hid:input_state;
import interop.magic_enum;

import std;
import utils;
import math;
import core;

import :types;

export namespace hitagi::hid {

// UTF-16 offsets match Windows IME and JavaScript string indices. Events are
// ordered and consumed once, independently of the fixed GUI timestep.
struct TextInputEvent {
    enum class Kind {
        Start,
        Update,
        Commit,
        End,
        Key,
        Blur,
        Select
    };
    Kind                            kind    = Kind::Commit;
    std::uint64_t                   session = 0;
    std::u16string                  text;
    std::uint32_t                   caret   = 0;
    std::uint32_t                   anchor  = 0;
    std::pmr::vector<std::uint8_t>  attributes;
    std::pmr::vector<std::uint32_t> clauses;
    std::uint32_t                   key     = 0;
    bool                            shift   = false;
    bool                            control = false;
};

class InputState {
public:
    InputState();
    void AdvanceFrame();

    inline void UpdateKeyState(VirtualKeyCode key, bool state) noexcept {
        m_KeyState[static_cast<std::size_t>(key)].Update(state);
    }
    inline void UpdatePointerState(float x, float y) noexcept {
        m_MouseState.position.Update(math::vec2f{x, y});
    }
    // Accumulates relative pointer deltas across native polling within one frame.
    // Latched by AdvanceFrame() so multiple systems can read the frame delta
    // without destructive consumption. Positive axes mean right and down.
    void AddRelativeMouseDelta(math::vec2f delta) noexcept {
        if (!m_RelativeMouseDirty) m_RelativeMouseDelta = {};
        m_RelativeMouseDelta += delta;
        m_RelativeMouseDirty = true;
    }
    void ClearRelativeMouseDelta() noexcept {
        m_RelativeMouseDelta = {};
        m_RelativeMouseDirty = false;
    }
    auto GetRelativeMouseDelta() const noexcept -> math::vec2f { return m_RelativeMouseDelta; }
    inline void UpdateWheelState(float delta_v, float delta_h) noexcept {
        m_MouseState.scroll.Update(m_MouseState.scroll.current + math::vec2f{delta_v, delta_h});
    }
    inline void AppendInputText(const std::u32string& text) noexcept {
        m_TextInput.append(text);
        m_TextInputDirty = true;
    }
    void ResetInputState() noexcept;
    void SetTextInputSession(std::uint64_t session) { m_TextSession = session; }
    auto GetTextInputSession() const noexcept { return m_TextSession; }
    void PushTextInput(TextInputEvent event) {
        if (!m_TextSession) return;
        event.session = m_TextSession;
        m_TextEvents.emplace_back(std::move(event));
    }
    auto DrainTextInput() -> std::pmr::vector<TextInputEvent> { return std::exchange(m_TextEvents, {}); }

    bool  GetBool(std::variant<VirtualKeyCode, MouseEvent> event) const;
    bool  GetBoolNew(std::variant<VirtualKeyCode, MouseEvent> event) const;
    bool  GetBoolReleased(VirtualKeyCode key) const;
    float GetFloat(std::variant<VirtualKeyCode, MouseEvent> event) const;
    float GetFloatDelta(std::variant<VirtualKeyCode, MouseEvent> event) const;

    const std::u32string& GetInputText() const noexcept { return m_TextInput; };

private:
    std::array<KeyState, static_cast<std::size_t>(VirtualKeyCode::NUM)> m_KeyState;
    MouseState                                                          m_MouseState{};
    math::vec2f                                                         m_RelativeMouseDelta{};
    bool                                                                m_RelativeMouseDirty = false;
    std::u32string                                                      m_TextInput;
    bool                                                                m_TextInputDirty = false;
    std::uint64_t                                                       m_TextSession    = 0;
    std::pmr::vector<TextInputEvent>                                    m_TextEvents;
};

}  // namespace hitagi::hid

namespace hitagi::hid {
InputState::InputState()
    : m_KeyState(utils::create_array<KeyState, static_cast<std::size_t>(VirtualKeyCode::NUM)>(
          KeyState{
              .current  = false,
              .previous = false,
              .dirty    = false,
          })) {}

void InputState::AdvanceFrame() {
    for (auto&& state : m_KeyState) {
        state.ClearDirty();
    }

    m_MouseState.position.ClearDirty();
    m_MouseState.scroll.ClearDirty();

    if (m_RelativeMouseDirty) {
        m_RelativeMouseDirty = false;
    } else {
        m_RelativeMouseDelta = {};
    }

    if (m_TextInputDirty) {
        m_TextInputDirty = false;
    } else {
        m_TextInput.clear();
    }
}

void InputState::ResetInputState() noexcept {
    ClearRelativeMouseDelta();
    for (auto&& state : m_KeyState) {
        state.current  = false;
        state.previous = false;
        state.dirty    = false;
        state.pressed  = false;
        state.released = false;
    }

    m_MouseState.position.previous = m_MouseState.position.current;
    m_MouseState.position.dirty    = false;
    m_MouseState.scroll.current    = {};
    m_MouseState.scroll.previous   = {};
    m_MouseState.scroll.dirty      = false;
    m_TextInput.clear();
    m_TextInputDirty = false;
}

bool InputState::GetBool(std::variant<VirtualKeyCode, MouseEvent> event) const {
    return std::visit(
        utils::Overloaded{
            [&](const VirtualKeyCode& key) -> bool {
                return m_KeyState[static_cast<std::size_t>(key)].current;
            },
            [&](const MouseEvent& event) -> bool {
                switch (event) {
                    case MouseEvent::MOVE_X:
                        return (m_MouseState.position.current[0] - m_MouseState.position.previous[0]) != 0;
                    case MouseEvent::MOVE_Y:
                        return (m_MouseState.position.current[1] - m_MouseState.position.previous[1]) != 0;
                    case MouseEvent::SCROLL_X:
                        return m_MouseState.scroll.current.x != 0;
                    case MouseEvent::SCROLL_Y:
                        return m_MouseState.scroll.current.y != 0;
                }
                throw std::logic_error(std::format("unimpletement mouse event: {}", magic_enum::enum_name(event)));
            },
        },
        event);
}

bool InputState::GetBoolNew(std::variant<VirtualKeyCode, MouseEvent> event) const {
    return std::visit(
        utils::Overloaded{
            [&](const VirtualKeyCode& key) -> bool {
                return m_KeyState[static_cast<std::size_t>(key)].pressed;
            },
            [&](const MouseEvent& event) -> bool {
                switch (event) {
                    case MouseEvent::MOVE_X:
                        return (m_MouseState.position.current[0] - m_MouseState.position.previous[0]) != 0;
                    case MouseEvent::MOVE_Y:
                        return (m_MouseState.position.current[1] - m_MouseState.position.previous[1]) != 0;
                    case MouseEvent::SCROLL_X:
                        return m_MouseState.scroll.current.x != m_MouseState.scroll.previous.x;
                    case MouseEvent::SCROLL_Y:
                        return m_MouseState.scroll.current.y != m_MouseState.scroll.previous.y;
                }
                throw std::logic_error(std::format("unimpletement mouse event: {}", magic_enum::enum_name(event)));
            },
        },
        event);
}

bool InputState::GetBoolReleased(VirtualKeyCode key) const {
    const auto& state = m_KeyState[static_cast<std::size_t>(key)];
    return state.released;
}

float InputState::GetFloat(std::variant<VirtualKeyCode, MouseEvent> event) const {
    return std::visit(
        utils::Overloaded{
            [&](const VirtualKeyCode& key) -> float {
                return m_KeyState[static_cast<std::size_t>(key)].current ? 1.0f : 0.0f;
            },
            [&](const MouseEvent& event) -> float {
                switch (event) {
                    case MouseEvent::MOVE_X:
                        return m_MouseState.position.current[0];
                    case MouseEvent::MOVE_Y:
                        return m_MouseState.position.current[1];
                    case MouseEvent::SCROLL_X:
                        return m_MouseState.scroll.current.x;
                    case MouseEvent::SCROLL_Y:
                        return m_MouseState.scroll.current.y;
                }
                throw std::logic_error(std::format("unimpletement mouse event: {}", magic_enum::enum_name(event)));
            },
        },
        event);
}

float InputState::GetFloatDelta(std::variant<VirtualKeyCode, MouseEvent> event) const {
    return std::visit(
        utils::Overloaded{
            [&](const VirtualKeyCode& key) -> float {
                return m_KeyState[static_cast<std::size_t>(key)].pressed ? 1.0f : 0.0f;
            },
            [&](const MouseEvent& event) -> float {
                switch (event) {
                    case MouseEvent::MOVE_X:
                        return m_MouseState.position.current[0] - m_MouseState.position.previous[0];
                    case MouseEvent::MOVE_Y:
                        return m_MouseState.position.current[1] - m_MouseState.position.previous[1];
                    case MouseEvent::SCROLL_X:
                        return m_MouseState.scroll.current.x - m_MouseState.scroll.previous.x;
                    case MouseEvent::SCROLL_Y:
                        return m_MouseState.scroll.current.y - m_MouseState.scroll.previous.y;
                }
                throw std::logic_error(std::format("unimpletement mouse event: {}", magic_enum::enum_name(event)));
            },
        },
        event);
}

}  // namespace hitagi::hid
