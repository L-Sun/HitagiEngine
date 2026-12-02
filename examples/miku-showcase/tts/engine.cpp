export module miku_showcase:tts_engine;

import std;
import :tts_types;
import :tts_guide;
import :tts_neural_vc;

export namespace hitagi::examples::miku::tts {

class StreamingTtsEngine {
public:
    using AudioChunkCallback       = std::function<void(std::span<const float>)>;
    using VisemeSpanCallback       = std::function<void(const std::vector<GuidePhonemeSpan>&, double total_duration_ms)>;
    using AcousticSnapshotCallback = std::function<void(AcousticSnapshot)>;
    using GuideAudioCallback       = std::function<void(std::span<const std::int16_t> pcm16, std::uint32_t sample_rate, std::size_t target_samples)>;

    StreamingTtsEngine()  = default;
    ~StreamingTtsEngine() = default;

    void attach_engines(
        const VoicevoxGuideEngine* guide,
        const VoicevoxGuideConfig& guide_cfg,
        const NeuralVcEngine*      neural_vc,
        const SynthConfig&         cfg = {}) {
        guide_     = guide;
        guide_cfg_ = guide_cfg;
        neural_vc_ = neural_vc;
        cfg_       = cfg;
    }

    void set_viseme_callback(VisemeSpanCallback cb) { viseme_cb_ = std::move(cb); }
    void set_acoustic_callback(AcousticSnapshotCallback cb) { acoustic_cb_ = std::move(cb); }
    void set_guide_audio_callback(GuideAudioCallback cb) { guide_audio_cb_ = std::move(cb); }

    void push_text_stream(std::string_view utf8_chunk, const AudioChunkCallback& on_chunk, SynthMetrics* metrics = nullptr);
    void flush_text_stream(const AudioChunkCallback& on_chunk, SynthMetrics* metrics = nullptr);
    [[nodiscard]] auto synthesize_text(std::string_view utf8_text, SynthMetrics* metrics = nullptr) -> std::vector<float>;

    void cancel() noexcept { cancel_flag_.store(true, std::memory_order_relaxed); }
    void reset() {
        cancel_flag_.store(false, std::memory_order_relaxed);
        chunker_.reset();
    }

    [[nodiscard]] auto config() noexcept -> SynthConfig& { return cfg_; }
    [[nodiscard]] auto config() const noexcept -> const SynthConfig& { return cfg_; }

private:
    void synthesize_streaming_phrase(const std::string& phrase, const AudioChunkCallback& on_chunk, SynthMetrics* metrics);

    StreamingTextChunker       chunker_;
    SynthConfig                cfg_{};
    const VoicevoxGuideEngine* guide_     = nullptr;
    VoicevoxGuideConfig        guide_cfg_{};
    const NeuralVcEngine*      neural_vc_ = nullptr;
    VisemeSpanCallback         viseme_cb_;
    AcousticSnapshotCallback   acoustic_cb_;
    GuideAudioCallback         guide_audio_cb_;
    std::atomic<std::uint64_t> snapshot_seq_{1};
    std::atomic<bool>          cancel_flag_{false};
};

}  // namespace hitagi::examples::miku::tts

