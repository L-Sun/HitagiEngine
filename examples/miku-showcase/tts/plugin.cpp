export module miku_showcase:tts_plugin;

import std;
import ecs;
import engine;
import audio;
import :expression;
import :tts_types;
import :tts_guide;
import :tts_neural_vc;
import :tts_engine;

export namespace hitagi::examples::miku {

using tts::AcousticPhonemeSpan;
using tts::AcousticSnapshot;
using tts::GuideDevice;
using tts::ParseGuideDevice;
using tts::ParseSynthBackend;
using tts::SynthBackend;
using tts::SynthBackendName;

struct MikuTtsConfig {
    GuideDevice           device         = GuideDevice::Auto;
    bool                  play_audio     = true;
    std::uint32_t         sample_rate    = 44100;
    std::uint32_t         guide_style_id = 8;  // Kasukabe Tsumugi Normal
    std::filesystem::path data_root      = R"(F:\workspace\miku-v4x-tts)";
    std::filesystem::path openjtalk_dic_dir;   // Empty = <data_root>/data/open_jtalk_dic_utf_8-1.11
    std::filesystem::path vvm_path;            // Empty = <data_root>/data/0.vvm or .../models/vvms/0.vvm
    std::filesystem::path neural_model_dir;    // Empty = <data_root>/models/miku_rvc_v4x
};

struct MikuTtsSpeechEvent {
    EmotionPreset            emotion      = EmotionPreset::Happy;
    double                   duration_sec = 0.0;
    double                   ttfa_ms      = 0.0;
    std::string              ja_text;
    std::string              zh_text;
    std::vector<SyllableCue> cues;
};

struct MikuTtsTakeSnapshot {
    bool                                    valid       = false;
    std::uint32_t                           sample_rate = 44100;
    std::string                             ja_text;
    std::string                             zh_text;
    std::string                             backend     = "neural";
    std::string                             style       = "original";
    std::string                             voicebank;
    bool                                    xsy_enabled = false;
    std::vector<float>                      pcm;
    std::shared_ptr<const AcousticSnapshot> acoustics;
};

struct MikuTtsSynthesizedResult {
    bool                                    ok           = false;
    bool                                    gpu_mode     = false;
    std::uint32_t                           sample_rate  = 44100;
    double                                  duration_sec = 0.0;
    double                                  ttfa_ms      = 0.0;
    std::string                             voicebank_name;
    std::string                             error;
    std::vector<float>                      pcm;
    std::vector<float>                      ref_pcm;
    std::vector<SyllableCue>                cues;
    std::shared_ptr<const AcousticSnapshot> acoustics;
};

auto SpansToVisemeCues(const std::vector<tts::GuidePhonemeSpan>& spans) -> std::vector<SyllableCue>;

class MikuTtsService final {
public:
    explicit MikuTtsService(MikuTtsConfig config = {}, audio::AudioDevice* audio_device = nullptr);
    ~MikuTtsService();

    MikuTtsService(const MikuTtsService&)            = delete;
    MikuTtsService& operator=(const MikuTtsService&) = delete;

    void ConfigureSchedule(ecs::Schedule& schedule);

    void Speak(std::string ja_text, EmotionPreset emotion = EmotionPreset::Happy,
               std::string zh_text = {}, bool interrupt_first = false,
               std::filesystem::path save_wav = {});
    void Interrupt();

    auto SynthesizeSync(std::string_view ja_text, const std::filesystem::path& save_wav = {}) -> MikuTtsSynthesizedResult;
    bool WaitReady(std::chrono::milliseconds timeout = std::chrono::seconds(35));

