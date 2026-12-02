export module audio:device;

import std;
#if defined(__ANDROID__)
import interop.android;
#else
import interop.sdl;
#endif
import :types;

export namespace hitagi::audio {

// Lock-free SPSC float32 streaming audio source backed by SDL3 AudioStream (or headless pull buffer).
// Supports cross-platform automatic sample-rate/channel conversion and click-free fade-out barge-in.
class AudioStream final {
public:
    AudioStream(AudioStreamDesc desc, bool headless, float master_gain);
    ~AudioStream();

    AudioStream(const AudioStream&)            = delete;
    AudioStream& operator=(const AudioStream&) = delete;

    // Push interleaved float32 samples into the lock-free ring buffer (blocks briefly only if buffer is full).
    void PushPcm(std::span<const float> samples);

    // Click-free instant barge-in: fades active signal linearly to 0 over fade_out_ms and drops ONLY
    // samples queued before Flush(), preserving any new audio pushed immediately after.
    void Flush(double fade_out_ms = 10.0);

    // Wait until queued samples finish playing out (no-op in headless mode).
    void Drain();

    // Deterministic pull helper (used by SDL3 callback and headless unit tests).
    // Returns number of interleaved float samples written (always fills out.size(), zero-padding on underrun).
    auto PullSamples(std::span<float> out) -> std::size_t;

    void SetGain(float gain) noexcept;
    void SetMasterGain(float master_gain) noexcept;
    [[nodiscard]] auto Gain() const noexcept -> float { return m_Gain.load(std::memory_order_acquire); }
    [[nodiscard]] auto SampleRate() const noexcept -> std::uint32_t { return m_Desc.sample_rate; }
    [[nodiscard]] auto Channels() const noexcept -> std::uint16_t { return m_Desc.channels; }
    [[nodiscard]] auto QueuedSamples() const noexcept -> std::size_t;
    [[nodiscard]] auto BufferedMs() const noexcept -> double;
    [[nodiscard]] bool IsActive() const noexcept { return m_Active.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsHeadless() const noexcept { return m_Headless; }

private:
#if defined(__ANDROID__)
    static auto AAudioFeedCallback(interop::android::AAudioStream* stream, void* userdata, void* audio_data, std::int32_t num_frames) -> interop::android::aaudio_data_callback_result_t;
#else
    static void SdlFeedCallback(void* userdata, SDL_AudioStream* stream, int additional_amount, int total_amount);
#endif
    auto        AvailableRead() const noexcept -> std::size_t;
    auto        AvailableWrite() const noexcept -> std::size_t;
    bool        PopOne(float& out) noexcept;

    AudioStreamDesc          m_Desc{};
    bool                     m_Headless  = false;
    std::size_t              m_RingMask  = 0;
    std::vector<float>       m_Ring;
    std::atomic<std::size_t> m_WritePos{0};
    std::atomic<std::size_t> m_ReadPos{0};
    std::atomic<std::size_t> m_FlushTargetPos{0};
    std::atomic<bool>        m_FlushRequested{false};
    std::atomic<int>         m_FlushFadeSamples{0};
    std::atomic<bool>        m_Active{false};
    std::atomic<float>       m_Gain{1.0f};
    std::atomic<float>       m_MasterGain{1.0f};

    // Audio-thread-only smooth fade state.
    int                m_FadeRem   = 0;
    int                m_FadeTotal = 1;
    std::vector<float> m_LastFrame;
    std::vector<float> m_CallbackScratch;
#if defined(__ANDROID__)
    interop::android::AAudioStream* m_AAudioStream    = nullptr;
    std::uint16_t                   m_ActualChannels  = 1;
#else
    SDL_AudioStream* m_SdlStream = nullptr;
#endif
};

// Engine audio device resource managing SDL3 audio initialization and active streams.
class AudioDevice final {
public:
    explicit AudioDevice(AudioDeviceConfig config = {});
    ~AudioDevice();

    AudioDevice(const AudioDevice&)            = delete;
    AudioDevice& operator=(const AudioDevice&) = delete;