namespace hitagi::examples::miku::tts {

void StreamingTtsEngine::synthesize_streaming_phrase(
    const std::string&        phrase,
    const AudioChunkCallback& on_chunk,
    SynthMetrics*             metrics) {
    if (cancel_flag_.load(std::memory_order_relaxed)) return;
    if (!guide_ || !guide_->is_ready() || !neural_vc_ || !neural_vc_->is_ready()) return;

    const auto has_speakable_text = [](std::string_view sv) {
        std::string s(sv);
        static constexpr std::array<std::string_view, 24> kPunct = {
            "。", "、", "！", "？", "，", "…", "「", "」", "『", "』", "（", "）",
            "　", " ", "\t", "\r", "\n", "!", "?", ".", ",", "-", "~", "〜",
        };
        for (const auto p : kPunct) {
            std::size_t pos = 0;
            while ((pos = s.find(p, pos)) != std::string::npos) s.erase(pos, p.size());
        }
        return !s.empty();
    };
    if (!has_speakable_text(phrase)) return;

    const auto          phrase_t0 = std::chrono::steady_clock::now();
    const std::uint32_t fs        = cfg_.sample_rate ? cfg_.sample_rate : 44100u;

    GuideProsodyTrack track;
    std::string       gerr;
    if (!guide_->generate_phrase_track(phrase, guide_cfg_, track, gerr) || track.guide_pcm.empty()) {
        return;
    }
    if (metrics) metrics->frontend_ms += track.guide_synth_ms;
    if (cancel_flag_.load(std::memory_order_relaxed)) return;

    const bool add_tail_pause =
        phrase.ends_with("。") || phrase.ends_with("！") || phrase.ends_with("？") ||
        phrase.ends_with("!") || phrase.ends_with("?");
    if (viseme_cb_) {
        viseme_cb_(track.spans, track.total_duration_ms + (add_tail_pause ? 150.0 : 0.0));
    }

    std::vector<float> full_pcm;
    NeuralVcMetrics    nm{};
    std::string        nerr;
    if (!neural_vc_->convert(
            track.guide_pcm, track.guide_sample_rate, fs,
            cfg_.pitch_shift_semitones, cfg_.master_gain,
            full_pcm, &nm, nerr) ||
        full_pcm.empty()) {
        return;
    }

    const double ttfa_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - phrase_t0).count();
    if (on_chunk) {
        constexpr std::size_t kChunk = 1024;
        for (std::size_t off = 0; off < full_pcm.size(); off += kChunk) {
            if (cancel_flag_.load(std::memory_order_relaxed)) break;
            const std::size_t n = std::min(kChunk, full_pcm.size() - off);
            on_chunk(std::span<const float>(full_pcm.data() + off, n));
        }
    }
    if (metrics) {
        metrics->synth_ms += nm.total_ms;
        metrics->audio_duration_ms += static_cast<double>(full_pcm.size()) * 1000.0 / static_cast<double>(fs);
    }
    if (guide_audio_cb_ && !cancel_flag_.load(std::memory_order_relaxed)) {
        guide_audio_cb_(track.guide_pcm, track.guide_sample_rate, full_pcm.size());
    }
    if (acoustic_cb_ && !cancel_flag_.load(std::memory_order_relaxed)) {
        const auto sid = snapshot_seq_.fetch_add(1, std::memory_order_relaxed);
        acoustic_cb_(BuildAcousticSnapshot(
            sid, phrase, neural_vc_->model_name(),
            full_pcm, fs, nm.f0_100hz, &track, nm.total_ms, ttfa_ms));
    }

    if (!cancel_flag_.load(std::memory_order_relaxed) && on_chunk && add_tail_pause) {
        const std::vector<float> sil(static_cast<std::size_t>(0.15 * static_cast<double>(fs)), 0.0f);
        on_chunk(sil);
        if (guide_audio_cb_) guide_audio_cb_({}, track.guide_sample_rate, sil.size());
        if (metrics) metrics->audio_duration_ms += 150.0;
    }
}

void StreamingTtsEngine::push_text_stream(std::string_view utf8_chunk, const AudioChunkCallback& on_chunk, SynthMetrics* metrics) {
    chunker_.push(utf8_chunk);
    for (const auto& phrase : chunker_.pop_ready_phrases()) {
        if (cancel_flag_.load(std::memory_order_relaxed)) break;
        synthesize_streaming_phrase(phrase, on_chunk, metrics);
    }
}

void StreamingTtsEngine::flush_text_stream(const AudioChunkCallback& on_chunk, SynthMetrics* metrics) {
    for (const auto& phrase : chunker_.flush()) {
        if (cancel_flag_.load(std::memory_order_relaxed)) break;
        synthesize_streaming_phrase(phrase, on_chunk, metrics);
    }
}

auto StreamingTtsEngine::synthesize_text(std::string_view utf8_text, SynthMetrics* metrics) -> std::vector<float> {
    reset();
    std::vector<float> pcm;
    const auto         t0  = std::chrono::steady_clock::now();
    bool               got = false;
    const auto         cb  = [&](std::span<const float> chunk) {
        if (!got) {
            got = true;
            if (metrics) {
                metrics->first_chunk_latency_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            }
        }
        pcm.insert(pcm.end(), chunk.begin(), chunk.end());
    };
    push_text_stream(utf8_text, cb, metrics);
    flush_text_stream(cb, metrics);
    return pcm;
}

}  // namespace hitagi::examples::miku::tts