    [[nodiscard]] bool IsReady() const noexcept { return m_Ready.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsFailed() const noexcept { return m_Failed.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsGpuMode() const noexcept { return m_GpuMode.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsSpeaking() const noexcept { return m_Speaking.load(std::memory_order_acquire); }
    [[nodiscard]] auto Backend() const noexcept -> SynthBackend { return SynthBackend::Neural; }
    [[nodiscard]] auto LastTtfaMs() const noexcept -> double { return m_LastTtfaMs.load(std::memory_order_acquire); }
    [[nodiscard]] auto LatestAcousticSnapshot() const -> std::shared_ptr<const AcousticSnapshot>;
    [[nodiscard]] auto LatestTakeSnapshot() const -> MikuTtsTakeSnapshot;
    [[nodiscard]] auto TimelineSnapshot() const -> TimelineState;
    [[nodiscard]] auto AcousticPlayheadNorm() const -> float;
    [[nodiscard]] bool IsPlaying() const;
    [[nodiscard]] bool IsPaused() const;
    bool               ReplayRange(double start_sec, double end_sec, bool pad_edges = true);
    void               PausePlayback();
    bool               ResumeOrPlay(double range_start_sec, double range_end_sec);
    void               SetContinuousClock(bool enabled);
    void               SetReferenceMonitor(bool active);
    [[nodiscard]] bool IsReferenceMonitor() const noexcept { return m_RefMonitor.load(std::memory_order_acquire); }
    [[nodiscard]] bool HasReferenceAudio() const;
    void               ClearTimeline();
    [[nodiscard]] auto StatusText() const -> std::string;
    [[nodiscard]] auto VoicebankName() const -> std::string;
    [[nodiscard]] auto PollSpeechEvents() -> std::vector<MikuTtsSpeechEvent>;

private:
    struct SpeechJob {
        std::uint64_t         generation = 0;
        EmotionPreset         emotion    = EmotionPreset::Happy;
        std::string           ja_text;
        std::string           zh_text;
        std::filesystem::path save_wav;
    };

    struct ResolvedPaths {
        std::filesystem::path dic_dir;
        std::filesystem::path vvm_path;
        std::filesystem::path neural_model_dir;
    };

    auto ResolvePaths() const -> ResolvedPaths;
    void PublishAcousticSnapshot(
        AcousticSnapshot                      snap,
        const std::vector<float>*             pcm                 = nullptr,
        std::uint32_t                         sample_rate         = 0,
        std::string_view                      ja_text             = {},
        std::string_view                      zh_text             = {},
        std::chrono::steady_clock::time_point playback_start_time = {},
        const std::vector<float>*             ref_pcm             = nullptr);
    void WorkerLoop();
    void ReplayLoop();
    void CancelReplay(double fade_out_ms = 5.0);
    void SetStatus(std::string text);

    MikuTtsConfig m_Config;

    mutable std::mutex      m_Mutex;
    std::condition_variable m_Cv;
    std::condition_variable m_InitCv;
    std::deque<SpeechJob>   m_JobQueue;
    bool                    m_StopRequested = false;

    mutable std::mutex              m_EventMutex;
    std::vector<MikuTtsSpeechEvent> m_Events;

    mutable std::mutex                      m_AcousticMutex;
    std::shared_ptr<const AcousticSnapshot> m_LatestAcoustic;
    std::vector<TimelineClip>               m_TimelineClips;
    std::uint64_t                           m_TimelineRevision = 0;
    std::uint64_t                           m_NextClipId       = 0;
    std::vector<float>                      m_LatestPcm;
    std::vector<float>                      m_LatestRefPcm;
    std::vector<float>                      m_SessionPcm;
    std::vector<float>                      m_SessionRefPcm;
    std::uint32_t                           m_LatestSampleRate  = 44100;
    std::uint32_t                           m_SessionSampleRate = 44100;
    double                                  m_SessionDurSec     = 0.0;
    double                                  m_ActiveClipStart   = 0.0;
    std::string                             m_LatestJaText;
    std::string                             m_LatestZhText;
    std::chrono::steady_clock::time_point   m_AcousticStartTime{};
    double                                  m_AcousticOriginSec = 0.0;
    double                                  m_AcousticSpanSec   = 0.0;
    double                                  m_AcousticDurSec    = 0.0;
    double                                  m_LastPlayheadSec   = -1.0;
    bool                                    m_AcousticPaused    = false;
    double                                  m_AcousticPausedSec = -1.0;
    bool                                    m_LiveContinuous    = false;
    bool                                    m_LiveClockActive   = false;
    std::chrono::steady_clock::time_point   m_LiveClockStart{};
    double                                  m_LiveClockOrigin = 0.0;

    mutable std::mutex m_StatusMutex;
    std::string        m_Status        = "Initializing Miku V4X Neural TTS...";
    std::string        m_VoicebankName = "Miku_V4X_RVC_48k";

    std::atomic<bool>          m_InitFinished{false};
    std::atomic<bool>          m_Ready{false};
    std::atomic<bool>          m_Failed{false};
    std::atomic<bool>          m_GpuMode{false};
    std::atomic<bool>          m_Speaking{false};
    std::atomic<std::uint64_t> m_Generation{1};
    std::atomic<double>        m_LastTtfaMs{0.0};

    mutable std::mutex                        m_EngineMutex;
    tts::StreamingTtsEngine                   m_Engine;
    std::unique_ptr<tts::VoicevoxGuideEngine> m_Guide;
    tts::VoicevoxGuideConfig                  m_GuideCfg{};
    std::unique_ptr<tts::NeuralVcEngine>      m_NeuralVc;
    audio::AudioDevice*                       m_AudioDevice = nullptr;
    std::shared_ptr<audio::AudioStream>       m_AudioStream;

    std::mutex                 m_ReplayMutex;
    std::condition_variable    m_ReplayCv;
    std::vector<float>         m_PendingReplayPcm;
    std::vector<float>         m_PendingReplayRefPcm;
    std::uint32_t              m_PendingReplayRate = 44100;
    bool                       m_HasPendingReplay  = false;
    bool                       m_ReplayStop        = false;
    std::atomic<bool>          m_RefMonitor{false};
    std::atomic<std::uint64_t> m_ReplayGen{0};
    std::thread                m_ReplayThread;
    std::thread                m_Worker;
};

struct MikuTtsPlugin {
    MikuTtsConfig config{};

    void Build(App& app) const {
        audio::AudioDevice* audio_device = nullptr;
        if (config.play_audio) {
            if (!app.GetWorld().HasResource<audio::AudioDevice>()) {
                app.AddPlugin(AudioPlugin{.config = {.headless = false}});
            }
            audio_device = &app.GetWorld().GetResource<audio::AudioDevice>();
        }
        auto& service = app.GetWorld().RegisterSystem<MikuTtsService>(config, audio_device);
        app.GetWorld().BorrowResource(service);
    }
};

}  // namespace hitagi::examples::miku

namespace hitagi::examples::miku::tts_detail {

inline auto MapPhonemeToViseme(std::string_view oj, bool is_pause) noexcept -> std::pair<Viseme, float> {
    if (is_pause || oj == "sil" || oj == "pau" || oj == "cl") return {Viseme::Silent, 0.0f};
    if (oj == "a" || oj == "A") return {Viseme::A, 0.92f};
    if (oj == "i" || oj == "I" || oj == "y") return {Viseme::I, 0.78f};
    if (oj == "u" || oj == "U" || oj == "w") return {Viseme::U, 0.80f};
    if (oj == "e" || oj == "E") return {Viseme::E, 0.86f};
    if (oj == "o" || oj == "O") return {Viseme::O, 0.88f};
    if (oj == "N") return {Viseme::U, 0.35f};
    return {Viseme::Silent, 0.0f};
}

inline auto ReadEnvPath(const char* name) -> std::filesystem::path {
    if (const char* val = std::getenv(name); val && *val) return std::filesystem::path(val);
    return {};
}

}  // namespace hitagi::examples::miku::tts_detail

namespace hitagi::examples::miku::tts_plugin_detail {

inline auto ResampleAndNormalizeGuideChunk(
    std::span<const std::int16_t> src_pcm16,
    std::size_t                   dst_samples) -> std::vector<float> {
    std::vector<float> out(dst_samples, 0.0f);
    if (src_pcm16.empty() || dst_samples == 0) return out;

    constexpr double kInvI16 = 1.0 / 32768.0;
    const double     scale   = (dst_samples > 1 && src_pcm16.size() > 1)
                                   ? (static_cast<double>(src_pcm16.size() - 1) / static_cast<double>(dst_samples - 1))
                                   : 0.0;
    double           peak    = 0.0;
    for (std::size_t i = 0; i < dst_samples; ++i) {
        const double      pos = static_cast<double>(i) * scale;
        const std::size_t i0  = std::min(src_pcm16.size() - 1, static_cast<std::size_t>(std::floor(pos)));
        const std::size_t i1  = std::min(src_pcm16.size() - 1, i0 + 1);
        const double      a   = pos - static_cast<double>(i0);
        const double      v   = ((1.0 - a) * static_cast<double>(src_pcm16[i0]) + a * static_cast<double>(src_pcm16[i1])) * kInvI16;
        out[i]                = static_cast<float>(v);
        peak                  = std::max(peak, std::abs(v));
    }

    if (peak > 1e-4) {
        const double thresh = peak * 0.04;
        double       sq     = 0.0;
        std::size_t  act    = 0;
        for (float s : out) {
            const double a = std::abs(static_cast<double>(s));
            if (a > thresh) {
                sq += a * a;
                ++act;
            }
        }
        const double rms  = (act > 0) ? std::sqrt(sq / static_cast<double>(act)) : peak;
        const double gain = std::clamp((rms > 1e-5) ? (0.172 / rms) : 1.0, 0.25, 3.5);
        for (float& s : out) {
            double v = static_cast<double>(s) * gain;
            if (std::abs(v) > 0.78) {
                const double sgn = (v >= 0.0) ? 1.0 : -1.0;
                v                = sgn * (0.78 + 0.16 * std::tanh((std::abs(v) - 0.78) / 0.16));
            }
            s = static_cast<float>(v);
        }
    }
    return out;
}

struct PhraseAcousticSegment {
    double           start_ms = 0.0;
    double           end_ms   = 0.0;
    AcousticSnapshot snap;
};

auto MergePhraseAcousticSnapshots(
    std::span<const PhraseAcousticSegment> phrases,
    std::span<const float>                 full_pcm,
    std::uint32_t                          sample_rate,
    std::string_view                       full_text) -> AcousticSnapshot {
    if (phrases.empty()) {
        return tts::BuildAcousticSnapshot(
            0, full_text, "Miku_V4X_RVC_48k",
            full_pcm, sample_rate ? sample_rate : 44100u, {}, nullptr, 0.0, 0.0);
    }

    const auto&         first     = phrases.front().snap;
    const std::uint32_t sr        = sample_rate ? sample_rate : (first.sample_rate ? first.sample_rate : 44100u);
    double              sum_synth = 0.0;
    for (const auto& p : phrases) sum_synth += p.snap.synth_ms;

    AcousticSnapshot merged = tts::BuildAcousticSnapshot(
        first.id, full_text.empty() ? std::string_view(first.text) : full_text,
        first.voicebank_name, full_pcm, sr, {}, nullptr, sum_synth, first.ttfa_ms);
    if (merged.duration_ms <= 0.0) merged.duration_ms = phrases.back().end_ms;
    merged.rtf = merged.duration_ms > 0.0 ? (sum_synth / merged.duration_ms) : 0.0;

    const double fp_ms        = (first.frame_period_ms > 0.1) ? first.frame_period_ms : 10.0;
    const int    total_frames = std::max(1, static_cast<int>(std::ceil(merged.duration_ms / fp_ms)));
    merged.frame_period_ms    = fp_ms;
    merged.f0_hz.assign(static_cast<std::size_t>(total_frames), 0.0f);
    merged.voiced.assign(static_cast<std::size_t>(total_frames), 0u);
    merged.rel_log_energy.assign(static_cast<std::size_t>(total_frames), -3.0f);
    merged.brightness_delta.assign(static_cast<std::size_t>(total_frames), 0.0f);
    merged.breathiness_delta.assign(static_cast<std::size_t>(total_frames), 0.0f);
    merged.xsy_soft.assign(static_cast<std::size_t>(total_frames), 0.0f);
    merged.xsy_solid.assign(static_cast<std::size_t>(total_frames), 0.0f);

    double cursor_ms = 0.0;
    for (const auto& p : phrases) {
        const double p_start = std::max(0.0, p.start_ms);
        const int    f_off   = std::max(0, static_cast<int>(std::llround(p_start / fp_ms)));
        const auto   copy_f  = [&](const std::vector<float>& src, std::vector<float>& dst) {
            for (std::size_t i = 0; i < src.size(); ++i) {
                const int d = f_off + static_cast<int>(i);
                if (d >= 0 && d < total_frames) dst[static_cast<std::size_t>(d)] = src[i];
            }
        };
        copy_f(p.snap.f0_hz, merged.f0_hz);
        copy_f(p.snap.rel_log_energy, merged.rel_log_energy);
        for (std::size_t i = 0; i < p.snap.voiced.size(); ++i) {
            const int d = f_off + static_cast<int>(i);
            if (d >= 0 && d < total_frames) merged.voiced[static_cast<std::size_t>(d)] = p.snap.voiced[i];
        }

        if (p_start > cursor_ms + 8.0) {
            merged.spans.push_back(AcousticPhonemeSpan{
                .label     = "pau",
                .start_ms  = cursor_ms,
                .end_ms    = std::min(p_start, merged.duration_ms),
                .is_voiced = false,
                .is_pause  = true,
            });
            cursor_ms = p_start;
        }
        for (auto sp : p.snap.spans) {
            sp.start_ms = std::clamp(sp.start_ms + p_start, 0.0, merged.duration_ms);
            sp.end_ms   = std::clamp(sp.end_ms + p_start, sp.start_ms, merged.duration_ms);
            if (sp.end_ms > sp.start_ms + 0.5) {
                merged.spans.push_back(std::move(sp));
                cursor_ms = std::max(cursor_ms, merged.spans.back().end_ms);
            }
        }
    }
    if (merged.duration_ms > cursor_ms + 8.0) {
        merged.spans.push_back(AcousticPhonemeSpan{
            .label     = "pau",
            .start_ms  = cursor_ms,
            .end_ms    = merged.duration_ms,
            .is_voiced = false,
            .is_pause  = true,
        });
    }
    return merged;
}

}  // namespace hitagi::examples::miku::tts_plugin_detail

namespace hitagi::examples::miku {

auto SpansToVisemeCues(const std::vector<tts::GuidePhonemeSpan>& spans) -> std::vector<SyllableCue> {
    std::vector<SyllableCue> cues;
    cues.reserve(spans.size());
    for (const auto& sp : spans) {
        const auto [viseme, peak] = tts_detail::MapPhonemeToViseme(sp.oj_phoneme, sp.is_pause);
        if (viseme == Viseme::Silent || sp.end_ms <= sp.start_ms) continue;
        cues.push_back({
            .start  = sp.start_ms * 0.001,
            .end    = sp.end_ms * 0.001,
            .viseme = viseme,
            .peak   = peak,
        });
    }
    return cues;
}

MikuTtsService::MikuTtsService(MikuTtsConfig config, audio::AudioDevice* audio_device)
    : m_Config(std::move(config)),
      m_AudioDevice(audio_device) {
    m_ReplayThread = std::thread([this] { ReplayLoop(); });
    m_Worker       = std::thread([this] { WorkerLoop(); });
}

MikuTtsService::~MikuTtsService() {
    Interrupt();
    {
        std::lock_guard<std::mutex> lock(m_ReplayMutex);
        m_ReplayStop = true;
    }
    m_ReplayGen.fetch_add(1, std::memory_order_acq_rel);
    m_ReplayCv.notify_all();
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_StopRequested = true;
    }
    m_Cv.notify_all();
    if (m_ReplayThread.joinable()) m_ReplayThread.join();
    if (m_Worker.joinable()) m_Worker.join();
}

void MikuTtsService::CancelReplay(double fade_out_ms) {
    m_ReplayGen.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(m_ReplayMutex);
        m_PendingReplayPcm.clear();
        m_HasPendingReplay = false;
    }
    m_ReplayCv.notify_one();
    if (m_AudioStream && m_AudioStream->IsActive()) m_AudioStream->Flush(fade_out_ms);
}

void MikuTtsService::ReplayLoop() {
    while (true) {
        std::vector<float> pcm;
        std::vector<float> ref_pcm;
        std::uint32_t      rate   = 44100;
        std::uint64_t      my_gen = 0;
        {
            std::unique_lock<std::mutex> lock(m_ReplayMutex);
            m_ReplayCv.wait(lock, [this] { return m_ReplayStop || m_HasPendingReplay; });
            if (m_ReplayStop) break;
            pcm                = std::move(m_PendingReplayPcm);
            ref_pcm            = std::move(m_PendingReplayRefPcm);
            rate               = m_PendingReplayRate ? m_PendingReplayRate : 44100u;
            m_HasPendingReplay = false;
            my_gen             = m_ReplayGen.load(std::memory_order_acquire);
        }
        auto stream = m_AudioStream;
        if (!stream || !stream->IsActive() || pcm.empty()) continue;
        stream->Flush(5.0);

        constexpr std::size_t kChunk    = 1024;
        const bool            has_ref   = (ref_pcm.size() == pcm.size());
        bool                  cur_ref   = has_ref && m_RefMonitor.load(std::memory_order_acquire);
        bool                  fade_next = false;
        std::size_t           offset    = 0;
        std::vector<float>    tmp;
        tmp.reserve(kChunk);

        while (offset < pcm.size() && m_ReplayGen.load(std::memory_order_acquire) == my_gen) {
            const bool want_ref = has_ref && m_RefMonitor.load(std::memory_order_acquire);
            if (want_ref != cur_ref) {
                const double      buf_ms   = stream->IsHeadless() ? 0.0 : stream->BufferedMs();
                const std::size_t buf_samp = static_cast<std::size_t>(std::llround(buf_ms * 0.001 * static_cast<double>(rate)));
                offset                     = (offset > buf_samp) ? (offset - buf_samp) : 0u;
                stream->Flush(4.0);
                cur_ref   = want_ref;
                fade_next = true;
            }
            if (!stream->IsHeadless() && stream->BufferedMs() > 95.0) {
                std::unique_lock<std::mutex> lock(m_ReplayMutex);
                m_ReplayCv.wait_for(lock, std::chrono::milliseconds(8), [this, my_gen, cur_ref, has_ref] {
                    return m_ReplayStop ||
                           m_ReplayGen.load(std::memory_order_acquire) != my_gen ||
                           (has_ref && m_RefMonitor.load(std::memory_order_acquire) != cur_ref);
                });
                if (m_ReplayStop) return;
                continue;
            }
            const auto&       src = cur_ref ? ref_pcm : pcm;
            const std::size_t n   = std::min(kChunk, src.size() - offset);
            if (fade_next) {
                tmp.assign(src.begin() + static_cast<std::ptrdiff_t>(offset),
                           src.begin() + static_cast<std::ptrdiff_t>(offset + n));
                const std::size_t fn = std::min(tmp.size(), static_cast<std::size_t>(0.004 * rate));
                for (std::size_t i = 0; i < fn; ++i) {
                    const float w = 0.5f - 0.5f * std::cos(std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(1, fn)));
                    tmp[i] *= w;
                }
                stream->PushPcm(tmp);
                fade_next = false;
            } else {
                stream->PushPcm(std::span<const float>(src.data() + offset, n));
            }
            offset += n;
        }
    }
}

void MikuTtsService::ConfigureSchedule(ecs::Schedule&) {}

auto MikuTtsService::ResolvePaths() const -> ResolvedPaths {
    std::filesystem::path root = m_Config.data_root;
    if (const auto env_root = tts_detail::ReadEnvPath("MIKU_TTS_ROOT"); !env_root.empty())
        root = env_root;

    std::filesystem::path vvm = m_Config.vvm_path;
    if (vvm.empty()) {
        const auto direct = root / "data" / "0.vvm";
        vvm = std::filesystem::exists(direct)
                  ? direct
                  : (root / "third_party" / "voicevox_core" / "dist" / "models" / "vvms" / "0.vvm");
    }

    return ResolvedPaths{
        .dic_dir          = m_Config.openjtalk_dic_dir.empty() ? (root / "data" / "open_jtalk_dic_utf_8-1.11") : m_Config.openjtalk_dic_dir,
        .vvm_path         = std::move(vvm),
        .neural_model_dir = m_Config.neural_model_dir.empty() ? (root / "models" / "miku_rvc_v4x") : m_Config.neural_model_dir,
    };
}

void MikuTtsService::PublishAcousticSnapshot(
    AcousticSnapshot                      snap,
    const std::vector<float>*             pcm,
    std::uint32_t                         sample_rate,
    std::string_view                      ja_text,
    std::string_view                      zh_text,
    std::chrono::steady_clock::time_point playback_start_time,
    const std::vector<float>*             ref_pcm) {
    const auto cur_vb = VoicebankName();
    std::lock_guard<std::mutex> lock(m_AcousticMutex);
    const auto   now        = std::chrono::steady_clock::now();
    const auto   clock_t0   = (playback_start_time != std::chrono::steady_clock::time_point{}) ? playback_start_time : now;
    const double pcm_dur    = (pcm && !pcm->empty() && sample_rate > 0)
                                  ? (static_cast<double>(pcm->size()) / static_cast<double>(sample_rate))
                                  : 0.0;
    const double clip_dur   = std::max(snap.duration_ms * 0.001, pcm_dur);
    double       clip_start = 0.0;
    if (!m_TimelineClips.empty()) {
        if (m_LiveClockActive && m_LiveClockStart != std::chrono::steady_clock::time_point{}) {
            const double live_now = m_LiveClockOrigin + std::max(0.0, std::chrono::duration<double>(clock_t0 - m_LiveClockStart).count());
            clip_start            = std::clamp(live_now, m_SessionDurSec, m_SessionDurSec + 3.0);
        } else {
            clip_start = m_SessionDurSec + 0.25;
        }
    }

    std::shared_ptr<const std::vector<float>> clip_pcm_ptr;
    if (pcm && !pcm->empty() && sample_rate > 0) {
        if (!m_SessionPcm.empty() && m_SessionSampleRate != sample_rate) {
            m_SessionPcm.clear();
            m_SessionRefPcm.clear();
            m_TimelineClips.clear();
            m_SessionDurSec = 0.0;
            clip_start      = 0.0;
        }
        m_SessionSampleRate = sample_rate;
        const std::size_t target_start_samp = static_cast<std::size_t>(std::llround(clip_start * static_cast<double>(sample_rate)));
        if (m_SessionPcm.size() < target_start_samp) m_SessionPcm.resize(target_start_samp, 0.0f);
        if (m_SessionRefPcm.size() < m_SessionPcm.size()) m_SessionRefPcm.resize(m_SessionPcm.size(), 0.0f);
        clip_start = static_cast<double>(m_SessionPcm.size()) / static_cast<double>(sample_rate);
        m_SessionPcm.insert(m_SessionPcm.end(), pcm->begin(), pcm->end());
        if (ref_pcm && ref_pcm->size() == pcm->size()) {
            m_SessionRefPcm.insert(m_SessionRefPcm.end(), ref_pcm->begin(), ref_pcm->end());
            m_LatestRefPcm = *ref_pcm;
        } else {
            m_SessionRefPcm.resize(m_SessionPcm.size(), 0.0f);
            m_LatestRefPcm.assign(pcm->size(), 0.0f);
        }
        m_LatestPcm        = *pcm;
        m_LatestSampleRate = sample_rate;
        clip_pcm_ptr       = std::make_shared<std::vector<float>>(*pcm);
    }

    const double clip_end = clip_start + clip_dur;
    const auto   final_ja = ja_text.empty() ? snap.text : std::string(ja_text);
    const auto   final_zh = std::string(zh_text);
    auto         snap_ptr = std::make_shared<const AcousticSnapshot>(std::move(snap));
    m_LatestAcoustic      = snap_ptr;
    m_LatestJaText        = final_ja;
    m_LatestZhText        = final_zh;
    m_ActiveClipStart     = clip_start;
    m_AcousticDurSec      = clip_dur;
    m_AcousticOriginSec   = clip_start;
    m_AcousticSpanSec     = clip_dur;
    m_LastPlayheadSec     = clip_start;
    m_AcousticStartTime   = clock_t0;
    m_AcousticPaused      = false;
    m_AcousticPausedSec   = -1.0;
    m_LiveClockActive     = true;
    m_LiveClockStart      = clock_t0;
    m_LiveClockOrigin     = clip_start;
    m_SessionDurSec       = std::max(m_SessionDurSec, clip_end);
    m_TimelineClips.push_back(TimelineClip{
        .clip_id     = ++m_NextClipId,
        .start_sec   = clip_start,
        .end_sec     = clip_end,
        .snapshot    = snap_ptr,
        .pcm         = std::move(clip_pcm_ptr),
        .sample_rate = sample_rate ? sample_rate : snap_ptr->sample_rate,
        .take_id     = snap_ptr->take_id,
        .ja_text     = final_ja,
        .zh_text     = final_zh,
        .style       = "original",
        .backend     = "neural",
        .voicebank   = cur_vb,
    });
    ++m_TimelineRevision;
}

void MikuTtsService::SetStatus(std::string text) {
    std::lock_guard<std::mutex> lock(m_StatusMutex);
    m_Status = std::move(text);
}

void MikuTtsService::WorkerLoop() {
    const auto paths = ResolvePaths();
    {
        std::lock_guard<std::mutex> eng_lock(m_EngineMutex);

        SetStatus("Loading VOICEVOX speech guide (DirectML)...");
        m_GuideCfg.openjtalk_dic_dir = paths.dic_dir;
        m_GuideCfg.vvm_path          = paths.vvm_path;
        m_GuideCfg.style_id          = m_Config.guide_style_id;
        m_GuideCfg.device            = m_Config.device;

        auto        guide = std::make_unique<tts::VoicevoxGuideEngine>();
        std::string gerr;
        if (!guide->init(m_GuideCfg, gerr)) {
            SetStatus(std::format("TTS unavailable: {}", gerr));
            m_Failed.store(true, std::memory_order_release);
            m_InitFinished.store(true, std::memory_order_release);
            m_InitCv.notify_all();
            return;
        }
        {
            tts::GuideProsodyTrack warm;
            std::string            werr;
            [[maybe_unused]] const bool warmed = guide->generate_phrase_track("あ", m_GuideCfg, warm, werr);
        }
        m_Guide = std::move(guide);

        SetStatus("Loading Miku V4X Neural VC (DirectML ONNX)...");
        tts::NeuralVcConfig ncfg;
        ncfg.model_dir = paths.neural_model_dir;
        ncfg.device    = m_Config.device;
        auto        nvc        = std::make_unique<tts::NeuralVcEngine>();
        std::string nerr;
        if (!nvc->init(ncfg, nerr)) {
            SetStatus(std::format("Neural VC unavailable: {}", nerr));
            m_Failed.store(true, std::memory_order_release);
            m_InitFinished.store(true, std::memory_order_release);
            m_InitCv.notify_all();
            return;
        }
        const bool gpu = m_Guide->is_gpu_mode() || nvc->is_gpu_mode();
        m_GpuMode.store(gpu, std::memory_order_release);
        m_NeuralVc = std::move(nvc);

        tts::SynthConfig scfg;
        scfg.sample_rate = m_Config.sample_rate ? m_Config.sample_rate : 44100u;
        m_Engine.attach_engines(m_Guide.get(), m_GuideCfg, m_NeuralVc.get(), scfg);

        {
            std::lock_guard<std::mutex> slock(m_StatusMutex);
            m_VoicebankName = std::string(m_NeuralVc->model_name());
        }

        if (m_Config.play_audio && m_AudioDevice) {
            m_AudioStream = m_AudioDevice->CreateStream({
                .sample_rate = scfg.sample_rate,
                .channels    = 1,
                .gain        = 1.0f,
            });
        }

        m_Ready.store(true, std::memory_order_release);
        m_InitFinished.store(true, std::memory_order_release);
        SetStatus(std::format("Ready · Neural · {}", gpu ? "DirectML GPU" : "CPU"));
    }
    m_InitCv.notify_all();

    while (true) {
        SpeechJob job;
        {
            std::unique_lock<std::mutex> lock(m_Mutex);
            m_Cv.wait(lock, [this] { return m_StopRequested || !m_JobQueue.empty(); });
            if (m_StopRequested) break;
            job = std::move(m_JobQueue.front());
            m_JobQueue.pop_front();
        }
        if (job.ja_text.empty() || job.generation != m_Generation.load(std::memory_order_acquire)) continue;

        std::lock_guard<std::mutex> eng_lock(m_EngineMutex);
        if (job.generation != m_Generation.load(std::memory_order_acquire)) continue;

        m_Speaking.store(true, std::memory_order_release);
        const auto          t0   = std::chrono::steady_clock::now();
        double              ttfa = -1.0;
        tts::SynthMetrics   metrics;
        std::vector<float>  wav_pcm;
        std::vector<float>  wav_ref_pcm;
        const std::uint32_t sr = m_Engine.config().sample_rate ? m_Engine.config().sample_rate : 44100u;
        std::chrono::steady_clock::time_point                 playback_t0{};
        std::vector<tts_plugin_detail::PhraseAcousticSegment> phrase_snaps;
        std::size_t                                           cur_phrase_start_samp = 0;
        bool                                                  has_phrase_start      = false;

        m_Engine.set_guide_audio_callback([this, &job, &wav_ref_pcm](std::span<const std::int16_t> pcm16, std::uint32_t /*src_sr*/, std::size_t target_samples) {
            if (job.generation != m_Generation.load(std::memory_order_acquire)) return;
            auto chunk = tts_plugin_detail::ResampleAndNormalizeGuideChunk(pcm16, target_samples);
            wav_ref_pcm.insert(wav_ref_pcm.end(), chunk.begin(), chunk.end());
        });

        m_Engine.set_viseme_callback([this, &job, &t0, &ttfa, &wav_pcm, &cur_phrase_start_samp, &has_phrase_start](const std::vector<tts::GuidePhonemeSpan>& spans, double dur_ms) {
            if (job.generation != m_Generation.load(std::memory_order_acquire)) return;
            cur_phrase_start_samp = wav_pcm.size();
            has_phrase_start      = true;
            const double       now_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            MikuTtsSpeechEvent ev;
            ev.emotion      = job.emotion;
            ev.duration_sec = dur_ms * 0.001;
            ev.ttfa_ms      = (ttfa >= 0.0) ? ttfa : now_ms;
            ev.ja_text      = job.ja_text;
            ev.zh_text      = job.zh_text;
            ev.cues         = SpansToVisemeCues(spans);
            std::lock_guard<std::mutex> elock(m_EventMutex);
            m_Events.push_back(std::move(ev));
        });

        m_Engine.set_acoustic_callback([this, &job, sr, &wav_pcm, &phrase_snaps, &cur_phrase_start_samp, &has_phrase_start](AcousticSnapshot snap) {
            if (job.generation != m_Generation.load(std::memory_order_acquire)) return;
            const std::size_t end_samp   = wav_pcm.size();
            const std::size_t snap_samp  = static_cast<std::size_t>(std::llround(snap.duration_ms * 0.001 * static_cast<double>(sr)));
            const std::size_t start_samp = has_phrase_start
                                               ? cur_phrase_start_samp
                                               : (end_samp >= snap_samp ? (end_samp - snap_samp) : 0u);
            has_phrase_start = false;
            phrase_snaps.push_back(tts_plugin_detail::PhraseAcousticSegment{
                .start_ms = (static_cast<double>(start_samp) * 1000.0) / static_cast<double>(sr),
                .end_ms   = (static_cast<double>(end_samp) * 1000.0) / static_cast<double>(sr),
                .snap     = std::move(snap),
            });
        });

        const auto on_chunk = [&](std::span<const float> chunk) {
            if (job.generation != m_Generation.load(std::memory_order_acquire)) return;
            if (ttfa < 0.0) {
                playback_t0 = std::chrono::steady_clock::now();
                ttfa        = std::chrono::duration<double, std::milli>(playback_t0 - t0).count();
                m_LastTtfaMs.store(ttfa, std::memory_order_release);
            }
            if (m_Config.play_audio && m_AudioStream && m_AudioStream->IsActive()) m_AudioStream->PushPcm(chunk);
            wav_pcm.insert(wav_pcm.end(), chunk.begin(), chunk.end());
        };

        m_Engine.reset();
        m_Engine.push_text_stream(job.ja_text + "\n", on_chunk, &metrics);
        m_Engine.flush_text_stream(on_chunk, &metrics);

        if (!wav_pcm.empty() && job.generation == m_Generation.load(std::memory_order_acquire)) {
            if (wav_ref_pcm.size() != wav_pcm.size()) wav_ref_pcm.resize(wav_pcm.size(), 0.0f);
            auto merged = tts_plugin_detail::MergePhraseAcousticSnapshots(phrase_snaps, wav_pcm, sr, job.ja_text);
            PublishAcousticSnapshot(std::move(merged), &wav_pcm, sr, job.ja_text, job.zh_text, playback_t0, &wav_ref_pcm);
            if (!job.save_wav.empty()) {
                [[maybe_unused]] const bool ok = tts::write_wav_mono_16(job.save_wav, wav_pcm, sr);
            }
        }

        m_Speaking.store(false, std::memory_order_release);
        if (ttfa >= 0.0) {
            SetStatus(std::format("Neural · {:.0f}ms", ttfa));
        }
    }

    std::lock_guard<std::mutex> eng_lock(m_EngineMutex);
    m_AudioStream.reset();
}

void MikuTtsService::Speak(std::string ja_text, EmotionPreset emotion,
                           std::string zh_text, bool interrupt_first,
                           std::filesystem::path save_wav) {
    if (ja_text.empty()) return;
    if (interrupt_first) Interrupt();

    const std::uint64_t gen = m_Generation.load(std::memory_order_acquire);
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_JobQueue.push_back({
            .generation = gen,
            .emotion    = emotion,
            .ja_text    = std::move(ja_text),
            .zh_text    = std::move(zh_text),
            .save_wav   = std::move(save_wav),
        });
    }
    m_Cv.notify_one();
}

