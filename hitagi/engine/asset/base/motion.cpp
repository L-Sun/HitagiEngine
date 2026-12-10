export module asset.base:motion;
import std;
import math;
import :resource;
import :extension_data;
import :animation;
import :pose;

export namespace hitagi::asset {
struct MotionEvent {
    std::pmr::string name;
    double           time = 0, duration = 0;
};
struct MotionState {
    std::pmr::string                     name;
    std::shared_ptr<const AnimationClip> clip;
    bool                                 looping = false;
    std::optional<std::uint32_t>         root_target;
    std::pmr::string                     next;
    double                               blend = .15;
    std::pmr::vector<MotionEvent>        events;
};
struct MotionTransition {
    // Empty source matches any state. Specific transitions take precedence.
    std::pmr::string from, to;
    double           blend = .15;
};
// Immutable shared data; requests and event names have host-defined meaning.
class MotionDefinition final : public Resource {
public:
    MotionDefinition(std::pmr::vector<MotionState> states, std::pmr::vector<MotionTransition> transitions,
                     std::string_view initial, std::string_view name = "");
    auto States() const noexcept -> std::span<const MotionState> { return m_States; }
    auto Transitions() const noexcept -> std::span<const MotionTransition> { return m_Transitions; }
    auto Initial() const noexcept -> std::string_view { return m_Initial; }
    auto InitialIndex() const noexcept -> std::size_t { return m_InitialIndex; }
    auto FindStateIndex(std::string_view name) const noexcept -> std::optional<std::size_t>;
    auto NextStateIndex(std::size_t state_index) const noexcept -> std::optional<std::size_t> { return m_NextIndex[state_index]; }
    auto FindTransitionBlend(std::size_t from_index, std::size_t to_index) const noexcept -> std::optional<double>;
    auto State(std::string_view name) const -> const MotionState&;
    void Load(const ResourceLoadContext&) final { SetLoadState(ResourceLoadState::Loaded); }
    void Unload() final { SetLoadState(ResourceLoadState::Unloaded); }
    auto GetCookedExtensions() noexcept -> CookedExtensionStore& { return m_CookedExtensions; }
    auto GetCookedExtensions() const noexcept -> const CookedExtensionStore& { return m_CookedExtensions; }

private:
    static constexpr auto TransitionKey(std::size_t from, std::size_t to) noexcept -> std::uint64_t {
        return (static_cast<std::uint64_t>(from) << 32) | static_cast<std::uint64_t>(to);
    }

    std::pmr::vector<MotionState>                       m_States;
    std::pmr::vector<MotionTransition>                  m_Transitions;
    std::pmr::string                                    m_Initial;
    std::size_t                                         m_InitialIndex = 0;
    std::pmr::unordered_map<std::string_view, std::size_t> m_StateIndex;
    std::pmr::vector<std::optional<std::size_t>>        m_NextIndex;
    std::pmr::unordered_map<std::uint64_t, double>      m_StateTransitions;
    std::pmr::unordered_map<std::size_t, double>        m_AnyTransitions;
    CookedExtensionStore                                m_CookedExtensions;
};
enum class MotionEventPhase { Point,
                              Begin,
                              End,
                              Cancel };
struct MotionEventOccurrence {
    std::pmr::string state, name;
    MotionEventPhase phase    = MotionEventPhase::Point;
    std::uint64_t    playback = 0, cycle = 0;
    std::uint32_t    marker = 0;
};
struct MotionStep {
    double                                  elapsed     = 0;
    math::mat4f                             root_motion = math::mat4f::identity();
    std::pmr::vector<MotionEventOccurrence> events;
};
// Pure seeking for previews/ghosts; no cursor, events or World mutation.
auto SampleMotionPose(const MotionState& state, double time, const JointLayout& layout) -> Pose;
auto SampleMotionRoot(const MotionState& state, double time, const JointLayout& layout) -> math::mat4f;
// Host-clocked per-actor producer. Advance stops at the next marker or state
// boundary so gameplay can resolve before advancing further. Sample is read-only.
class MotionPlayer {
public:
    MotionPlayer(std::shared_ptr<const MotionDefinition> definition, std::shared_ptr<const JointLayout> layout);
    bool Request(std::string_view state, bool restart = false);
    // A host rig/locomotion layer can hand its evaluated pose into a transition.
    bool RequestFromPose(std::string_view state, std::span<const LocalPose> pose, bool restart = false);
    void Reset();
    auto Advance(double maximum_seconds) -> MotionStep;
    auto TimeToBoundary() const -> double;
    auto Sample() const -> Pose;
    auto State() const noexcept -> const MotionState& { return m_Definition->States()[m_StateIndex]; }
    auto Time() const noexcept -> double { return m_Time; }
    auto Layout() const noexcept -> const JointLayout& { return *m_Layout; }
    bool Finished() const noexcept { return !State().looping && m_Time >= State().clip->GetDuration(); }
    bool playing = true;

private:
    void                                         Enter(std::size_t state_index, double blend);
    auto                                         SampleStatePose(std::size_t state_index, double time) const -> Pose;
    void                                         Emit(MotionStep& result, const MotionEvent& event, MotionEventPhase phase) const;
    std::shared_ptr<const MotionDefinition>      m_Definition;
    std::shared_ptr<const JointLayout>           m_Layout;
    std::pmr::vector<std::optional<std::size_t>> m_RootJointIndex;
    std::size_t                                  m_StateIndex = 0;
    double                                       m_Time = 0, m_BlendTime = 0, m_BlendDuration = 0;
    std::optional<std::size_t>                   m_FromStateIndex;
    double                                       m_FromTime = 0;
    Pose                                         m_From;
    std::pmr::vector<MotionEventOccurrence>      m_Pending;
    std::uint64_t                                m_Playback = 0, m_Cycle = 0;
    bool                                         m_Entry = true;
};
}  // namespace hitagi::asset