    [[nodiscard]] auto CreateStream(AudioStreamDesc desc = {}) -> std::shared_ptr<AudioStream>;
    void               SetMasterGain(float gain) noexcept;
    [[nodiscard]] auto MasterGain() const noexcept -> float { return m_MasterGain.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsHeadless() const noexcept { return m_Headless; }
    [[nodiscard]] bool IsReady() const noexcept { return m_Ready; }

private:
    AudioDeviceConfig                        m_Config{};
    bool                                     m_Headless      = false;
    bool                                     m_Ready         = false;
    bool                                     m_SdlAudioOwned = false;
    std::atomic<float>                       m_MasterGain{1.0f};
    std::mutex                               m_StreamsMutex;
    std::vector<std::weak_ptr<AudioStream>>  m_Streams;
};

}  // namespace hitagi::audio

namespace hitagi::audio {

namespace detail {

inline auto NormalizePow2(std::size_t n) noexcept -> std::size_t {
    if (n < 1024) return 1024;
    if ((n & (n - 1)) == 0) return n;
    std::size_t p = 1024;
    while (p < n && p < (std::size_t{1} << 24)) p <<= 1;
    return p;
}

}  // namespace detail

AudioStream::AudioStream(AudioStreamDesc desc, bool headless, float master_gain)
    : m_Desc(desc),
      m_Headless(headless),
      m_Gain(std::clamp(desc.gain, 0.0f, 4.0f)),
      m_MasterGain(std::clamp(master_gain, 0.0f, 4.0f)) {
    if (m_Desc.sample_rate == 0) m_Desc.sample_rate = 44100;
    if (m_Desc.channels == 0) m_Desc.channels = 1;
    const std::size_t cap = detail::NormalizePow2(m_Desc.ring_capacity_pow2);
    m_RingMask            = cap - 1;
    m_Ring.assign(cap, 0.0f);
    m_LastFrame.assign(m_Desc.channels, 0.0f);

    if (m_Headless) {
        m_Active.store(true, std::memory_order_release);
        return;
    }

#if defined(__ANDROID__)
    namespace aa = interop::android;
    const auto try_open = [&](auto perf_mode) -> aa::aaudio_result_t {
        aa::AAudioStreamBuilder* builder = nullptr;
        const auto               cb_rc   = aa::AAudio_createStreamBuilder(&builder);
        if (cb_rc != aa::kAAudioOk || !builder) return cb_rc;
        aa::AAudioStreamBuilder_setDirection(builder, aa::kAAudioDirectionOutput);
        aa::AAudioStreamBuilder_setSharingMode(builder, aa::kAAudioSharingShared);
        aa::AAudioStreamBuilder_setUsage(builder, aa::kAAudioUsageMedia);
        aa::AAudioStreamBuilder_setSampleRate(builder, static_cast<std::int32_t>(m_Desc.sample_rate));
        aa::AAudioStreamBuilder_setChannelCount(builder, static_cast<std::int32_t>(m_Desc.channels));
        aa::AAudioStreamBuilder_setFormat(builder, aa::kAAudioFormatFloat);
        aa::AAudioStreamBuilder_setPerformanceMode(builder, perf_mode);
        aa::AAudioStreamBuilder_setDataCallback(builder, &AudioStream::AAudioFeedCallback, this);
        const auto rc = aa::AAudioStreamBuilder_openStream(builder, &m_AAudioStream);
        aa::AAudioStreamBuilder_delete(builder);
        if (rc != aa::kAAudioOk) m_AAudioStream = nullptr;
        return rc;
    };

    auto open_rc = try_open(aa::kAAudioPerfLowLatency);
    if (open_rc != aa::kAAudioOk || !m_AAudioStream) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "AAudio LOW_LATENCY open failed (%s), retrying PERF_NONE", aa::AAudio_convertResultToText(open_rc));
        aa::log_warn("HitagiAudio", buf);
        open_rc = try_open(aa::kAAudioPerfNone);
    }
    if (open_rc != aa::kAAudioOk || !m_AAudioStream) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "AAudio openStream failed: %s", aa::AAudio_convertResultToText(open_rc));
        aa::log_error("HitagiAudio", buf);
        m_AAudioStream = nullptr;
        return;
    }
    const auto actual_rate  = aa::AAudioStream_getSampleRate(m_AAudioStream);
    const auto actual_ch    = std::max<std::int32_t>(1, aa::AAudioStream_getChannelCount(m_AAudioStream));
    const auto actual_perf  = aa::AAudioStream_getPerformanceMode(m_AAudioStream);
    const auto burst_frames = aa::AAudioStream_getFramesPerBurst(m_AAudioStream);
    m_ActualChannels        = static_cast<std::uint16_t>(actual_ch);
    const auto start_rc     = aa::AAudioStream_requestStart(m_AAudioStream);
    if (start_rc != aa::kAAudioOk) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "AAudio requestStart failed: %s", aa::AAudio_convertResultToText(start_rc));
        aa::log_error("HitagiAudio", buf);
        aa::AAudioStream_close(m_AAudioStream);
        m_AAudioStream = nullptr;
        return;
    }
    {
        char buf[192];
        std::snprintf(buf, sizeof(buf), "AAudio started: req=%uHz/%uch actual=%dHz/%dch perf=%d burst=%d",
                      m_Desc.sample_rate, static_cast<unsigned>(m_Desc.channels),
                      static_cast<int>(actual_rate), static_cast<int>(actual_ch),
                      static_cast<int>(actual_perf), static_cast<int>(burst_frames));
        aa::log_info("HitagiAudio", buf);
    }
    m_Active.store(true, std::memory_order_release);