void MikuTtsService::Interrupt() {
    m_Generation.fetch_add(1, std::memory_order_acq_rel);
    m_Engine.cancel();
    CancelReplay(10.0);
    {
        std::lock_guard<std::mutex> lock(m_AcousticMutex);
        m_AcousticPaused    = false;
        m_AcousticPausedSec = -1.0;
        m_LiveClockActive   = false;
        m_AcousticStartTime = {};
        m_AcousticSpanSec   = 0.0;
    }
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_JobQueue.clear();
    }
    {
        std::lock_guard<std::mutex> elock(m_EventMutex);
        m_Events.clear();
    }
}

auto MikuTtsService::LatestAcousticSnapshot() const -> std::shared_ptr<const AcousticSnapshot> {
    std::lock_guard<std::mutex> lock(m_AcousticMutex);
    return m_LatestAcoustic;
}

auto MikuTtsService::LatestTakeSnapshot() const -> MikuTtsTakeSnapshot {
    MikuTtsTakeSnapshot out;
    {
        std::lock_guard<std::mutex> lock(m_AcousticMutex);
        out.valid       = !m_LatestPcm.empty() || m_LatestAcoustic != nullptr;
        out.sample_rate = m_LatestSampleRate;
        out.ja_text     = m_LatestJaText;
        out.zh_text     = m_LatestZhText;
        out.pcm         = m_LatestPcm;
        out.acoustics   = m_LatestAcoustic;
    }
    out.backend     = "neural";
    out.style       = "original";
    out.voicebank   = VoicebankName();
    out.xsy_enabled = false;
    return out;
}