namespace hitagi::asset {
MotionDefinition::MotionDefinition(std::pmr::vector<MotionState>      states,
                                   std::pmr::vector<MotionTransition> transitions, std::string_view initial, std::string_view name)
    : Resource(Type::MotionDefinition, name), m_States(std::move(states)), m_Transitions(std::move(transitions)), m_Initial(initial) {
    if (m_States.empty() || m_States.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::invalid_argument("Motion definition has invalid state count");
    m_StateIndex.reserve(m_States.size());
    for (std::size_t i = 0; i < m_States.size(); ++i) {
        auto& state = m_States[i];
        if (state.name.empty() || !m_StateIndex.emplace(state.name, i).second || !state.clip || state.clip->GetDuration() <= 0 ||
            !std::isfinite(state.blend) || state.blend < 0 || (state.looping && !state.next.empty()))
            throw std::invalid_argument("Invalid motion state");
        for (const auto& e : state.events)
            if (e.name.empty() || !std::isfinite(e.time) || !std::isfinite(e.duration) ||
                e.time < 0 || e.duration < 0 || e.time + e.duration > state.clip->GetDuration())
                throw std::invalid_argument("Invalid motion event");
        std::ranges::stable_sort(state.events, {}, &MotionEvent::time);
    }
    const auto initial_index = FindStateIndex(initial);
    if (!initial_index) throw std::invalid_argument(std::format("Unknown motion state: {}", initial));
    m_InitialIndex = *initial_index;

    m_NextIndex.resize(m_States.size());
    for (std::size_t i = 0; i < m_States.size(); ++i) {
        if (m_States[i].next.empty()) continue;
        const auto next_index = FindStateIndex(m_States[i].next);
        if (!next_index) throw std::invalid_argument(std::format("Unknown motion state: {}", m_States[i].next));
        m_NextIndex[i] = *next_index;
    }

    for (const auto& edge : m_Transitions) {
        const auto to_index = FindStateIndex(edge.to);
        if (!to_index) throw std::invalid_argument("Unknown motion state: " + std::string(edge.to));
        if (!std::isfinite(edge.blend) || edge.blend < 0)
            throw std::invalid_argument("Invalid motion transition");
        if (edge.from.empty()) {
            if (!m_AnyTransitions.emplace(*to_index, edge.blend).second)
                throw std::invalid_argument("Invalid motion transition");
        } else {
            const auto from_index = FindStateIndex(edge.from);
            if (!from_index) throw std::invalid_argument("Unknown motion state: " + std::string(edge.from));
            if (!m_StateTransitions.emplace(TransitionKey(*from_index, *to_index), edge.blend).second)
                throw std::invalid_argument("Invalid motion transition");
        }
    }
}
auto MotionDefinition::FindStateIndex(std::string_view name) const noexcept -> std::optional<std::size_t> {
    if (const auto it = m_StateIndex.find(name); it != m_StateIndex.end()) return it->second;
    return std::nullopt;
}
auto MotionDefinition::FindTransitionBlend(std::size_t from_index, std::size_t to_index) const noexcept -> std::optional<double> {
    if (const auto it = m_StateTransitions.find(TransitionKey(from_index, to_index)); it != m_StateTransitions.end())
        return it->second;
    if (const auto it = m_AnyTransitions.find(to_index); it != m_AnyTransitions.end())
        return it->second;
    return std::nullopt;
}
auto MotionDefinition::State(std::string_view name) const -> const MotionState& {
    if (const auto index = FindStateIndex(name)) return m_States[*index];
    throw std::invalid_argument(std::format("Unknown motion state: {}", name));
}
auto MotionRootIndex(const MotionState& state, const JointLayout& layout) -> std::size_t {
    const auto joints = layout.GetJoints();
    for (std::size_t i = 0; i < joints.size(); ++i)
        if (state.root_target == joints[i].target) {
            if (joints[i].parent != -1) throw std::invalid_argument("Motion root must be a layout root");
            return i;
        }
    throw std::invalid_argument("Motion root is absent from joint layout");
}
auto SampleMotionPose(const MotionState& state, double time, const JointLayout& layout) -> Pose {
    auto pose = SamplePose(*state.clip, ResolveAnimationTime(time, state.clip->GetDuration(), state.looping), layout, layout.RestPose());
    if (state.root_target) {
        const auto root_index = MotionRootIndex(state, layout);
        pose[root_index]      = layout.GetJoints()[root_index].rest;
    }
    return pose;
}
auto SampleMotionRoot(const MotionState& state, double time, const JointLayout& layout) -> math::mat4f {
    if (!std::isfinite(time) || time < 0) throw std::invalid_argument("Invalid motion sample time");
    if (!state.root_target) return math::mat4f::identity();
    const auto root_index = MotionRootIndex(state, layout);
    return ExtractRootMotion(*state.clip, *state.root_target, layout.GetJoints()[root_index].rest, 0, time, state.looping);
}
MotionPlayer::MotionPlayer(std::shared_ptr<const MotionDefinition> definition, std::shared_ptr<const JointLayout> layout)
    : m_Definition(std::move(definition)), m_Layout(std::move(layout)) {
    if (!m_Definition || !m_Layout) throw std::invalid_argument("Motion player requires definition and layout");
    const auto                                joints = m_Layout->GetJoints();
    std::pmr::unordered_map<std::uint32_t, std::size_t> target_indices;
    target_indices.reserve(joints.size());
    for (std::size_t i = 0; i < joints.size(); ++i) target_indices.emplace(joints[i].target, i);

    const auto states = m_Definition->States();
    m_RootJointIndex.resize(states.size());
    for (std::size_t i = 0; i < states.size(); ++i) {
        const auto& state = states[i];
        for (const auto& track : state.clip->GetTracks())
            if (!target_indices.contains(track.target))
                throw std::invalid_argument("Motion clip is incompatible with joint layout");
        if (state.root_target) {
            const auto found = target_indices.find(*state.root_target);
            if (found == target_indices.end()) throw std::invalid_argument("Motion root is absent from joint layout");
            if (joints[found->second].parent != -1) throw std::invalid_argument("Motion root must be a layout root");
            m_RootJointIndex[i] = found->second;
            SampleRootTransform(*state.clip, *state.root_target, joints[found->second].rest, state.clip->GetDuration(), false);
            if (const auto* track = state.clip->FindTrack(*state.root_target))
                for (const auto& key : track->scales.keys)
                    if (key.value != math::vec3f(1.f))
                        throw std::invalid_argument("Motion root cannot animate scale");
        }
    }
    Reset();
}
void MotionPlayer::Reset() {
    m_StateIndex = m_Definition->InitialIndex();
    m_Time = m_BlendTime = m_BlendDuration = 0;
    m_From.clear();
    m_Pending.clear();
    m_Cycle = 0;
    ++m_Playback;
    m_Entry = true;
    playing = true;
    m_FromStateIndex.reset();
    m_FromTime = 0;
}
void MotionPlayer::Enter(std::size_t state_index, double blend) {
    auto        from  = Sample();
    const auto& state = State();
    // Normal crossfades keep the outgoing clip moving. An interrupted fade
    // captures its current composite pose, so a second transition cannot pop.
    m_FromStateIndex = m_BlendTime < m_BlendDuration ? std::nullopt : std::optional<std::size_t>(m_StateIndex);
    m_FromTime       = m_Time;
    for (const auto& event : state.events)
        if (event.duration > 0 && event.time <= m_Time && m_Time < event.time + event.duration && !m_Entry)
            m_Pending.push_back({state.name, event.name, MotionEventPhase::Cancel, m_Playback, m_Cycle,
                                 static_cast<std::uint32_t>(&event - state.events.data())});
    m_StateIndex = state_index;
    m_Time = m_BlendTime = 0;
    m_BlendDuration      = blend;
    m_From               = std::move(from);
    m_Cycle              = 0;
    ++m_Playback;
    m_Entry = true;
}
bool MotionPlayer::Request(std::string_view state, bool restart) {
    const auto to_index = m_Definition->FindStateIndex(state);
    if (!to_index) return false;
    if (!restart && m_StateIndex == *to_index) return true;
    const auto blend = m_Definition->FindTransitionBlend(m_StateIndex, *to_index);
    if (!blend) return false;
    Enter(*to_index, *blend);
    return true;
}
bool MotionPlayer::RequestFromPose(std::string_view state, std::span<const LocalPose> pose, bool restart) {
    ValidatePose(pose, m_Layout->GetJoints().size());
    if (!restart && State().name == state) return true;
    if (!Request(state, restart)) return false;
    m_From.assign(pose.begin(), pose.end());
    m_FromStateIndex.reset();
    return true;
}
auto MotionPlayer::SampleStatePose(std::size_t state_index, double time) const -> Pose {
    const auto& state = m_Definition->States()[state_index];
    auto        pose  = SamplePose(*state.clip, ResolveAnimationTime(time, state.clip->GetDuration(), state.looping), *m_Layout, m_Layout->RestPose());
    if (const auto root_index = m_RootJointIndex[state_index])
        pose[*root_index] = m_Layout->GetJoints()[*root_index].rest;
    return pose;
}
auto MotionPlayer::Sample() const -> Pose {
    auto pose = SampleStatePose(m_StateIndex, m_Time);
    if (m_BlendDuration > 0 && m_BlendTime < m_BlendDuration) {
        const float t    = static_cast<float>(m_BlendTime / m_BlendDuration);
        const auto  from = m_FromStateIndex ? SampleStatePose(*m_FromStateIndex, m_FromTime) : m_From;
        pose             = BlendPoses(from, pose, t * t * (3 - 2 * t));
    }
    return pose;
}
void MotionPlayer::Emit(MotionStep& result, const MotionEvent& event, MotionEventPhase phase) const {
    const auto& state = State();
    result.events.push_back({state.name, event.name, phase, m_Playback, m_Cycle,
                             static_cast<std::uint32_t>(&event - state.events.data())});
}
auto MotionPlayer::Advance(double maximum_seconds) -> MotionStep {
    if (!std::isfinite(maximum_seconds) || maximum_seconds < 0) throw std::invalid_argument("Invalid motion timestep");
    MotionStep result;
    if (!playing) {
        result.elapsed = maximum_seconds;
        return result;
    }
    result.events.swap(m_Pending);
    for (;;) {
        const auto& state = State();
        if (m_Entry) {
            for (const auto& event : state.events)
                if (event.time == 0)
                    Emit(result, event, event.duration == 0 ? MotionEventPhase::Point : MotionEventPhase::Begin);
            m_Entry = false;
            if (!result.events.empty()) return result;
        }
        const double duration = state.clip->GetDuration();
        if (m_Time >= duration) {
            if (const auto next = m_Definition->NextStateIndex(m_StateIndex)) {
                Enter(*next, state.blend);
                continue;
            }
            if (state.looping) {
                m_Time = 0;
                ++m_Cycle;
                m_Entry = true;
                continue;
            }
            result.elapsed = maximum_seconds;
            m_BlendTime += maximum_seconds;
            m_FromTime += maximum_seconds;
            return result;
        }
        double end = std::min(m_Time + maximum_seconds, duration);
        for (const auto& event : state.events) {
            if (event.time > m_Time) end = std::min(end, event.time);
            if (event.duration > 0 && event.time + event.duration > m_Time) end = std::min(end, event.time + event.duration);
        }
        result.elapsed = end - m_Time;
        if (const auto root_index = m_RootJointIndex[m_StateIndex])
            result.root_motion = ExtractRootMotion(*state.clip, *state.root_target, m_Layout->GetJoints()[*root_index].rest, m_Time, end, false);
        for (const auto& event : state.events) {
            if (event.time > m_Time && event.time <= end) Emit(result, event, event.duration == 0 ? MotionEventPhase::Point : MotionEventPhase::Begin);
            if (event.duration > 0 && event.time + event.duration > m_Time && event.time + event.duration <= end) Emit(result, event, MotionEventPhase::End);
        }
        m_Time = end;
        m_BlendTime += result.elapsed;
        m_FromTime += result.elapsed;
        return result;
    }
}
auto MotionPlayer::TimeToBoundary() const -> double {
    if (!playing) return std::numeric_limits<double>::infinity();
    if (m_Entry || !m_Pending.empty()) return 0;
    const auto&  state    = State();
    const double duration = state.clip->GetDuration();
    if (m_Time >= duration)
        return state.looping || m_Definition->NextStateIndex(m_StateIndex) ? 0 : std::numeric_limits<double>::infinity();
    double boundary = duration;
    for (const auto& event : state.events) {
        if (event.time > m_Time) boundary = std::min(boundary, event.time);
        if (event.duration > 0 && event.time + event.duration > m_Time)
            boundary = std::min(boundary, event.time + event.duration);
    }
    return boundary - m_Time;
}
}  // namespace hitagi::asset