#else
    SDL_AudioSpec src_spec{};
    src_spec.format   = SDL_AUDIO_F32;
    src_spec.channels = static_cast<int>(m_Desc.channels);
    src_spec.freq     = static_cast<int>(m_Desc.sample_rate);

    m_SdlStream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
        &src_spec,
        &AudioStream::SdlFeedCallback,
        this);
    if (!m_SdlStream) return;

    if (!SDL_ResumeAudioStreamDevice(m_SdlStream)) {
        SDL_DestroyAudioStream(m_SdlStream);
        m_SdlStream = nullptr;
        return;
    }
    m_Active.store(true, std::memory_order_release);
#endif
}

AudioStream::~AudioStream() {
    m_Active.store(false, std::memory_order_release);
#if defined(__ANDROID__)
    if (m_AAudioStream) {
        interop::android::AAudioStream_requestStop(m_AAudioStream);
        interop::android::AAudioStream_close(m_AAudioStream);
        m_AAudioStream = nullptr;
    }
#else
    if (m_SdlStream) {
        SDL_PauseAudioStreamDevice(m_SdlStream);
        SDL_DestroyAudioStream(m_SdlStream);
        m_SdlStream = nullptr;
    }
#endif
}

auto AudioStream::AvailableRead() const noexcept -> std::size_t {
    return m_WritePos.load(std::memory_order_acquire) - m_ReadPos.load(std::memory_order_acquire);
}

auto AudioStream::AvailableWrite() const noexcept -> std::size_t {
    return m_RingMask - AvailableRead();
}

bool AudioStream::PopOne(float& out) noexcept {
    const std::size_t r = m_ReadPos.load(std::memory_order_relaxed);
    const std::size_t w = m_WritePos.load(std::memory_order_acquire);
    if (r == w) return false;
    out = m_Ring[r & m_RingMask];
    m_ReadPos.store(r + 1, std::memory_order_release);
    return true;
}

void AudioStream::PushPcm(std::span<const float> samples) {
    if (samples.empty() || !m_Active.load(std::memory_order_acquire)) return;
    std::size_t idx = 0;
    while (idx < samples.size() && m_Active.load(std::memory_order_acquire)) {
        const std::size_t space = AvailableWrite();
        if (space == 0) {
            if (m_Headless) break;  // Never deadlock in headless mode if nobody pulls.
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
            continue;
        }
        const std::size_t n = std::min(space, samples.size() - idx);
        const std::size_t w = m_WritePos.load(std::memory_order_relaxed);
        for (std::size_t i = 0; i < n; ++i) {
            m_Ring[(w + i) & m_RingMask] = samples[idx + i];
        }
        m_WritePos.store(w + n, std::memory_order_release);
        idx += n;
    }
}