auto MikuTtsService::TimelineSnapshot() const -> TimelineState {
    std::lock_guard<std::mutex> lock(m_AcousticMutex);
    TimelineState st;
    st.revision  = m_TimelineRevision;
    st.total_sec = m_SessionDurSec;
    st.clips     = m_TimelineClips;
    if (m_SessionDurSec <= 0.01) return st;

    if (m_AcousticPaused && m_AcousticPausedSec >= 0.0) {
        st.is_paused    = true;
        st.playhead_sec = std::clamp(m_AcousticPausedSec, 0.0, std::max(m_SessionDurSec, m_AcousticPausedSec));
        st.total_sec    = std::max(m_SessionDurSec, st.playhead_sec);
        return st;
    }
    const auto now = std::chrono::steady_clock::now();
    if (m_LiveClockActive && m_LiveClockStart != std::chrono::steady_clock::time_point{}) {
        const double live_now = m_LiveClockOrigin + std::max(0.0, std::chrono::duration<double>(now - m_LiveClockStart).count());
        if (m_LiveContinuous || m_Speaking.load(std::memory_order_acquire) || live_now <= m_SessionDurSec) {
            st.is_playing   = true;
            st.playhead_sec = live_now;
            st.total_sec    = std::max(m_SessionDurSec, live_now);
            return st;
        }
        st.playhead_sec = m_SessionDurSec;
        return st;
    }
    if (m_AcousticSpanSec > 0.01 && m_AcousticStartTime != std::chrono::steady_clock::time_point{}) {
        const double elapsed = std::chrono::duration<double>(now - m_AcousticStartTime).count();
        if (elapsed >= 0.0 && elapsed <= m_AcousticSpanSec) {
            st.is_playing   = true;
            st.playhead_sec = std::clamp(m_AcousticOriginSec + elapsed, 0.0, m_SessionDurSec);
            return st;
        }
        st.playhead_sec = std::clamp(m_AcousticOriginSec + m_AcousticSpanSec, 0.0, m_SessionDurSec);
        return st;
    }
    if (m_LastPlayheadSec >= 0.0) {
        st.playhead_sec = std::clamp(m_LastPlayheadSec, 0.0, m_SessionDurSec);
    }
    return st;
}

