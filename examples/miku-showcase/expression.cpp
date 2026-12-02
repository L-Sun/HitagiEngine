export module miku_showcase:expression;
import std;
import asset;
import ecs;
import math;

export namespace hitagi::examples::miku {

enum struct EmotionPreset : std::uint8_t {
    Neutral = 0,
    Happy,
    Surprised,
    Shy,
    Sad,
    Angry,
    Wink,
    Starry,
};

enum struct Viseme : std::uint8_t {
    Silent = 0,
    A,
    I,
    U,
    E,
    O,
};

auto EmotionName(EmotionPreset emotion) noexcept -> std::string_view;
auto VisemeName(Viseme viseme) noexcept -> std::string_view;
auto VisemeMorphName(Viseme viseme) noexcept -> std::string_view;

struct SyllableCue {
    double start  = 0.0;
    double end    = 0.0;
    Viseme viseme = Viseme::Silent;
    float  peak   = 0.85f;
};

struct ScriptBeat {
    double                  start = 0.0;
    double                  end   = 0.0;
    EmotionPreset           emotion = EmotionPreset::Neutral;
    std::string             subtitle;
    std::vector<SyllableCue> syllables;
    math::vec2f             head_hint{};  // Subtle yaw/pitch target (radians).
};

auto DefaultOfflineScript() -> std::vector<ScriptBeat>;
auto ScriptDuration(std::span<const ScriptBeat> script) noexcept -> double;

// Pure deterministic facial expression, auto-blink, offline lip-sync and gentle
// head/eye look-at controller. Has no GPU or window dependencies.
class FacialController final {
public:
    explicit FacialController(std::vector<ScriptBeat> script = DefaultOfflineScript());

    void SetEmotion(EmotionPreset emotion) noexcept;
    auto Emotion() const noexcept -> EmotionPreset { return m_Emotion; }

    void SetScriptPlaying(bool playing) noexcept { m_ScriptPlaying = playing; }
    bool ScriptPlaying() const noexcept { return m_ScriptPlaying; }
    void SeekScript(double seconds) noexcept;
    auto ScriptTime() const noexcept -> double { return m_ScriptTime; }
    auto ScriptTotalDuration() const noexcept -> double { return m_ScriptDuration; }
    auto CurrentSubtitle() const noexcept -> std::string_view { return m_Subtitle; }
    auto CurrentSubtitleZh() const noexcept -> std::string_view { return m_SubtitleZh; }
    auto CurrentViseme() const noexcept -> Viseme { return m_ActiveViseme; }

    void SetAutoBlink(bool enabled) noexcept { m_AutoBlink = enabled; }
    bool AutoBlink() const noexcept { return m_AutoBlink; }
    void TriggerBlink() noexcept;

    void SetManualViseme(Viseme viseme, float strength = 0.85f) noexcept;
    void SetManualOverride(std::string_view morph_name, float weight);
    void ClearManualOverrides() noexcept;
    auto ManualOverride(std::string_view morph_name) const noexcept -> std::optional<float>;

    void SetLookTarget(math::vec2f normalized_xy) noexcept { m_LookTarget = normalized_xy; }
    void SetLookEnabled(bool enabled) noexcept { m_LookEnabled = enabled; }
    bool LookEnabled() const noexcept { return m_LookEnabled; }

    // Real-time LLM + miku-tts phoneme-synchronized speech playback queue.
    void EnqueueLiveSpeech(EmotionPreset emotion, std::string subtitle, std::vector<SyllableCue> cues,
                           double duration_sec, std::string subtitle_zh = {});
    void SetLiveSubtitle(EmotionPreset emotion, std::string subtitle, std::string subtitle_zh = {});
    void ClearLiveSpeech() noexcept;
    bool IsLiveSpeaking() const noexcept { return !m_LiveQueue.empty(); }

    void Reset() noexcept;
    void Update(double dt);

