export module hid:input_router;
import std;
import :input_state;

export namespace hitagi::hid {

// IDs belong to one router; zero is never a layer. Popped IDs are not reused.
enum class InputLayerId : std::uint64_t { None = 0 };

struct InputLayerDesc {
    // False passes this channel to lower layers (unless modal stops traversal).
    bool pointer        = false;
    bool keyboard       = false;
    bool text_input     = false;
    bool relative_mouse = false;
    bool modal          = false;
};

struct InputRoutingState {
    InputLayerId pointer_owner    = InputLayerId::None;
    InputLayerId keyboard_owner   = InputLayerId::None;
    InputLayerId text_input_owner = InputLayerId::None;
    bool         relative_mouse   = false;
};

// Engine-thread policy only: does not mutate raw input or call the platform.
// Consumers must check ownership before reading InputState. Update preserves
// stack order; Pop removes the given layer, including a non-top layer.
class InputRouter {
public:
    auto Push(InputLayerDesc desc) -> InputLayerId;
    auto Pop(InputLayerId id) -> bool;
    auto Update(InputLayerId id, InputLayerDesc desc) -> bool;
    // The extra guard covers a GUI session ending during this frame, when the
    // platform session is already zero but confirmation keys still belong to UI.
    auto Resolve(const InputState& input, bool text_input_active_this_frame = false) const -> InputRoutingState;

private:
    struct Layer {
        InputLayerId   id;
        InputLayerDesc desc;
    };
    std::pmr::vector<Layer> m_Layers;
    std::uint64_t           m_NextId = 1;
};
}  // namespace hitagi::hid

namespace hitagi::hid {
auto InputRouter::Push(InputLayerDesc desc) -> InputLayerId {
    if (m_NextId == 0) throw std::overflow_error("Input layer IDs exhausted");
    const auto id = static_cast<InputLayerId>(m_NextId);
    m_Layers.push_back({.id = id, .desc = desc});
    ++m_NextId;
    return id;
}

auto InputRouter::Pop(InputLayerId id) -> bool {
    return std::erase_if(m_Layers, [id](const Layer& layer) { return layer.id == id; }) != 0;
}

auto InputRouter::Update(InputLayerId id, InputLayerDesc desc) -> bool {
    for (auto& layer : m_Layers) {
        if (layer.id != id) continue;
        layer.desc = desc;
        return true;
    }
    return false;
}

auto InputRouter::Resolve(const InputState& input, bool text_input_active_this_frame) const -> InputRoutingState {
    InputRoutingState state;
    for (auto it = m_Layers.rbegin(); it != m_Layers.rend(); ++it) {
        const auto& [id, desc] = *it;
        if (state.pointer_owner == InputLayerId::None && desc.pointer) {
            state.pointer_owner  = id;
            state.relative_mouse = desc.relative_mouse;
        }
        if (state.keyboard_owner == InputLayerId::None && desc.keyboard) state.keyboard_owner = id;
        if (state.text_input_owner == InputLayerId::None && desc.text_input) state.text_input_owner = id;
        if (desc.modal) break;
    }
    // A UI pointer or keyboard owner must never inherit another layer's capture.
    state.relative_mouse &= state.pointer_owner != InputLayerId::None && state.pointer_owner == state.keyboard_owner;
    // Text editing is a separate channel: raw gameplay/navigation keys and
    // relative capture stay blocked even if no eligible text layer remains.
    if (input.GetTextInputSession() || text_input_active_this_frame) {
        state.keyboard_owner = InputLayerId::None;
        state.relative_mouse = false;
    }
    return state;
}
}  // namespace hitagi::hid