auto MikuTtsService::AcousticPlayheadNorm() const -> float {
    std::lock_guard<std::mutex> lock(m_AcousticMutex);
    if (!m_LatestAcoustic || m_AcousticDurSec <= 0.01) return -1.0f;
    double cur_sec = -1.0;
    if (m_AcousticPaused && m_AcousticPausedSec >= 0.0) {
        cur_sec = m_AcousticPausedSec;
    } else if (m_AcousticSpanSec > 0.01 && m_AcousticStartTime != std::chrono::steady_clock::time_point{}) {
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_AcousticStartTime).count();
        if (elapsed < 0.0 || elapsed > m_AcousticSpanSec) return -1.0f;
        cur_sec = m_AcousticOriginSec + elapsed;
    } else {
        return -1.0f;
    }
    return static_cast<float>(std::clamp((cur_sec - m_ActiveClipStart) / m_AcousticDurSec, 0.0, 1.0));
}

bool MikuTtsService::IsPlaying() const {
    std::lock_guard<std::mutex> lock(m_AcousticMutex);
    if (m_AcousticPaused || m_SessionDurSec <= 0.01) return false;
    const auto now = std::chrono::steady_clock::now();
    if (m_LiveClockActive && m_LiveClockStart != std::chrono::steady_clock::time_point{}) {
        const double live_now = m_LiveClockOrigin + std::max(0.0, std::chrono::duration<double>(now - m_LiveClockStart).count());
        return m_LiveContinuous || m_Speaking.load(std::memory_order_acquire) || live_now <= m_SessionDurSec;
    }
    if (m_AcousticSpanSec <= 0.01 || m_AcousticStartTime == std::chrono::steady_clock::time_point{}) return false;
    const double elapsed = std::chrono::duration<double>(now - m_AcousticStartTime).count();
    return elapsed >= 0.0 && elapsed <= m_AcousticSpanSec;
}