void AudioStream::Flush(double fade_out_ms) {
    const int fade_frames = std::max(1, static_cast<int>(std::llround(std::clamp(fade_out_ms, 0.5, 100.0) * 0.001 * m_Desc.sample_rate)));
    m_FlushFadeSamples.store(fade_frames, std::memory_order_release);
    m_FlushTargetPos.store(m_WritePos.load(std::memory_order_acquire), std::memory_order_release);
    m_FlushRequested.store(true, std::memory_order_release);
#if !defined(__ANDROID__)
    if (m_SdlStream) {
        // Drop any already-buffered audio inside SDL3's resampler queue so barge-in is immediate (~10 ms).
        SDL_ClearAudioStream(m_SdlStream);
    }
#endif
}

void AudioStream::Drain() {
    if (m_Headless || !m_Active.load(std::memory_order_acquire)) return;
    while (m_Active.load(std::memory_order_acquire) && AvailableRead() > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
}

auto AudioStream::PullSamples(std::span<float> out) -> std::size_t {
    const std::size_t ch     = std::max<std::size_t>(1, m_Desc.channels);
    const std::size_t frames = out.size() / ch;
    const float       gain   = m_Gain.load(std::memory_order_relaxed) * m_MasterGain.load(std::memory_order_relaxed);

    if (m_FlushRequested.exchange(false, std::memory_order_acq_rel)) {
        m_FadeTotal = std::max(1, m_FlushFadeSamples.load(std::memory_order_acquire));
        m_FadeRem   = m_FadeTotal;
    }

    for (std::size_t f = 0; f < frames; ++f) {
        if (m_FadeRem > 0) {
            const float g = static_cast<float>(m_FadeRem) / static_cast<float>(m_FadeTotal);
            for (std::size_t c = 0; c < ch; ++c) {
                out[f * ch + c] = m_LastFrame[c] * g;
            }
            --m_FadeRem;
            if (m_FadeRem == 0) {
                const std::size_t target = m_FlushTargetPos.load(std::memory_order_acquire);
                const std::size_t cur_r  = m_ReadPos.load(std::memory_order_relaxed);
                if (target > cur_r) m_ReadPos.store(target, std::memory_order_release);
                std::ranges::fill(m_LastFrame, 0.0f);
            }
            continue;
        }

        const bool have_frame = AvailableRead() >= ch;
        for (std::size_t c = 0; c < ch; ++c) {
            float s = 0.0f;
            if (have_frame && PopOne(s)) {
                s              *= gain;
                m_LastFrame[c]  = s;
            } else {
                // Gentle decay on underrun to avoid any DC pop.
                m_LastFrame[c] *= 0.92f;
                s               = m_LastFrame[c];
            }
            out[f * ch + c] = std::clamp(s, -1.0f, 1.0f);
        }
    }
    return frames * ch;
}

#if defined(__ANDROID__)
auto AudioStream::AAudioFeedCallback(interop::android::AAudioStream*, void* userdata, void* audio_data, std::int32_t num_frames) -> interop::android::aaudio_data_callback_result_t {
    auto* self = static_cast<AudioStream*>(userdata);
    if (!self || !audio_data || num_frames <= 0) return interop::android::kAAudioCallbackContinue;
    const std::size_t src_ch = std::max<std::size_t>(1, self->m_Desc.channels);
    const std::size_t dst_ch = std::max<std::size_t>(1, self->m_ActualChannels);
    auto*             out    = static_cast<float*>(audio_data);
    if (src_ch == dst_ch) {
        self->PullSamples(std::span<float>(out, static_cast<std::size_t>(num_frames) * dst_ch));
    } else {
        const std::size_t src_total = static_cast<std::size_t>(num_frames) * src_ch;
        if (self->m_CallbackScratch.size() < src_total) self->m_CallbackScratch.resize(src_total);
        self->PullSamples(std::span<float>(self->m_CallbackScratch.data(), src_total));
        for (std::int32_t f = 0; f < num_frames; ++f) {
            const float* src = self->m_CallbackScratch.data() + static_cast<std::size_t>(f) * src_ch;
            float*       dst = out + static_cast<std::size_t>(f) * dst_ch;
            for (std::size_t c = 0; c < dst_ch; ++c) dst[c] = src[c < src_ch ? c : (src_ch - 1)];
        }
    }
    return interop::android::kAAudioCallbackContinue;
}
#else
void AudioStream::SdlFeedCallback(void* userdata, SDL_AudioStream* stream, int additional_amount, int) {
    auto* self = static_cast<AudioStream*>(userdata);
    if (!self || additional_amount <= 0) return;

    const std::size_t ch            = std::max<std::size_t>(1, self->m_Desc.channels);
    const std::size_t float_samples = static_cast<std::size_t>(additional_amount) / sizeof(float);
    const std::size_t aligned       = (float_samples / ch) * ch;
    if (aligned == 0) return;

    self->m_CallbackScratch.resize(aligned);
    const std::size_t produced = self->PullSamples(self->m_CallbackScratch);
    if (produced > 0) {
        SDL_PutAudioStreamData(stream, self->m_CallbackScratch.data(), static_cast<int>(produced * sizeof(float)));
    }
}
#endif

void AudioStream::SetGain(float gain) noexcept {
    m_Gain.store(std::clamp(gain, 0.0f, 4.0f), std::memory_order_release);
}

void AudioStream::SetMasterGain(float master_gain) noexcept {
    m_MasterGain.store(std::clamp(master_gain, 0.0f, 4.0f), std::memory_order_release);
}

auto AudioStream::QueuedSamples() const noexcept -> std::size_t {
    return AvailableRead();
}

auto AudioStream::BufferedMs() const noexcept -> double {
    const double denom = static_cast<double>(m_Desc.sample_rate) * static_cast<double>(std::max<std::uint16_t>(1, m_Desc.channels));
    return denom > 0.0 ? (static_cast<double>(AvailableRead()) * 1000.0 / denom) : 0.0;
}

AudioDevice::AudioDevice(AudioDeviceConfig config)
    : m_Config(config), m_Headless(config.headless), m_MasterGain(std::clamp(config.master_gain, 0.0f, 4.0f)) {
    if (m_Headless) {
        m_Ready = true;
        return;
    }
#if defined(__ANDROID__)
    m_Ready = true;
#else
    if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            m_SdlAudioOwned = true;
            m_Ready         = true;
        } else {
            // Fall back cleanly to headless mode if machine has no audio output driver.
            m_Headless = true;
            m_Ready    = true;
        }
    } else {
        m_Ready = true;
    }
#endif
}

AudioDevice::~AudioDevice() {
    {
        std::lock_guard<std::mutex> lock(m_StreamsMutex);
        m_Streams.clear();
    }
#if !defined(__ANDROID__)
    if (m_SdlAudioOwned) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
#endif
}

auto AudioDevice::CreateStream(AudioStreamDesc desc) -> std::shared_ptr<AudioStream> {
    auto stream = std::make_shared<AudioStream>(desc, m_Headless, m_MasterGain.load(std::memory_order_acquire));
    std::lock_guard<std::mutex> lock(m_StreamsMutex);
    m_Streams.push_back(stream);
    return stream;
}

void AudioDevice::SetMasterGain(float gain) noexcept {
    const float clamped = std::clamp(gain, 0.0f, 4.0f);
    m_MasterGain.store(clamped, std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_StreamsMutex);
    for (auto it = m_Streams.begin(); it != m_Streams.end();) {
        if (auto sp = it->lock()) {
            sp->SetMasterGain(clamped);
            ++it;
        } else {
            it = m_Streams.erase(it);
        }
    }
}

}  // namespace hitagi::audio