    auto Weights() const noexcept -> const std::pmr::unordered_map<std::pmr::string, float>& { return m_CurrentWeights; }
    auto Weight(std::string_view morph_name) const noexcept -> float;
    auto BlinkWeight() const noexcept -> float { return m_BlinkWeight; }
    auto HeadYawPitch() const noexcept -> math::vec2f { return m_LookCurrent; }

    // Applies resolved morph weights to every SkinnedMesh whose Mesh owns matching targets.
    void ApplyToScene(asset::Scene& scene) const;

    // Applies gentle additive head/neck/eye look-at rotation on top of sampled animation poses.
    void ApplyLookAtToJoints(ecs::Entity neck, ecs::Entity neck_w, ecs::Entity head,
                             ecs::Entity left_eye, ecs::Entity right_eye,
                             ecs::Entity left_eye_back = {}, ecs::Entity right_eye_back = {}) const;

private:
    struct TargetWeight {
        std::string_view name;
        float            weight;
    };
    static auto PresetTargets(EmotionPreset emotion) -> std::span<const TargetWeight>;
    void        AdvanceBlink(double dt, bool suppressed) noexcept;

    std::vector<ScriptBeat>                       m_Script;
    double                                        m_ScriptDuration = 0.0;
    double                                        m_ScriptTime     = 0.0;
    bool                                          m_ScriptPlaying  = true;
    EmotionPreset                                 m_Emotion        = EmotionPreset::Neutral;
    std::string                                   m_Subtitle;
    std::string                                   m_SubtitleZh;
    Viseme                                        m_ActiveViseme   = Viseme::Silent;
    Viseme                                        m_ManualViseme   = Viseme::Silent;
    float                                         m_ManualVisemeStrength = 0.0f;

    bool   m_AutoBlink    = true;
    double m_BlinkTimer   = 1.8;
    double m_BlinkPhase   = -1.0;  // < 0 means idle/open; [0, kBlinkDuration] means blinking.
    float  m_BlinkWeight  = 0.0f;
    unsigned m_BlinkCount = 0;

    bool        m_LookEnabled  = true;
    math::vec2f m_LookTarget{};
    math::vec2f m_LookCurrent{};
    math::vec2f m_LookVelocity{};
    math::vec2f m_ScriptHeadHint{};

    std::pmr::unordered_map<std::pmr::string, float> m_CurrentWeights;
    std::pmr::unordered_map<std::pmr::string, float> m_ManualOverrides;

    struct LiveSpeechSegment {
        EmotionPreset            emotion = EmotionPreset::Happy;
        std::string              subtitle;
        std::string              subtitle_zh;
        std::vector<SyllableCue> cues;
        double                   duration  = 0.0;
        math::vec2f              head_hint{};
    };
    std::deque<LiveSpeechSegment> m_LiveQueue;
    double                        m_LiveElapsed        = 0.0;
    double                        m_LiveEmotionHoldSec = -1.0;  // >= 0 counts down to Neutral after live speech ends.
    bool                          m_LiveEmotionActive  = false;
    unsigned                      m_LiveCounter        = 0;
};

}  // namespace hitagi::examples::miku