bool MikuTtsService::IsPaused() const {
    std::lock_guard<std::mutex> lock(m_AcousticMutex);
    return m_AcousticPaused && m_AcousticPausedSec >= 0.0 && m_SessionDurSec > 0.01;
}

bool MikuTtsService::ReplayRange(double start_sec, double end_sec, bool pad_edges) {
    if (!m_Config.play_audio || !m_AudioStream || !m_AudioStream->IsActive()) return false;
    std::vector<float> slice;
    std::vector<float> ref_slice;
    std::uint32_t      rate = 44100;
    {
        std::lock_guard<std::mutex> lock(m_AcousticMutex);
        const bool  use_sess = !m_SessionPcm.empty();
        const auto& src_pcm  = use_sess ? m_SessionPcm : m_LatestPcm;
        const auto& src_ref  = use_sess ? m_SessionRefPcm : m_LatestRefPcm;
        rate                 = use_sess ? m_SessionSampleRate : m_LatestSampleRate;
        if (src_pcm.empty() || rate == 0) return false;
        const double dur = static_cast<double>(src_pcm.size()) / static_cast<double>(rate);
        if (end_sec <= start_sec) {
            start_sec = 0.0;
            end_sec   = dur;
        }
        const double s_pad = std::clamp(pad_edges ? (start_sec - 0.06) : start_sec, 0.0, dur);
        const double e_pad = std::clamp(pad_edges ? (end_sec + 0.06) : end_sec, s_pad, dur);
        const auto   i0    = std::min(src_pcm.size(), static_cast<std::size_t>(std::floor(s_pad * rate)));
        const auto   i1    = std::min(src_pcm.size(), static_cast<std::size_t>(std::ceil(e_pad * rate)));
        if (i1 <= i0 + 32) return false;
        slice.assign(src_pcm.begin() + static_cast<std::ptrdiff_t>(i0),
                     src_pcm.begin() + static_cast<std::ptrdiff_t>(i1));
        if (src_ref.size() >= i1) {
            ref_slice.assign(src_ref.begin() + static_cast<std::ptrdiff_t>(i0),
                             src_ref.begin() + static_cast<std::ptrdiff_t>(i1));
        }
        m_AcousticStartTime = std::chrono::steady_clock::now();
        m_AcousticOriginSec = s_pad;
        m_AcousticSpanSec   = static_cast<double>(slice.size()) / static_cast<double>(rate);
        m_LastPlayheadSec   = s_pad;
        m_AcousticPaused    = false;
        m_AcousticPausedSec = -1.0;
        m_LiveClockActive   = false;
    }

    const auto apply_edge_fade = [rate](std::vector<float>& buf) {
        if (buf.empty()) return;
        const std::size_t fade = std::min<std::size_t>(buf.size() / 4, static_cast<std::size_t>(0.005 * rate));
        for (std::size_t i = 0; i < fade; ++i) {
            const float w = 0.5f - 0.5f * std::cos(std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(1, fade)));
            buf[i] *= w;
            buf[buf.size() - 1 - i] *= w;
        }
    };
    apply_edge_fade(slice);
    apply_edge_fade(ref_slice);

    m_ReplayGen.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(m_ReplayMutex);
        m_PendingReplayPcm    = std::move(slice);
        m_PendingReplayRefPcm = std::move(ref_slice);
        m_PendingReplayRate   = rate;
        m_HasPendingReplay    = true;
    }
    m_ReplayCv.notify_one();
    return true;
}

void MikuTtsService::PausePlayback() {
    {
        std::lock_guard<std::mutex> lock(m_AcousticMutex);
        if (m_SessionDurSec <= 0.01) return;
        const auto now = std::chrono::steady_clock::now();
        if (!m_AcousticPaused && m_LiveClockActive && m_LiveClockStart != std::chrono::steady_clock::time_point{}) {
            const double cur    = m_LiveClockOrigin + std::max(0.0, std::chrono::duration<double>(now - m_LiveClockStart).count());
            m_AcousticPausedSec = std::clamp(cur, 0.0, std::max(m_SessionDurSec, cur));
        } else if (!m_AcousticPaused && m_AcousticStartTime != std::chrono::steady_clock::time_point{} && m_AcousticSpanSec > 0.01) {
            const double elapsed = std::chrono::duration<double>(now - m_AcousticStartTime).count();
            m_AcousticPausedSec  = std::clamp(m_AcousticOriginSec + std::clamp(elapsed, 0.0, m_AcousticSpanSec), 0.0, m_SessionDurSec);
        } else if (m_AcousticPausedSec < 0.0) {
            m_AcousticPausedSec = (m_LastPlayheadSec >= 0.0) ? std::clamp(m_LastPlayheadSec, 0.0, m_SessionDurSec) : 0.0;
        }
        m_LastPlayheadSec   = m_AcousticPausedSec;
        m_AcousticPaused    = true;
        m_LiveClockActive   = false;
        m_AcousticStartTime = {};
        m_AcousticSpanSec   = 0.0;
    }
    CancelReplay(5.0);
}

bool MikuTtsService::ResumeOrPlay(double range_start_sec, double range_end_sec) {
    double dur       = 0.0;
    bool   paused    = false;
    double paused_at = -1.0;
    {
        std::lock_guard<std::mutex> lock(m_AcousticMutex);
        dur       = m_SessionDurSec;
        paused    = m_AcousticPaused;
        paused_at = m_AcousticPausedSec;
    }
    if (dur <= 0.01) return false;
    const bool has_range = (range_end_sec > range_start_sec + 0.01);
    if (paused && paused_at >= 0.0 && paused_at < dur - 0.04) {
        if (has_range && paused_at >= range_start_sec - 0.05 && paused_at < range_end_sec - 0.03) {
            return ReplayRange(paused_at, range_end_sec, false);
        }
        if (!has_range) return ReplayRange(paused_at, dur, false);
    }
    if (has_range) return ReplayRange(range_start_sec, range_end_sec, true);
    return ReplayRange(0.0, dur, false);
}