namespace hitagi::examples::miku {

auto EmotionName(EmotionPreset emotion) noexcept -> std::string_view {
    switch (emotion) {
        case EmotionPreset::Neutral:   return "Neutral";
        case EmotionPreset::Happy:     return "Happy";
        case EmotionPreset::Surprised: return "Surprised";
        case EmotionPreset::Shy:       return "Shy";
        case EmotionPreset::Sad:       return "Sad";
        case EmotionPreset::Angry:     return "Angry";
        case EmotionPreset::Wink:      return "Wink";
        case EmotionPreset::Starry:    return "Starry";
    }
    return "Neutral";
}

auto VisemeName(Viseme viseme) noexcept -> std::string_view {
    switch (viseme) {
        case Viseme::Silent: return "Silent";
        case Viseme::A:      return "A";
        case Viseme::I:      return "I";
        case Viseme::U:      return "U";
        case Viseme::E:      return "E";
        case Viseme::O:      return "O";
    }
    return "Silent";
}

auto VisemeMorphName(Viseme viseme) noexcept -> std::string_view {
    switch (viseme) {
        case Viseme::A: return "mouth_a";
        case Viseme::I: return "mouth_i";
        case Viseme::U: return "mouth_u";
        case Viseme::E: return "mouth_e";
        case Viseme::O: return "mouth_o";
        case Viseme::Silent:
        default:        return {};
    }
}

auto DefaultOfflineScript() -> std::vector<ScriptBeat> {
    const auto build_syllables = [](double base, std::initializer_list<std::tuple<double, double, Viseme, float>> items) {
        std::vector<SyllableCue> out;
        out.reserve(items.size());
        for (const auto& [s, e, v, p] : items)
            out.push_back({.start = base + s, .end = base + e, .viseme = v, .peak = p});
        return out;
    };

    return {
        {
            .start     = 0.0,
            .end       = 1.4,
            .emotion   = EmotionPreset::Neutral,
            .subtitle  = "（待机呼吸与自然眨眼）",
            .syllables = {},
            .head_hint = {0.0f, 0.0f},
        },
        {
            .start    = 1.4,
            .end      = 4.6,
            .emotion  = EmotionPreset::Happy,
            .subtitle = "こんにちは！ミクだよ、よろしくね！",
            .syllables = build_syllables(1.4, {
                {0.10, 0.34, Viseme::O, 0.85f},
                {0.34, 0.56, Viseme::I, 0.72f},
                {0.56, 0.82, Viseme::A, 0.92f},
                {0.96, 1.18, Viseme::I, 0.78f},
                {1.18, 1.42, Viseme::U, 0.80f},
                {1.42, 1.68, Viseme::A, 0.90f},
                {1.68, 1.94, Viseme::O, 0.86f},
                {2.10, 2.34, Viseme::O, 0.80f},
                {2.34, 2.58, Viseme::I, 0.74f},
                {2.58, 2.82, Viseme::U, 0.78f},
                {2.82, 3.06, Viseme::E, 0.85f},
            }),
            .head_hint = {0.07f, 0.03f},
        },
        {
            .start    = 4.6,
            .end      = 7.3,
            .emotion  = EmotionPreset::Surprised,
            .subtitle = "えっ、ほんとに！？すごいね！",
            .syllables = build_syllables(4.6, {
                {0.12, 0.44, Viseme::E, 0.95f},
                {0.62, 0.86, Viseme::O, 0.88f},
                {0.86, 1.10, Viseme::O, 0.82f},
                {1.10, 1.36, Viseme::I, 0.76f},
                {1.56, 1.80, Viseme::U, 0.82f},
                {1.80, 2.08, Viseme::O, 0.90f},
                {2.08, 2.32, Viseme::I, 0.72f},
                {2.32, 2.56, Viseme::E, 0.84f},
            }),
            .head_hint = {-0.08f, 0.05f},
        },
        {
            .start    = 7.3,
            .end      = 10.2,
            .emotion  = EmotionPreset::Shy,
            .subtitle = "ちょっと照れちゃうな……",
            .syllables = build_syllables(7.3, {
                {0.16, 0.44, Viseme::O, 0.72f},
                {0.44, 0.72, Viseme::O, 0.65f},
                {0.84, 1.12, Viseme::E, 0.74f},
                {1.12, 1.40, Viseme::E, 0.68f},
                {1.40, 1.72, Viseme::A, 0.78f},
                {1.72, 2.02, Viseme::U, 0.70f},
                {2.02, 2.38, Viseme::A, 0.76f},
            }),
            .head_hint = {0.10f, -0.04f},
        },
        {
            .start    = 10.2,
            .end      = 13.0,
            .emotion  = EmotionPreset::Starry,
            .subtitle = "また一緒にたくさん話そうね！",
            .syllables = build_syllables(10.2, {
                {0.10, 0.34, Viseme::A, 0.88f},
                {0.34, 0.58, Viseme::A, 0.84f},
                {0.58, 0.80, Viseme::I, 0.74f},
                {0.80, 1.06, Viseme::O, 0.86f},
                {1.06, 1.28, Viseme::I, 0.72f},
                {1.42, 1.68, Viseme::A, 0.90f},
                {1.68, 1.92, Viseme::U, 0.78f},
                {1.92, 2.18, Viseme::A, 0.88f},
                {2.18, 2.44, Viseme::O, 0.86f},
                {2.44, 2.70, Viseme::E, 0.84f},
            }),
            .head_hint = {-0.05f, 0.04f},
        },
    };
}

auto ScriptDuration(std::span<const ScriptBeat> script) noexcept -> double {
    double max_end = 0.0;
    for (const auto& beat : script) max_end = std::max(max_end, beat.end);
    return max_end;
}

auto FacialController::PresetTargets(EmotionPreset emotion) -> std::span<const TargetWeight> {
    static constexpr std::array<TargetWeight, 0> kNeutral{};
    static constexpr std::array<TargetWeight, 4> kHappy{{
        {"smile_eyes", 1.0f},
        {"mouth_smile", 0.85f},
        {"brow_happy", 0.75f},
        {"blush", 0.35f},
    }};
    static constexpr std::array<TargetWeight, 4> kSurprised{{
        {"surprised_eyes", 1.0f},
        {"brow_up", 0.85f},
        {"mouth_o", 0.55f},
        {"pupil_small", 0.25f},
    }};
    static constexpr std::array<TargetWeight, 4> kShy{{
        {"relaxed_eyes", 0.65f},
        {"blush", 1.0f},
        {"brow_sad", 0.45f},
        {"mouth_cat", 0.55f},
    }};
    static constexpr std::array<TargetWeight, 5> kSad{{
        {"relaxed_eyes", 0.90f},
        {"stare_eyes", 0.35f},
        {"brow_sad", 0.90f},
        {"mouth_frown", 0.55f},
        {"tears", 1.0f},
    }};
    static constexpr std::array<TargetWeight, 3> kAngry{{
        {"serious_eyes", 0.95f},
        {"brow_angry", 1.0f},
        {"mouth_frown", 0.80f},
    }};
    static constexpr std::array<TargetWeight, 4> kWink{{
        {"wink_left", 1.0f},
        {"mouth_smile", 0.90f},
        {"brow_happy", 0.65f},
        {"blush", 0.45f},
    }};
    static constexpr std::array<TargetWeight, 4> kStarry{{
        {"star_eyes", 1.0f},
        {"mouth_smile", 0.80f},
        {"brow_happy", 0.70f},
        {"blush", 0.45f},
    }};
    switch (emotion) {
        case EmotionPreset::Neutral:   return kNeutral;
        case EmotionPreset::Happy:     return kHappy;
        case EmotionPreset::Surprised: return kSurprised;
        case EmotionPreset::Shy:       return kShy;
        case EmotionPreset::Sad:       return kSad;
        case EmotionPreset::Angry:     return kAngry;
        case EmotionPreset::Wink:      return kWink;
        case EmotionPreset::Starry:    return kStarry;
    }
    return kNeutral;
}

FacialController::FacialController(std::vector<ScriptBeat> script)
    : m_Script(std::move(script)), m_ScriptDuration(ScriptDuration(m_Script)) {}

void FacialController::SetEmotion(EmotionPreset emotion) noexcept {
    m_Emotion            = emotion;
    m_LiveEmotionActive  = false;
    m_LiveEmotionHoldSec = -1.0;
}

void FacialController::SeekScript(double seconds) noexcept {
    if (m_ScriptDuration <= 0.0) {
        m_ScriptTime = 0.0;
        return;
    }
    m_ScriptTime = std::clamp(seconds, 0.0, m_ScriptDuration);
}

void FacialController::TriggerBlink() noexcept {
    m_BlinkPhase = 0.0;
    m_BlinkTimer = 2.6;
}

void FacialController::SetManualViseme(Viseme viseme, float strength) noexcept {
    m_ManualViseme         = viseme;
    m_ManualVisemeStrength = std::clamp(strength, 0.0f, 1.0f);
}

void FacialController::SetManualOverride(std::string_view morph_name, float weight) {
    m_ManualOverrides[std::pmr::string(morph_name)] = std::clamp(weight, 0.0f, 1.0f);
}

void FacialController::ClearManualOverrides() noexcept {
    m_ManualOverrides.clear();
    m_ManualViseme         = Viseme::Silent;
    m_ManualVisemeStrength = 0.0f;
}

auto FacialController::ManualOverride(std::string_view morph_name) const noexcept -> std::optional<float> {
    const auto it = m_ManualOverrides.find(std::pmr::string(morph_name));
    if (it == m_ManualOverrides.end()) return std::nullopt;
    return it->second;
}

void FacialController::EnqueueLiveSpeech(EmotionPreset emotion, std::string subtitle, std::vector<SyllableCue> cues,
                                         double duration_sec, std::string subtitle_zh) {
    m_ScriptPlaying      = false;
    m_LiveEmotionActive  = true;
    m_LiveEmotionHoldSec = -1.0;
    static constexpr std::array<math::vec2f, 4> kHints{{{0.06f, 0.03f}, {-0.07f, 0.04f}, {0.08f, -0.02f}, {-0.05f, 0.03f}}};
    const auto hint = kHints[(m_LiveCounter++) % kHints.size()];
    double dur = duration_sec;
    for (const auto& c : cues) dur = std::max(dur, c.end);
    m_LiveQueue.push_back({
        .emotion     = emotion,
        .subtitle    = std::move(subtitle),
        .subtitle_zh = std::move(subtitle_zh),
        .cues        = std::move(cues),
        .duration    = std::max(0.15, dur),
        .head_hint   = hint,
    });
}

void FacialController::SetLiveSubtitle(EmotionPreset emotion, std::string subtitle, std::string subtitle_zh) {
    m_ScriptPlaying      = false;
    m_Emotion            = emotion;
    m_LiveEmotionHoldSec = -1.0;
    m_Subtitle           = std::move(subtitle);
    m_SubtitleZh         = std::move(subtitle_zh);
}

void FacialController::ClearLiveSpeech() noexcept {
    m_LiveQueue.clear();
    m_LiveElapsed        = 0.0;
    m_LiveEmotionHoldSec = -1.0;
    if (m_LiveEmotionActive) {
        m_Emotion           = EmotionPreset::Neutral;
        m_LiveEmotionActive = false;
    }
}

void FacialController::Reset() noexcept {
    m_ScriptTime           = 0.0;
    m_Emotion              = EmotionPreset::Neutral;
    m_Subtitle.clear();
    m_SubtitleZh.clear();
    m_ActiveViseme         = Viseme::Silent;
    m_ManualViseme         = Viseme::Silent;
    m_ManualVisemeStrength = 0.0f;
    m_BlinkTimer           = 1.8;
    m_BlinkPhase           = -1.0;
    m_BlinkWeight          = 0.0f;
    m_BlinkCount           = 0;
    m_LookCurrent          = {};
    m_LookVelocity         = {};
    m_ScriptHeadHint       = {};
    m_CurrentWeights.clear();
    m_ManualOverrides.clear();
    m_LiveQueue.clear();
    m_LiveElapsed          = 0.0;
    m_LiveEmotionHoldSec   = -1.0;
    m_LiveEmotionActive    = false;
}

void FacialController::AdvanceBlink(double dt, bool suppressed) noexcept {
    constexpr double kCloseDur = 0.065;
    constexpr double kHoldDur  = 0.035;
    constexpr double kOpenDur  = 0.095;
    constexpr double kTotalDur = kCloseDur + kHoldDur + kOpenDur;

    if (suppressed) {
        m_BlinkPhase  = -1.0;
        m_BlinkWeight = std::max(0.0f, m_BlinkWeight - static_cast<float>(dt * 12.0));
        return;
    }

    if (m_BlinkPhase >= 0.0) {
        m_BlinkPhase += dt;
        if (m_BlinkPhase < kCloseDur) {
            m_BlinkWeight = static_cast<float>(m_BlinkPhase / kCloseDur);
        } else if (m_BlinkPhase < kCloseDur + kHoldDur) {
            m_BlinkWeight = 1.0f;
        } else if (m_BlinkPhase < kTotalDur) {
            m_BlinkWeight = 1.0f - static_cast<float>((m_BlinkPhase - kCloseDur - kHoldDur) / kOpenDur);
        } else {
            m_BlinkPhase  = -1.0;
            m_BlinkWeight = 0.0f;
        }
        return;
    }

    m_BlinkWeight = 0.0f;
    if (!m_AutoBlink) return;
    m_BlinkTimer -= dt;
    if (m_BlinkTimer <= 0.0) {
        m_BlinkPhase = 0.0;
        ++m_BlinkCount;
        // Deterministic varied blink interval (2.4s .. 4.1s) for reproducible E2E playback.
        static constexpr std::array<double, 5> kIntervals{2.9, 3.6, 2.4, 4.1, 3.1};
        m_BlinkTimer = kIntervals[m_BlinkCount % kIntervals.size()];
    }
}

void FacialController::Update(double dt) {
    dt = std::clamp(dt, 0.0, 0.1);

    // 1. Evaluate live LLM+TTS speech queue first, else offline script if playing.
    std::array<float, 6> viseme_targets{};
    m_ActiveViseme   = Viseme::Silent;
    m_ScriptHeadHint = {};
    if (!m_LiveQueue.empty()) {
        m_LiveElapsed += dt;
        while (!m_LiveQueue.empty() && m_LiveElapsed >= m_LiveQueue.front().duration) {
            m_LiveElapsed -= m_LiveQueue.front().duration;
            m_LiveQueue.pop_front();
        }
        if (!m_LiveQueue.empty()) {
            const auto& seg      = m_LiveQueue.front();
            m_Emotion            = seg.emotion;
            m_LiveEmotionActive  = true;
            m_LiveEmotionHoldSec = -1.0;
            if (!seg.subtitle.empty()) m_Subtitle = seg.subtitle;
            m_SubtitleZh = seg.subtitle_zh;
            const float nod  = static_cast<float>(std::sin(m_LiveElapsed * 3.8)) * 0.025f;
            m_ScriptHeadHint = {seg.head_hint.x, seg.head_hint.y + nod};
            for (const auto& cue : seg.cues) {
                if (m_LiveElapsed >= cue.start && m_LiveElapsed <= cue.end && cue.end > cue.start) {
                    const double u   = (m_LiveElapsed - cue.start) / (cue.end - cue.start);
                    const float  env = static_cast<float>(std::sin(u * std::numbers::pi)) * cue.peak;
                    const auto   idx = static_cast<std::size_t>(cue.viseme);
                    if (env > viseme_targets[idx]) {
                        viseme_targets[idx] = env;
                        m_ActiveViseme      = cue.viseme;
                    }
                }
            }
        } else {
            m_LiveElapsed = 0.0;
            // After live speech finishes, hold the expression briefly for a natural linger before relaxing to Neutral.
            constexpr double kLiveEmotionLingerSec = 1.0;
            if (m_LiveEmotionActive) {
                m_LiveEmotionHoldSec = kLiveEmotionLingerSec;
            }
        }
    } else if (m_LiveEmotionActive && m_LiveEmotionHoldSec >= 0.0) {
        m_LiveEmotionHoldSec -= dt;
        if (m_LiveEmotionHoldSec <= 0.0) {
            m_Emotion            = EmotionPreset::Neutral;
            m_LiveEmotionActive  = false;
            m_LiveEmotionHoldSec = -1.0;
        }
    } else if (m_ScriptPlaying && m_ScriptDuration > 0.0) {
        m_ScriptTime += dt;
        while (m_ScriptTime >= m_ScriptDuration) m_ScriptTime -= m_ScriptDuration;
        for (const auto& beat : m_Script) {
            if (m_ScriptTime >= beat.start && m_ScriptTime < beat.end) {
                m_Emotion        = beat.emotion;
                m_Subtitle       = beat.subtitle;
                m_ScriptHeadHint = beat.head_hint;
                for (const auto& cue : beat.syllables) {
                    if (m_ScriptTime >= cue.start && m_ScriptTime <= cue.end && cue.end > cue.start) {
                        const double u = (m_ScriptTime - cue.start) / (cue.end - cue.start);
                        // Smooth raised-sine syllable envelope.
                        const float env = static_cast<float>(std::sin(u * std::numbers::pi)) * cue.peak;
                        const auto  idx = static_cast<std::size_t>(cue.viseme);
                        if (env > viseme_targets[idx]) {
                            viseme_targets[idx] = env;
                            m_ActiveViseme      = cue.viseme;
                        }
                    }
                }
                break;
            }
        }
    }

    if (m_ManualViseme != Viseme::Silent && m_ManualVisemeStrength > 0.0f) {
        viseme_targets.fill(0.0f);
        viseme_targets[static_cast<std::size_t>(m_ManualViseme)] = m_ManualVisemeStrength;
        m_ActiveViseme                                           = m_ManualViseme;
    }

    // 2. Assemble target morph map from active preset + visemes.
    std::pmr::unordered_map<std::pmr::string, float> targets;
    for (const auto& entry : PresetTargets(m_Emotion)) {
        targets[std::pmr::string(entry.name)] = entry.weight;
    }

    const bool speaking = m_ActiveViseme != Viseme::Silent;
    if (speaking) {
        // Soften closed-mouth preset morphs while actively speaking so visemes stay crisp.
        for (const auto mouth_preset : {"mouth_smile", "mouth_frown", "mouth_cat", "mouth_smirk"}) {
            if (auto it = targets.find(std::pmr::string(mouth_preset)); it != targets.end())
                it->second *= 0.25f;
        }
        // Replace preset mouth_o with explicit speech visemes.
        targets.erase(std::pmr::string("mouth_o"));
        for (std::size_t vi = 1; vi < viseme_targets.size(); ++vi) {
            if (viseme_targets[vi] > 0.001f) {
                const auto name = VisemeMorphName(static_cast<Viseme>(vi));
                targets[std::pmr::string(name)] = viseme_targets[vi];
            }
        }
    }

    // 3. Auto-blink with mutual exclusion against closed/squinting eye shapes.
    const auto target_or_zero = [&](std::string_view name) {
        const auto it = targets.find(std::pmr::string(name));
        return it == targets.end() ? 0.0f : it->second;
    };
    const bool suppress_blink =
        target_or_zero("smile_eyes") > 0.35f || target_or_zero("wink_left") > 0.35f ||
        target_or_zero("wink_right") > 0.35f || target_or_zero("sad_eyes") > 0.35f ||
        m_ManualOverrides.contains(std::pmr::string("blink"));
    AdvanceBlink(dt, suppress_blink);
    if (m_BlinkWeight > 0.001f) {
        targets[std::pmr::string("blink")] = std::max(target_or_zero("blink"), m_BlinkWeight);
    }

    // 4. Smooth exponential interpolation toward targets.
    const float emo_alpha    = dt > 0.0 ? 1.0f - std::exp(static_cast<float>(-10.0 * dt)) : 1.0f;
    const float viseme_alpha = dt > 0.0 ? 1.0f - std::exp(static_cast<float>(-22.0 * dt)) : 1.0f;
    const auto  is_viseme    = [](std::string_view name) {
        return name == "mouth_a" || name == "mouth_i" || name == "mouth_u" || name == "mouth_e" || name == "mouth_o";
    };

    for (const auto& [name, target_val] : targets) {
        m_CurrentWeights.try_emplace(name, 0.0f);
    }
    for (auto it = m_CurrentWeights.begin(); it != m_CurrentWeights.end();) {
        const auto  found  = targets.find(it->first);
        const float goal   = found == targets.end() ? 0.0f : found->second;
        const float alpha  = (it->first == "blink") ? 1.0f : (is_viseme(it->first) ? viseme_alpha : emo_alpha);
        it->second        += (goal - it->second) * alpha;
        if (std::abs(it->second) < 1e-4f && goal == 0.0f)
            it = m_CurrentWeights.erase(it);
        else
            ++it;
    }

    // 5. Apply explicit manual overrides last (instant for exact slider/E2E control).
    for (const auto& [name, val] : m_ManualOverrides) {
        if (val > 0.0f)
            m_CurrentWeights[name] = val;
        else
            m_CurrentWeights.erase(name);
    }

    // 6. Critically damped spring for gentle head/eye look-at.
    const math::vec2f goal = m_LookEnabled ? (m_LookTarget + m_ScriptHeadHint) : math::vec2f{};
    const float       w    = 8.0f;
    const float       fdt  = static_cast<float>(dt);
    const math::vec2f acc  = (goal - m_LookCurrent) * (w * w) - m_LookVelocity * (2.0f * w);
    m_LookVelocity += acc * fdt;
    m_LookCurrent  += m_LookVelocity * fdt;
}

auto FacialController::Weight(std::string_view morph_name) const noexcept -> float {
    const auto it = m_CurrentWeights.find(std::pmr::string(morph_name));
    return it == m_CurrentWeights.end() ? 0.0f : it->second;
}

void FacialController::ApplyToScene(asset::Scene& scene) const {
    for (auto entity : scene.GetWorld().GetEntityManager().GetEntities<asset::MeshComponent, asset::SkinnedMesh>()) {
        const auto& mesh = entity.Get<asset::MeshComponent>().mesh;
        if (!mesh || !mesh->blend_shapes) continue;
        auto&       skinned = entity.Get<asset::SkinnedMesh>();
        const auto  names   = mesh->blend_shapes->TargetNames();
        if (skinned.morph_weights.size() != names.size())
            skinned.morph_weights.assign(names.size(), 0.0f);
        else
            std::ranges::fill(skinned.morph_weights, 0.0f);

        for (std::size_t i = 0; i < names.size(); ++i) {
            const auto it = m_CurrentWeights.find(names[i]);
            if (it != m_CurrentWeights.end()) skinned.morph_weights[i] = it->second;
        }
    }
}

void FacialController::ApplyLookAtToJoints(ecs::Entity neck, ecs::Entity neck_w, ecs::Entity head,
                                           ecs::Entity left_eye, ecs::Entity right_eye,
                                           ecs::Entity left_eye_back, ecs::Entity right_eye_back) const {
    if (!m_LookEnabled) return;
    const float yaw   = std::clamp(m_LookCurrent.x, -0.35f, 0.35f);
    const float pitch = std::clamp(m_LookCurrent.y, -0.22f, 0.22f);
    const auto  add_rot = [](ecs::Entity e, float dy, float dp) {
        if (!e || !e.Has<asset::Transform>()) return;
        auto&      tr = e.Get<asset::Transform>();
        const auto qy = math::axis_angle_to_quaternion(math::vec3f{0.0f, 1.0f, 0.0f}, dy);
        const auto qp = math::axis_angle_to_quaternion(math::vec3f{1.0f, 0.0f, 0.0f}, -dp);
        const auto  q   = qy * qp * tr.rotation;
        const float len = q.norm();
        if (len > 1e-6f) tr.rotation = math::quatf(q.x / len, q.y / len, q.z / len, q.w / len);
    };
    add_rot(neck, yaw * 0.30f, pitch * 0.25f);
    // NeckW is the 1-link W-IK sibling of Neck (Sour Miku): follows neck swing (pitch) without axial Y twist.
    add_rot(neck_w, 0.0f, pitch * 0.25f);
    add_rot(head, yaw * 0.55f, pitch * 0.55f);
    add_rot(left_eye, yaw * 0.22f, pitch * 0.18f);
    add_rot(right_eye, yaw * 0.22f, pitch * 0.18f);
    // Tda Miku uses LeftEyeBack/RightEyeBack (-0.70 append-parent) to damp eye highlight travel.
    add_rot(left_eye_back, -yaw * 0.154f, -pitch * 0.126f);
    add_rot(right_eye_back, -yaw * 0.154f, -pitch * 0.126f);
}

}  // namespace hitagi::examples::miku