void MikuTtsService::SetContinuousClock(bool enabled) {
    std::lock_guard<std::mutex> lock(m_AcousticMutex);
    m_LiveContinuous = enabled;
}

void MikuTtsService::SetReferenceMonitor(bool active) {
    const bool prev = m_RefMonitor.exchange(active, std::memory_order_acq_rel);
    if (prev != active) m_ReplayCv.notify_all();
}

bool MikuTtsService::HasReferenceAudio() const {
    std::lock_guard<std::mutex> lock(m_AcousticMutex);
    return !m_SessionRefPcm.empty() || !m_LatestRefPcm.empty();
}

void MikuTtsService::ClearTimeline() {
    std::lock_guard<std::mutex> lock(m_AcousticMutex);
    m_TimelineClips.clear();
    m_SessionPcm.clear();
    m_SessionRefPcm.clear();
    m_SessionDurSec     = 0.0;
    m_ActiveClipStart   = 0.0;
    m_LatestAcoustic.reset();
    m_AcousticDurSec    = 0.0;
    m_AcousticStartTime = {};
    m_AcousticOriginSec = 0.0;
    m_AcousticSpanSec   = 0.0;
    m_LastPlayheadSec   = -1.0;
    m_AcousticPaused    = false;
    m_AcousticPausedSec = -1.0;
    m_LiveClockActive   = false;
    m_LiveClockStart    = {};
    m_LiveClockOrigin   = 0.0;
    ++m_TimelineRevision;
}

bool MikuTtsService::WaitReady(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(m_Mutex);
    m_InitCv.wait_for(lock, timeout, [this] { return m_InitFinished.load(std::memory_order_acquire); });
    return m_Ready.load(std::memory_order_acquire);
}

auto MikuTtsService::SynthesizeSync(std::string_view ja_text, const std::filesystem::path& save_wav) -> MikuTtsSynthesizedResult {
    MikuTtsSynthesizedResult res;
    if (!WaitReady()) {
        res.error = StatusText();
        return res;
    }

    std::lock_guard<std::mutex> eng_lock(m_EngineMutex);
    const auto                  t0   = std::chrono::steady_clock::now();
    double                      ttfa = -1.0;
    const std::uint32_t         sr   = m_Engine.config().sample_rate ? m_Engine.config().sample_rate : 44100u;
    tts::SynthMetrics           metrics;
    std::vector<tts_plugin_detail::PhraseAcousticSegment> phrase_snaps;
    std::size_t                                           cur_phrase_start_samp = 0;
    bool                                                  has_phrase_start      = false;

    m_Engine.set_viseme_callback([&res, sr, &cur_phrase_start_samp, &has_phrase_start](const std::vector<tts::GuidePhonemeSpan>& spans, double /*dur_ms*/) {
        cur_phrase_start_samp   = res.pcm.size();
        has_phrase_start        = true;
        const double offset_sec = static_cast<double>(cur_phrase_start_samp) / static_cast<double>(sr);
        auto         cues       = SpansToVisemeCues(spans);
        for (auto& c : cues) {
            c.start += offset_sec;
            c.end += offset_sec;
            res.cues.push_back(c);
        }
    });

    m_Engine.set_guide_audio_callback([&res](std::span<const std::int16_t> pcm16, std::uint32_t /*src_sr*/, std::size_t target_samples) {
        auto chunk = tts_plugin_detail::ResampleAndNormalizeGuideChunk(pcm16, target_samples);
        res.ref_pcm.insert(res.ref_pcm.end(), chunk.begin(), chunk.end());
    });

    m_Engine.set_acoustic_callback([&res, sr, &phrase_snaps, &cur_phrase_start_samp, &has_phrase_start](AcousticSnapshot snap) {
        const std::size_t end_samp   = res.pcm.size();
        const std::size_t snap_samp  = static_cast<std::size_t>(std::llround(snap.duration_ms * 0.001 * static_cast<double>(sr)));
        const std::size_t start_samp = has_phrase_start
                                           ? cur_phrase_start_samp
                                           : (end_samp >= snap_samp ? (end_samp - snap_samp) : 0u);
        has_phrase_start = false;
        phrase_snaps.push_back(tts_plugin_detail::PhraseAcousticSegment{
            .start_ms = (static_cast<double>(start_samp) * 1000.0) / static_cast<double>(sr),
            .end_ms   = (static_cast<double>(end_samp) * 1000.0) / static_cast<double>(sr),
            .snap     = std::move(snap),
        });
    });

    const auto on_chunk = [&](std::span<const float> chunk) {
        if (ttfa < 0.0) ttfa = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        res.pcm.insert(res.pcm.end(), chunk.begin(), chunk.end());
    };

    m_Engine.reset();
    std::string line(ja_text);
    if (!line.ends_with('\n')) line.push_back('\n');
    m_Engine.push_text_stream(line, on_chunk, &metrics);
    m_Engine.flush_text_stream(on_chunk, &metrics);

    res.sample_rate    = sr;
    res.voicebank_name = VoicebankName();
    res.gpu_mode       = m_GpuMode.load(std::memory_order_acquire);
    res.ttfa_ms        = ttfa >= 0.0 ? ttfa : 0.0;
    res.duration_sec   = res.sample_rate > 0 ? (static_cast<double>(res.pcm.size()) / static_cast<double>(res.sample_rate)) : 0.0;
    res.ok             = !res.pcm.empty();

    if (res.ok) {
        if (!res.ref_pcm.empty() && res.ref_pcm.size() != res.pcm.size()) {
            res.ref_pcm.resize(res.pcm.size(), 0.0f);
        }
        auto merged   = tts_plugin_detail::MergePhraseAcousticSnapshots(phrase_snaps, res.pcm, res.sample_rate, ja_text);
        res.acoustics = std::make_shared<const AcousticSnapshot>(merged);
        PublishAcousticSnapshot(std::move(merged), &res.pcm, res.sample_rate, ja_text, {}, {},
                                res.ref_pcm.empty() ? nullptr : &res.ref_pcm);
    }

    if (res.ok && !save_wav.empty()) {
        if (!tts::write_wav_mono_16(save_wav, res.pcm, res.sample_rate)) {
            res.ok    = false;
            res.error = "Failed to write WAV: " + save_wav.string();
        }
    }
    return res;
}

auto MikuTtsService::StatusText() const -> std::string {
    std::lock_guard<std::mutex> lock(m_StatusMutex);
    return m_Status;
}

auto MikuTtsService::VoicebankName() const -> std::string {
    std::lock_guard<std::mutex> lock(m_StatusMutex);
    return m_VoicebankName;
}

auto MikuTtsService::PollSpeechEvents() -> std::vector<MikuTtsSpeechEvent> {
    std::lock_guard<std::mutex> lock(m_EventMutex);
    std::vector<MikuTtsSpeechEvent> out;
    out.swap(m_Events);
    return out;
}

}  // namespace hitagi::examples::miku
