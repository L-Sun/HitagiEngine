export module miku_showcase:cs_client;

import std;
import audio;
import miku_net.interop;
import :expression;
import :cs_protocol;

export namespace hitagi::examples::miku {

struct CsRemoteSpeechEvent {
    EmotionPreset            emotion      = EmotionPreset::Happy;
    double                   duration_sec = 0.0;
    double                   ttfa_ms      = 0.0;
    std::string              take_id;
    std::string              ja_text;
    std::string              zh_text;
    std::vector<SyllableCue> cues;
};

struct CsLatestTakeMeta {
    bool        valid        = false;
    std::string take_id;
    std::string ja_text;
    std::string zh_text;
    std::string style;
    std::string backend;
    double      duration_sec = 0.0;
};

inline void SetAndroidJavaVm(void* java_vm) noexcept {
    net_interop::SetAndroidJavaVm(java_vm);
}

inline void SetAndroidActivity(void* java_vm, void* activity_obj) noexcept {
    net_interop::SetAndroidActivity(java_vm, activity_obj);
}

class MikuCsClient final {
public:
    MikuCsClient() = default;
    ~MikuCsClient();

    MikuCsClient(const MikuCsClient&)            = delete;
    MikuCsClient& operator=(const MikuCsClient&) = delete;

    void Configure(audio::AudioDevice* audio_device, std::string host, std::uint16_t port = 18392,
                   std::string auth_token = {}, std::string cloudflare_host = {});
    void SetEndpoint(std::string host, std::uint16_t port = 18392);
    void SetAuthToken(std::string auth_token);
    void SetCloudflareHost(std::string cf_host);
    void Stop();

    void CheckHealthAsync();
    void SendChatAsync(std::string user_prompt);
    void SpeakRemoteAsync(std::string ja_text, EmotionPreset emotion = EmotionPreset::Happy, std::string zh_text = {});
    void SetStyleAsync(std::string style);
    void SetBackendAsync(std::string backend);
    void SendIssueReportAsync(AcousticIssueReport report);
    bool ReplayRange(double start_sec, double end_sec, bool pad_edges = true);
    void PausePlayback();
    bool ResumeOrPlay(double range_start_sec, double range_end_sec);
    void SetContinuousClock(bool enabled);
    void SetReferenceMonitor(bool active);
    [[nodiscard]] bool IsReferenceMonitor() const noexcept { return m_RefMonitor.load(std::memory_order_acquire); }
    [[nodiscard]] bool HasReferenceAudio() const;
    void ClearTimeline();
    void Interrupt();

    [[nodiscard]] bool IsEnabled() const noexcept { return m_Enabled.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsConnected() const noexcept { return m_Connected.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsBusy() const noexcept { return m_Busy.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsPlaying() const;
    [[nodiscard]] bool IsPaused() const;
    [[nodiscard]] auto EndpointText() const -> std::string;
    [[nodiscard]] auto CloudflareHost() const -> std::string;
    [[nodiscard]] auto StatusText() const -> std::string;
    [[nodiscard]] auto StyleText() const -> std::string;
    [[nodiscard]] auto BackendText() const -> std::string;
    [[nodiscard]] auto ReportStatusText() const -> std::string;
    [[nodiscard]] auto LatestAcousticSnapshot() const -> std::shared_ptr<const AcousticSnapshot>;
    [[nodiscard]] auto TimelineSnapshot() const -> TimelineState;
    [[nodiscard]] auto AcousticPlayheadNorm() const -> float;
    [[nodiscard]] auto LatestTakeMeta() const -> CsLatestTakeMeta;
    [[nodiscard]] auto PollEvents() -> std::vector<CsRemoteSpeechEvent>;

private:
    struct Request {
        enum struct Kind : std::uint8_t { Health, Chat, Tts, Style, Backend, Report };
        Kind          kind = Kind::Health;
        std::string   text;
        std::string   extra;
        EmotionPreset emotion = EmotionPreset::Happy;
        std::uint64_t gen     = 0;
    };

    struct HttpReply {
        int                    status = 0;
        std::vector<std::byte> body;
        std::string            error;
    };

    void WorkerLoop();
    void PlaybackLoop();
    void EnqueuePlayback(std::vector<float> pcm, std::vector<float> ref_pcm, std::uint32_t sample_rate, bool flush_first);
    void CancelPlayback(double fade_out_ms = 5.0);
    auto DoHttp(std::string_view method, std::string_view path, std::string_view content_type,
                std::span<const std::byte> body, int timeout_ms) -> HttpReply;
    void PlaySegments(const std::vector<CsSpeechSegment>& segments, std::uint64_t gen);

    audio::AudioDevice*                 m_AudioDevice = nullptr;
    std::shared_ptr<audio::AudioStream> m_AudioStream;
    std::uint32_t                       m_StreamRate  = 0;

    // Dedicated non-blocking background audio feeder (prevents AudioStream::PushPcm from ever blocking the UI thread!)
    struct PendingAudioChunk {
        std::vector<float> pcm;
        std::vector<float> ref_pcm;
        std::uint32_t      sample_rate = 44100;
        bool               flush_first = false;
    };
    std::mutex                    m_PlaybackMutex;
    std::condition_variable       m_PlaybackCv;
    std::deque<PendingAudioChunk> m_PlaybackQueue;
    std::atomic<bool>             m_RefMonitor{false};
    std::atomic<std::uint64_t>    m_PlaybackGen{0};
    std::thread                   m_PlaybackThread;

    mutable std::mutex               m_Mutex;
    std::condition_variable          m_Cv;
    std::string                      m_Host         = "127.0.0.1";
    std::uint16_t                    m_Port         = 18392;
    bool                             m_UseTls       = false;
    std::string                      m_AuthToken;
    std::string                      m_CloudflareHost;
    std::string                      m_Status       = "Disconnected";
    std::string                      m_Style        = "original";
    std::string                      m_Backend      = "neural";
    std::string                      m_ReportStatus;
    std::deque<Request>              m_Queue;
    std::vector<CsRemoteSpeechEvent> m_Events;

    // Continuous multi-clip session cached client-side for acoustic timeline, range replay, and issue reports.
    mutable std::mutex                      m_TakeMutex;
    std::shared_ptr<const AcousticSnapshot> m_LatestAcoustic;
    std::vector<TimelineClip>               m_TimelineClips;
    std::uint64_t                           m_TimelineRevision = 0;
    std::uint64_t                           m_NextClipId       = 0;
    std::vector<float>                      m_SessionPcm;
    std::vector<float>                      m_SessionRefPcm;
    std::uint32_t                           m_SessionSampleRate = 44100;
    double                                  m_SessionDurSec     = 0.0;
    std::string                             m_LatestTakeId;
    std::string                             m_LatestJaText;
    std::string                             m_LatestZhText;
    double                                  m_LatestClipStartSec = 0.0;
    double                                  m_LatestDurSec       = 0.0;
    std::chrono::steady_clock::time_point   m_PlayStartTime{};
    double                                  m_PlayOriginSec   = 0.0;
    double                                  m_PlaySpanSec     = 0.0;
    double                                  m_LastPlayheadSec = -1.0;
    bool                                    m_PlayPaused      = false;
    double                                  m_PausedSec       = -1.0;
    bool                                    m_LiveContinuous  = false;
    bool                                    m_LiveClockActive = false;
    std::chrono::steady_clock::time_point   m_LiveClockStart{};
    double                                  m_LiveClockOrigin = 0.0;

    std::atomic<bool>          m_Enabled{false};
    std::atomic<bool>          m_Connected{false};
    std::atomic<bool>          m_Busy{false};
    std::atomic<bool>          m_Stop{false};
    std::atomic<std::uint64_t> m_Generation{0};
    std::thread                m_Worker;
};

}  // namespace hitagi::examples::miku

namespace hitagi::examples::miku {

namespace cs_client_detail {

inline void NormalizeEndpoint(std::string& host, std::uint16_t& port, bool& use_tls) {
    while (!host.empty() && (host.front() == ' ' || host.front() == '\t')) host.erase(host.begin());
    while (!host.empty() && (host.back() == ' ' || host.back() == '\t' || host.back() == '\r' || host.back() == '\n' || host.back() == '/'))
        host.pop_back();
    use_tls = false;
    if (host.starts_with("https://")) {
        host.erase(0, 8);
        use_tls = true;
        if (port == 0 || port == 18392) port = 443;
    } else if (host.starts_with("http://")) {
        host.erase(0, 7);
        use_tls = false;
        if (port == 0) port = 18392;
    }
    if (const auto slash = host.find('/'); slash != std::string::npos) {
        host.resize(slash);
    }
    if (const auto colon = host.rfind(':'); colon != std::string::npos && host.find(']') == std::string::npos) {
        try {
            port = static_cast<std::uint16_t>(std::stoi(host.substr(colon + 1)));
            host.resize(colon);
        } catch (...) {
        }
    }
    if (host.empty()) host = "127.0.0.1";
    if (port == 443) use_tls = true;
    if (port == 0) port = use_tls ? 443 : 18392;
}

}  // namespace cs_client_detail

MikuCsClient::~MikuCsClient() { Stop(); }

void MikuCsClient::Configure(audio::AudioDevice* audio_device, std::string host, std::uint16_t port,
                             std::string auth_token, std::string cloudflare_host) {
    Stop();
    m_AudioDevice = audio_device;
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        bool                        tls = false;
        cs_client_detail::NormalizeEndpoint(host, port, tls);
        m_Host           = std::move(host);
        m_Port           = port;
        m_UseTls         = tls;
        if (!auth_token.empty()) m_AuthToken = std::move(auth_token);
        if (!cloudflare_host.empty()) m_CloudflareHost = std::move(cloudflare_host);
        else if (m_UseTls) m_CloudflareHost = m_Host;
        m_Status = m_UseTls ? std::format("Connecting https://{}...", m_Host)
                            : std::format("Connecting {}:{}...", m_Host, m_Port);
        m_Queue.clear();
        m_Events.clear();
    }
    m_Stop.store(false, std::memory_order_release);
    m_Enabled.store(true, std::memory_order_release);
    m_Connected.store(false, std::memory_order_release);
    m_PlaybackThread = std::thread(&MikuCsClient::PlaybackLoop, this);
    m_Worker         = std::thread(&MikuCsClient::WorkerLoop, this);
    CheckHealthAsync();
}

void MikuCsClient::SetEndpoint(std::string host, std::uint16_t port) {
    if (!m_Enabled.load(std::memory_order_acquire)) {
        Configure(m_AudioDevice, std::move(host), port);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        bool                        tls = false;
        cs_client_detail::NormalizeEndpoint(host, port, tls);
        m_Host   = std::move(host);
        m_Port   = port;
        m_UseTls = tls;
        m_Status = m_UseTls ? std::format("Connecting https://{}...", m_Host)
                            : std::format("Connecting {}:{}...", m_Host, m_Port);
    }
    m_Connected.store(false, std::memory_order_release);
    CheckHealthAsync();
}

void MikuCsClient::SetAuthToken(std::string auth_token) {
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_AuthToken = std::move(auth_token);
}

void MikuCsClient::SetCloudflareHost(std::string cf_host) {
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_CloudflareHost = std::move(cf_host);
}

void MikuCsClient::Stop() {
    m_Stop.store(true, std::memory_order_release);
    m_Generation.fetch_add(1, std::memory_order_acq_rel);
    m_PlaybackGen.fetch_add(1, std::memory_order_acq_rel);
    m_Cv.notify_all();
    m_PlaybackCv.notify_all();
    if (m_Worker.joinable()) m_Worker.join();
    if (m_PlaybackThread.joinable()) m_PlaybackThread.join();
    if (m_AudioStream) {
        m_AudioStream->Flush(5.0);
        m_AudioStream.reset();
        m_StreamRate = 0;
    }
    m_Enabled.store(false, std::memory_order_release);
    m_Connected.store(false, std::memory_order_release);
    m_Busy.store(false, std::memory_order_release);
}

void MikuCsClient::EnqueuePlayback(std::vector<float> pcm, std::vector<float> ref_pcm, std::uint32_t sample_rate, bool flush_first) {
    if (!m_AudioDevice || pcm.empty() || sample_rate == 0) return;
    if (flush_first) {
        m_PlaybackGen.fetch_add(1, std::memory_order_acq_rel);
    }
    {
        std::lock_guard<std::mutex> lock(m_PlaybackMutex);
        if (flush_first) {
            m_PlaybackQueue.clear();
        }
        m_PlaybackQueue.push_back(PendingAudioChunk{
            .pcm         = std::move(pcm),
            .ref_pcm     = std::move(ref_pcm),
            .sample_rate = sample_rate,
            .flush_first = flush_first,
        });
    }
    m_PlaybackCv.notify_one();
}

void MikuCsClient::CancelPlayback(double fade_out_ms) {
    m_PlaybackGen.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(m_PlaybackMutex);
        m_PlaybackQueue.clear();
        if (m_AudioStream) m_AudioStream->Flush(fade_out_ms);
    }
    m_PlaybackCv.notify_one();
}

void MikuCsClient::PlaybackLoop() {
    while (!m_Stop.load(std::memory_order_acquire)) {
        PendingAudioChunk job;
        std::uint64_t     my_gen = 0;
        {
            std::unique_lock<std::mutex> lock(m_PlaybackMutex);
            m_PlaybackCv.wait(lock, [this] { return m_Stop.load(std::memory_order_acquire) || !m_PlaybackQueue.empty(); });
            if (m_Stop.load(std::memory_order_acquire)) break;
            job = std::move(m_PlaybackQueue.front());
            m_PlaybackQueue.pop_front();
            my_gen = m_PlaybackGen.load(std::memory_order_acquire);
            if (m_AudioDevice && (!m_AudioStream || m_StreamRate != job.sample_rate)) {
                m_AudioStream = m_AudioDevice->CreateStream({.sample_rate = job.sample_rate, .channels = 1});
                m_StreamRate  = job.sample_rate;
            }
            if (job.flush_first && m_AudioStream) {
                m_AudioStream->Flush(5.0);
            }
        }
        auto               stream  = m_AudioStream;
        const auto&        pcm     = job.pcm;
        const auto&        ref_pcm = job.ref_pcm;
        const std::uint32_t rate   = job.sample_rate;
        if (!stream || pcm.empty()) continue;

        // Feed in tight ~23ms chunks while keeping ring buffer <= 95ms:
        // guarantees PushPcm NEVER blocks AND holding/releasing Reference A/B swaps voices in < 10ms at exact playhead!
        constexpr std::size_t kChunk    = 1024;
        const bool            has_ref   = (ref_pcm.size() == pcm.size());
        bool                  cur_ref   = has_ref && m_RefMonitor.load(std::memory_order_acquire);
        bool                  fade_next = false;
        std::size_t           offset    = 0;
        std::vector<float>    tmp;
        tmp.reserve(kChunk);

        while (offset < pcm.size() &&
               !m_Stop.load(std::memory_order_acquire) &&
               m_PlaybackGen.load(std::memory_order_acquire) == my_gen) {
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
                std::unique_lock<std::mutex> lock(m_PlaybackMutex);
                m_PlaybackCv.wait_for(lock, std::chrono::milliseconds(8), [this, my_gen, cur_ref, has_ref] {
                    return m_Stop.load(std::memory_order_acquire) ||
                           m_PlaybackGen.load(std::memory_order_acquire) != my_gen ||
                           (has_ref && m_RefMonitor.load(std::memory_order_acquire) != cur_ref);
                });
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

void MikuCsClient::CheckHealthAsync() {
    if (!m_Enabled.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Queue.push_back({.kind = Request::Kind::Health, .gen = m_Generation.load(std::memory_order_acquire)});
    m_Cv.notify_one();
}

void MikuCsClient::SendChatAsync(std::string user_prompt) {
    if (!m_Enabled.load(std::memory_order_acquire) || user_prompt.empty()) return;
    const auto gen = m_Generation.fetch_add(1, std::memory_order_acq_rel) + 1;
    CancelPlayback(10.0);
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Queue.clear();
        m_Queue.push_back({.kind = Request::Kind::Chat, .text = std::move(user_prompt), .gen = gen});
        m_Status = "Sending to Server (LLM + V4X)...";
        m_Busy.store(true, std::memory_order_release);
    }
    m_Cv.notify_one();
}

void MikuCsClient::SpeakRemoteAsync(std::string ja_text, EmotionPreset emotion, std::string zh_text) {
    if (!m_Enabled.load(std::memory_order_acquire) || ja_text.empty()) return;
    const auto gen = m_Generation.fetch_add(1, std::memory_order_acq_rel) + 1;
    CancelPlayback(10.0);
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Queue.clear();
        m_Queue.push_back({
            .kind    = Request::Kind::Tts,
            .text    = std::move(ja_text),
            .extra   = std::move(zh_text),
            .emotion = emotion,
            .gen     = gen,
        });
        m_Status = "Synthesizing on Server...";
        m_Busy.store(true, std::memory_order_release);
    }
    m_Cv.notify_one();
}

void MikuCsClient::SetStyleAsync(std::string style) {
    if (!m_Enabled.load(std::memory_order_acquire) || style.empty()) return;
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Queue.push_back({.kind = Request::Kind::Style, .text = std::move(style), .gen = m_Generation.load(std::memory_order_acquire)});
    m_Cv.notify_one();
}

void MikuCsClient::SetBackendAsync(std::string backend) {
    if (!m_Enabled.load(std::memory_order_acquire) || backend.empty()) return;
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Queue.push_back({.kind = Request::Kind::Backend, .text = std::move(backend), .gen = m_Generation.load(std::memory_order_acquire)});
    m_Cv.notify_one();
}

void MikuCsClient::SendIssueReportAsync(AcousticIssueReport report) {
    if (!m_Enabled.load(std::memory_order_acquire)) return;
    std::string payload = FormatIssueReportBody(report);
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_ReportStatus = "Sending marker to server...";
        m_Queue.push_back({
            .kind = Request::Kind::Report,
            .text = std::move(payload),
            .gen  = m_Generation.load(std::memory_order_acquire),
        });
    }
    m_Cv.notify_one();
}

bool MikuCsClient::ReplayRange(double start_sec, double end_sec, bool pad_edges) {
    if (!m_AudioDevice) return false;
    std::vector<float> slice;
    std::vector<float> ref_slice;
    std::uint32_t      rate     = 44100;
    double             s_pad    = 0.0;
    double             span_sec = 0.0;
    {
        std::lock_guard<std::mutex> lock(m_TakeMutex);
        if (m_SessionPcm.empty() || m_SessionSampleRate == 0) return false;
        rate             = m_SessionSampleRate;
        const double dur = static_cast<double>(m_SessionPcm.size()) / static_cast<double>(rate);
        if (end_sec <= start_sec) {
            start_sec = 0.0;
            end_sec   = dur;
        }
        s_pad              = std::clamp(pad_edges ? (start_sec - 0.06) : start_sec, 0.0, dur);
        const double e_pad = std::clamp(pad_edges ? (end_sec + 0.06) : end_sec, s_pad, dur);
        const auto   i0    = std::min(m_SessionPcm.size(), static_cast<std::size_t>(std::floor(s_pad * rate)));
        const auto   i1    = std::min(m_SessionPcm.size(), static_cast<std::size_t>(std::ceil(e_pad * rate)));
        if (i1 <= i0 + 32) return false;
        slice.assign(m_SessionPcm.begin() + static_cast<std::ptrdiff_t>(i0),
                     m_SessionPcm.begin() + static_cast<std::ptrdiff_t>(i1));
        if (m_SessionRefPcm.size() >= i1) {
            ref_slice.assign(m_SessionRefPcm.begin() + static_cast<std::ptrdiff_t>(i0),
                             m_SessionRefPcm.begin() + static_cast<std::ptrdiff_t>(i1));
        }
        span_sec          = static_cast<double>(slice.size()) / static_cast<double>(rate);
        m_PlayStartTime   = std::chrono::steady_clock::now();
        m_PlayOriginSec   = s_pad;
        m_PlaySpanSec     = span_sec;
        m_LastPlayheadSec = s_pad;
        m_PlayPaused      = false;
        m_PausedSec       = -1.0;
        m_LiveClockActive = false;
    }

    // Apply gentle 5ms fade-in/out so range replay never clicks at clip edges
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

    // Hand off to background playback feeder thread (returns in < 0.1ms — NEVER blocks UI main thread!)
    EnqueuePlayback(std::move(slice), std::move(ref_slice), rate, true);
    return true;
}

void MikuCsClient::PausePlayback() {
    {
        std::lock_guard<std::mutex> lock(m_TakeMutex);
        if (m_SessionDurSec <= 0.01) return;
        const auto now = std::chrono::steady_clock::now();
        if (!m_PlayPaused && m_LiveClockActive && m_LiveClockStart != std::chrono::steady_clock::time_point{}) {
            const double elapsed = std::chrono::duration<double>(now - m_LiveClockStart).count();
            const double cur     = m_LiveClockOrigin + std::max(0.0, elapsed);
            m_PausedSec          = std::clamp(cur, 0.0, std::max(m_SessionDurSec, cur));
        } else if (!m_PlayPaused && m_PlayStartTime != std::chrono::steady_clock::time_point{} && m_PlaySpanSec > 0.01) {
            const double elapsed = std::chrono::duration<double>(now - m_PlayStartTime).count();
            m_PausedSec          = std::clamp(m_PlayOriginSec + std::clamp(elapsed, 0.0, m_PlaySpanSec), 0.0, m_SessionDurSec);
        } else if (m_PausedSec < 0.0) {
            m_PausedSec = (m_LastPlayheadSec >= 0.0) ? std::clamp(m_LastPlayheadSec, 0.0, m_SessionDurSec) : 0.0;
        }
        m_LastPlayheadSec = m_PausedSec;
        m_PlayPaused      = true;
        m_LiveClockActive = false;
        m_PlayStartTime   = {};
        m_PlaySpanSec     = 0.0;
    }
    CancelPlayback(5.0);
}

bool MikuCsClient::ResumeOrPlay(double range_start_sec, double range_end_sec) {
    double dur       = 0.0;
    bool   paused    = false;
    double paused_at = -1.0;
    {
        std::lock_guard<std::mutex> lock(m_TakeMutex);
        dur       = m_SessionDurSec;
        paused    = m_PlayPaused;
        paused_at = m_PausedSec;
    }
    if (dur <= 0.01) return false;
    const bool has_range = (range_end_sec > range_start_sec + 0.01);
    if (paused && paused_at >= 0.0 && paused_at < dur - 0.04) {
        if (has_range && paused_at >= range_start_sec - 0.05 && paused_at < range_end_sec - 0.03) {
            return ReplayRange(paused_at, range_end_sec, false);
        }
        if (!has_range) {
            return ReplayRange(paused_at, dur, false);
        }
    }
    if (has_range) return ReplayRange(range_start_sec, range_end_sec, true);
    return ReplayRange(0.0, dur, false);
}

void MikuCsClient::SetContinuousClock(bool enabled) {
    std::lock_guard<std::mutex> lock(m_TakeMutex);
    m_LiveContinuous = enabled;
}

void MikuCsClient::SetReferenceMonitor(bool active) {
    const bool prev = m_RefMonitor.exchange(active, std::memory_order_acq_rel);
    if (prev != active) {
        m_PlaybackCv.notify_all();
    }
}

bool MikuCsClient::HasReferenceAudio() const {
    std::lock_guard<std::mutex> lock(m_TakeMutex);
    return !m_SessionRefPcm.empty();
}

void MikuCsClient::ClearTimeline() {
    std::lock_guard<std::mutex> lock(m_TakeMutex);
    m_TimelineClips.clear();
    m_SessionPcm.clear();
    m_SessionRefPcm.clear();
    m_SessionDurSec      = 0.0;
    m_LatestAcoustic.reset();
    m_LatestClipStartSec = 0.0;
    m_LatestDurSec       = 0.0;
    m_PlayStartTime      = {};
    m_PlayOriginSec      = 0.0;
    m_PlaySpanSec        = 0.0;
    m_LastPlayheadSec    = -1.0;
    m_PlayPaused         = false;
    m_PausedSec          = -1.0;
    m_LiveClockActive    = false;
    m_LiveClockStart     = {};
    m_LiveClockOrigin    = 0.0;
    ++m_TimelineRevision;
}

bool MikuCsClient::IsPlaying() const {
    std::lock_guard<std::mutex> lock(m_TakeMutex);
    if (m_PlayPaused || m_SessionDurSec <= 0.01) return false;
    const auto now = std::chrono::steady_clock::now();
    if (m_LiveClockActive && m_LiveClockStart != std::chrono::steady_clock::time_point{}) {
        const double live_now = m_LiveClockOrigin + std::max(0.0, std::chrono::duration<double>(now - m_LiveClockStart).count());
        if (m_LiveContinuous || m_Busy.load(std::memory_order_acquire) || live_now <= m_SessionDurSec) return true;
        return false;
    }
    if (m_PlaySpanSec <= 0.01 || m_PlayStartTime == std::chrono::steady_clock::time_point{}) return false;
    const double elapsed = std::chrono::duration<double>(now - m_PlayStartTime).count();
    return elapsed >= 0.0 && elapsed <= m_PlaySpanSec;
}

bool MikuCsClient::IsPaused() const {
    std::lock_guard<std::mutex> lock(m_TakeMutex);
    return m_PlayPaused && m_PausedSec >= 0.0 && m_SessionDurSec > 0.01;
}

void MikuCsClient::Interrupt() {
    m_Generation.fetch_add(1, std::memory_order_acq_rel);
    CancelPlayback(10.0);
    {
        std::lock_guard<std::mutex> lock(m_TakeMutex);
        m_PlayPaused      = false;
        m_PausedSec       = -1.0;
        m_LiveClockActive = false;
        m_PlayStartTime   = {};
        m_PlaySpanSec     = 0.0;
    }
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Queue.clear();
    m_Events.clear();
    if (m_Connected.load(std::memory_order_acquire)) m_Status = "Ready (Interrupted)";
}

auto MikuCsClient::EndpointText() const -> std::string {
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (m_UseTls) {
        return (m_Port == 443) ? std::format("https://{}", m_Host) : std::format("https://{}:{}", m_Host, m_Port);
    }
    return std::format("{}:{}", m_Host, m_Port);
}

auto MikuCsClient::CloudflareHost() const -> std::string {
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_CloudflareHost;
}

auto MikuCsClient::StatusText() const -> std::string {
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_Status;
}

auto MikuCsClient::StyleText() const -> std::string {
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_Style;
}

auto MikuCsClient::BackendText() const -> std::string {
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_Backend;
}

auto MikuCsClient::ReportStatusText() const -> std::string {
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_ReportStatus;
}

auto MikuCsClient::LatestAcousticSnapshot() const -> std::shared_ptr<const AcousticSnapshot> {
    std::lock_guard<std::mutex> lock(m_TakeMutex);
    return m_LatestAcoustic;
}

auto MikuCsClient::TimelineSnapshot() const -> TimelineState {
    std::lock_guard<std::mutex> lock(m_TakeMutex);
    TimelineState st;
    st.revision  = m_TimelineRevision;
    st.total_sec = m_SessionDurSec;
    st.clips     = m_TimelineClips;
    if (m_SessionDurSec <= 0.01) return st;

    if (m_PlayPaused && m_PausedSec >= 0.0) {
        st.is_paused    = true;
        st.playhead_sec = std::clamp(m_PausedSec, 0.0, std::max(m_SessionDurSec, m_PausedSec));
        st.total_sec    = std::max(m_SessionDurSec, st.playhead_sec);
        return st;
    }
    const auto now = std::chrono::steady_clock::now();
    if (m_LiveClockActive && m_LiveClockStart != std::chrono::steady_clock::time_point{}) {
        const double live_now = m_LiveClockOrigin + std::max(0.0, std::chrono::duration<double>(now - m_LiveClockStart).count());
        if (m_LiveContinuous || m_Busy.load(std::memory_order_acquire) || live_now <= m_SessionDurSec) {
            st.is_playing   = true;
            st.playhead_sec = live_now;
            st.total_sec    = std::max(m_SessionDurSec, live_now);
            return st;
        }
        st.playhead_sec = m_SessionDurSec;
        return st;
    }
    if (m_PlaySpanSec > 0.01 && m_PlayStartTime != std::chrono::steady_clock::time_point{}) {
        const double elapsed = std::chrono::duration<double>(now - m_PlayStartTime).count();
        if (elapsed >= 0.0 && elapsed <= m_PlaySpanSec) {
            st.is_playing   = true;
            st.playhead_sec = std::clamp(m_PlayOriginSec + elapsed, 0.0, m_SessionDurSec);
            return st;
        }
        st.playhead_sec = std::clamp(m_PlayOriginSec + m_PlaySpanSec, 0.0, m_SessionDurSec);
        return st;
    }
    if (m_LastPlayheadSec >= 0.0) {
        st.playhead_sec = std::clamp(m_LastPlayheadSec, 0.0, m_SessionDurSec);
    }
    return st;
}

auto MikuCsClient::AcousticPlayheadNorm() const -> float {
    std::lock_guard<std::mutex> lock(m_TakeMutex);
    if (!m_LatestAcoustic || m_LatestDurSec <= 0.01) return -1.0f;
    double cur_sec = -1.0;
    if (m_PlayPaused && m_PausedSec >= 0.0) {
        cur_sec = m_PausedSec;
    } else if (m_PlaySpanSec > 0.01 && m_PlayStartTime != std::chrono::steady_clock::time_point{}) {
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_PlayStartTime).count();
        if (elapsed < 0.0 || elapsed > m_PlaySpanSec) return -1.0f;
        cur_sec = m_PlayOriginSec + elapsed;
    } else {
        return -1.0f;
    }
    return static_cast<float>(std::clamp((cur_sec - m_LatestClipStartSec) / m_LatestDurSec, 0.0, 1.0));
}

auto MikuCsClient::LatestTakeMeta() const -> CsLatestTakeMeta {
    CsLatestTakeMeta meta;
    {
        std::lock_guard<std::mutex> lock(m_TakeMutex);
        meta.valid        = !m_SessionPcm.empty() || m_LatestAcoustic != nullptr;
        meta.take_id      = m_LatestTakeId;
        meta.ja_text      = m_LatestJaText;
        meta.zh_text      = m_LatestZhText;
        meta.duration_sec = m_LatestDurSec;
    }
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        meta.style   = m_Style;
        meta.backend = m_Backend;
    }
    return meta;
}

auto MikuCsClient::PollEvents() -> std::vector<CsRemoteSpeechEvent> {
    std::lock_guard<std::mutex> lock(m_Mutex);
    std::vector<CsRemoteSpeechEvent> out;
    out.swap(m_Events);
    return out;
}

auto MikuCsClient::DoHttp(std::string_view method, std::string_view path, std::string_view content_type,
                          std::span<const std::byte> body, int timeout_ms) -> HttpReply {
    std::string   host;
    std::uint16_t port    = 18392;
    bool          use_tls = false;
    std::string   token;
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        host    = m_Host;
        port    = m_Port;
        use_tls = m_UseTls;
        token   = m_AuthToken;
    }

    if (use_tls) {
        auto r = net_interop::SendHttpsRequest(host, port, method, path, content_type, token, body, timeout_ms);
        HttpReply reply;
        reply.status = r.status;
        reply.body   = std::move(r.body);
        reply.error  = std::move(r.error);
        if (reply.error.empty() && reply.status != 200) {
            reply.error = std::format("HTTP {} {}", reply.status,
                                      std::string(reinterpret_cast<const char*>(reply.body.data()),
                                                  std::min<std::size_t>(reply.body.size(), 120)));
        }
        return reply;
    }

    const auto sock = net_interop::ConnectTcp(host, port, timeout_ms);
    if (sock == net_interop::kInvalidSocket) {
        return {.error = std::format("Cannot connect to {}:{}", host, port)};
    }

    std::string header = std::format(
        "{} {} HTTP/1.1\r\nHost: {}:{}\r\nContent-Type: {}\r\nContent-Length: {}\r\n",
        method, path, host, port, content_type, body.size());
    if (!token.empty()) {
        header += std::format("X-Miku-Token: {}\r\n", token);
    }
    header += "Connection: close\r\n\r\n";
    const auto header_bytes = std::as_bytes(std::span<const char>(header.data(), header.size()));
    if (!net_interop::SendAll(sock, header_bytes) || (!body.empty() && !net_interop::SendAll(sock, body))) {
        net_interop::CloseSocket(sock);
        return {.error = "Failed sending HTTP request"};
    }

    std::vector<std::byte> raw;
    raw.reserve(8192);
    std::array<std::byte, 16384> chunk{};
    while (true) {
        const auto n = net_interop::RecvSome(sock, chunk);
        if (n <= 0) break;
        raw.insert(raw.end(), chunk.begin(), chunk.begin() + n);
        if (raw.size() > (32u << 20)) break;
    }
    net_interop::CloseSocket(sock);

    const std::string_view raw_sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    const auto             sep = raw_sv.find("\r\n\r\n");
    if (sep == std::string_view::npos) {
        return {.error = "Invalid HTTP response"};
    }
    const auto head_sv = raw_sv.substr(0, sep);
    const auto sp1     = head_sv.find(' ');
    int        status  = 0;
    if (sp1 != std::string_view::npos && sp1 + 4 <= head_sv.size()) {
        try {
            status = std::stoi(std::string(head_sv.substr(sp1 + 1, 3)));
        } catch (...) {
            status = 0;
        }
    }
    HttpReply reply;
    reply.status = status;
    reply.body.assign(raw.begin() + static_cast<std::ptrdiff_t>(sep + 4), raw.end());
    if (status != 200) {
        reply.error = std::format("HTTP {} {}", status,
                                  std::string(reinterpret_cast<const char*>(reply.body.data()),
                                              std::min<std::size_t>(reply.body.size(), 120)));
    }
    return reply;
}

void MikuCsClient::PlaySegments(const std::vector<CsSpeechSegment>& segments, std::uint64_t gen) {
    constexpr double kInterSegGapSec = 0.18;
    const auto       batch_now       = std::chrono::steady_clock::now();
    bool             has_batch_start = false;
    double           batch_start_sec = 0.0;
    double           batch_end_sec   = 0.0;

    for (std::size_t seg_idx = 0; seg_idx < segments.size(); ++seg_idx) {
        const auto& seg = segments[seg_idx];
        if (m_Stop.load(std::memory_order_acquire) || m_Generation.load(std::memory_order_acquire) != gen) return;
        const auto          pcm  = DecodePcm16ToFloat(seg.pcm16);
        const std::uint32_t rate = seg.sample_rate > 0 ? seg.sample_rate : 44100;
        std::vector<float>  ref_pcm;
        if (!seg.ref_pcm16.empty() && !pcm.empty()) {
            const auto src_ref = DecodePcm16ToFloat(seg.ref_pcm16);
            ref_pcm.resize(pcm.size(), 0.0f);
            const double scale = (pcm.size() > 1 && src_ref.size() > 1)
                                     ? (static_cast<double>(src_ref.size() - 1) / static_cast<double>(pcm.size() - 1))
                                     : 0.0;
            for (std::size_t i = 0; i < pcm.size(); ++i) {
                const double      pos = static_cast<double>(i) * scale;
                const std::size_t i0  = std::min(src_ref.size() - 1, static_cast<std::size_t>(std::floor(pos)));
                const std::size_t i1  = std::min(src_ref.size() - 1, i0 + 1);
                const float       a   = static_cast<float>(pos - static_cast<double>(i0));
                ref_pcm[i]            = src_ref[i0] * (1.0f - a) + src_ref[i1] * a;
            }
        }

        const bool        has_next_seg = (seg_idx + 1 < segments.size());
        const std::size_t gap_samples  = has_next_seg ? static_cast<std::size_t>(std::llround(kInterSegGapSec * static_cast<double>(rate))) : 0u;
        const double      gap_sec      = static_cast<double>(gap_samples) / static_cast<double>(rate);

        if (m_AudioDevice && !pcm.empty()) {
            auto play_pcm = pcm;
            auto play_ref = ref_pcm;
            if (gap_samples > 0) {
                play_pcm.resize(play_pcm.size() + gap_samples, 0.0f);
                if (play_ref.size() == pcm.size()) {
                    play_ref.resize(play_ref.size() + gap_samples, 0.0f);
                }
            }
            EnqueuePlayback(std::move(play_pcm), std::move(play_ref), rate, seg_idx == 0);
        }
        std::string cur_style;
        std::string cur_backend;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            cur_style   = m_Style;
            cur_backend = m_Backend;
        }
        auto clip_pcm_ptr = std::make_shared<std::vector<float>>(pcm);
        {
            std::lock_guard<std::mutex> lock(m_TakeMutex);
            if (!m_TimelineClips.empty() && m_SessionSampleRate != rate) {
                m_TimelineClips.clear();
                m_SessionPcm.clear();
                m_SessionRefPcm.clear();
                m_SessionDurSec = 0.0;
            }
            m_SessionSampleRate = rate;

            // Place the first clip of a reply at the running live wall-clock position, and place subsequent
            // utterances of the SAME multi-sentence reply right after the exact inter-sentence breath gap.
            double clip_start_sec = 0.0;
            if (!m_TimelineClips.empty()) {
                if (seg_idx > 0) {
                    clip_start_sec = m_SessionDurSec + kInterSegGapSec;
                } else if (m_LiveClockActive && m_LiveClockStart != std::chrono::steady_clock::time_point{}) {
                    const double live_now = m_LiveClockOrigin + std::max(0.0, std::chrono::duration<double>(batch_now - m_LiveClockStart).count());
                    clip_start_sec        = std::clamp(live_now, m_SessionDurSec, m_SessionDurSec + 3.0);
                } else {
                    clip_start_sec = m_SessionDurSec + 0.25;
                }
            }
            const std::size_t target_start_samp = static_cast<std::size_t>(std::llround(clip_start_sec * static_cast<double>(rate)));
            if (m_SessionPcm.size() < target_start_samp) {
                m_SessionPcm.resize(target_start_samp, 0.0f);
            }
            if (m_SessionRefPcm.size() < m_SessionPcm.size()) {
                m_SessionRefPcm.resize(m_SessionPcm.size(), 0.0f);
            }
            clip_start_sec = static_cast<double>(m_SessionPcm.size()) / static_cast<double>(rate);
            m_SessionPcm.insert(m_SessionPcm.end(), pcm.begin(), pcm.end());
            if (ref_pcm.size() == pcm.size()) {
                m_SessionRefPcm.insert(m_SessionRefPcm.end(), ref_pcm.begin(), ref_pcm.end());
            } else {
                m_SessionRefPcm.resize(m_SessionPcm.size(), 0.0f);
            }
            const double pcm_dur      = static_cast<double>(pcm.size()) / static_cast<double>(rate);
            const double clip_dur     = std::max(pcm_dur, static_cast<double>(seg.duration_sec));
            const double clip_end_sec = clip_start_sec + clip_dur;
            m_SessionDurSec = std::max(static_cast<double>(m_SessionPcm.size()) / static_cast<double>(rate), clip_end_sec);

            std::shared_ptr<const AcousticSnapshot> snap_ptr;
            if (seg.acoustics.has_value()) {
                snap_ptr         = std::make_shared<const AcousticSnapshot>(*seg.acoustics);
                m_LatestAcoustic = snap_ptr;
            }
            m_TimelineClips.push_back(TimelineClip{
                .clip_id     = ++m_NextClipId,
                .start_sec   = clip_start_sec,
                .end_sec     = clip_end_sec,
                .snapshot    = snap_ptr,
                .pcm         = std::move(clip_pcm_ptr),
                .sample_rate = rate,
                .take_id     = seg.take_id,
                .ja_text     = seg.ja_text,
                .zh_text     = seg.zh_text,
                .style       = cur_style,
                .backend     = cur_backend,
                .voicebank   = snap_ptr ? snap_ptr->voicebank_name : std::string{},
            });

            // Cap rolling session history to ~180s (~31 MB max PCM) while keeping all recent sentences intact
            constexpr double kMaxHistorySec = 180.0;
            while (m_TimelineClips.size() > 1 && m_SessionDurSec > kMaxHistorySec) {
                const double drop_sec = m_TimelineClips[1].start_sec;
                const auto   drop_n   = std::min(m_SessionPcm.size(), static_cast<std::size_t>(std::llround(drop_sec * static_cast<double>(rate))));
                m_SessionPcm.erase(m_SessionPcm.begin(), m_SessionPcm.begin() + static_cast<std::ptrdiff_t>(drop_n));
                const auto drop_ref = std::min(m_SessionRefPcm.size(), drop_n);
                m_SessionRefPcm.erase(m_SessionRefPcm.begin(), m_SessionRefPcm.begin() + static_cast<std::ptrdiff_t>(drop_ref));
                m_TimelineClips.erase(m_TimelineClips.begin());
                for (auto& c : m_TimelineClips) {
                    c.start_sec = std::max(0.0, c.start_sec - drop_sec);
                    c.end_sec   = std::max(c.start_sec, c.end_sec - drop_sec);
                }
                m_SessionDurSec = std::max(0.0, m_SessionDurSec - drop_sec);
                if (has_batch_start) {
                    batch_start_sec = std::max(0.0, batch_start_sec - drop_sec);
                    batch_end_sec   = std::max(batch_start_sec, batch_end_sec - drop_sec);
                }
            }

            const double final_start = m_TimelineClips.back().start_sec;
            const double final_end   = m_TimelineClips.back().end_sec;
            if (!has_batch_start) {
                batch_start_sec = final_start;
                has_batch_start = true;
            }
            batch_end_sec = std::max(batch_end_sec, final_end);

            m_LatestTakeId       = seg.take_id;
            m_LatestJaText       = seg.ja_text;
            m_LatestZhText       = seg.zh_text;
            m_LatestClipStartSec = final_start;
            m_LatestDurSec       = clip_dur;
            m_PlayStartTime      = batch_now;
            m_PlayOriginSec      = batch_start_sec;
            m_PlaySpanSec        = std::max(0.01, batch_end_sec - batch_start_sec);
            m_LastPlayheadSec    = batch_start_sec;
            m_PlayPaused         = false;
            m_PausedSec          = -1.0;
            m_LiveClockActive    = true;
            m_LiveClockStart     = batch_now;
            m_LiveClockOrigin    = batch_start_sec;
            ++m_TimelineRevision;
        }
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Events.push_back({
                .emotion      = seg.emotion,
                .duration_sec = std::max(static_cast<double>(seg.duration_sec), static_cast<double>(pcm.size()) / static_cast<double>(rate)) + gap_sec,
                .ttfa_ms      = static_cast<double>(seg.ttfa_ms),
                .take_id      = seg.take_id,
                .ja_text      = seg.ja_text,
                .zh_text      = seg.zh_text,
                .cues         = seg.cues,
            });
            m_Status = std::format("Online | {:.0f}ms | {} {}", seg.ttfa_ms, m_Backend, m_Style);
        }
    }
}

void MikuCsClient::WorkerLoop() {
    while (!m_Stop.load(std::memory_order_acquire)) {
        Request req;
        {
            std::unique_lock<std::mutex> lock(m_Mutex);
            m_Cv.wait(lock, [this] { return m_Stop.load(std::memory_order_acquire) || !m_Queue.empty(); });
            if (m_Stop.load(std::memory_order_acquire)) break;
            req = std::move(m_Queue.front());
            m_Queue.pop_front();
        }
        m_Busy.store(true, std::memory_order_release);

        if (req.kind == Request::Kind::Health) {
            const auto reply = DoHttp("GET", "/health", "text/plain", {}, 3500);
            if (reply.status == 200) {
                const auto body_sv = std::string_view(reinterpret_cast<const char*>(reply.body.data()), reply.body.size());
                const auto info    = ParseCsHealthBody(body_sv);
                m_Connected.store(info.ok, std::memory_order_release);
                std::lock_guard<std::mutex> lock(m_Mutex);
                if (!info.style.empty()) m_Style = info.style;
                if (!info.backend.empty()) m_Backend = info.backend;
                m_Status = info.ok
                               ? std::format("Online | {} | {} {} ({})", info.model.empty() ? "V4X" : info.model, m_Backend, m_Style, info.gpu_mode ? "GPU" : "CPU")
                               : std::format("Server error: {}", info.error);
            } else {
                m_Connected.store(false, std::memory_order_release);
                std::lock_guard<std::mutex> lock(m_Mutex);
                m_Status = std::format("Offline ({})", reply.error);
            }
        } else if (req.kind == Request::Kind::Style) {
            const auto bytes = std::as_bytes(std::span<const char>(req.text.data(), req.text.size()));
            const auto reply = DoHttp("POST", "/style", "text/plain; charset=utf-8", bytes, 10000);
            std::lock_guard<std::mutex> lock(m_Mutex);
            if (reply.status == 200) {
                m_Style  = req.text;
                m_Status = std::format("Online | {} {}", m_Backend, m_Style);
            } else {
                m_Status = std::format("Style switch failed ({})", reply.error);
            }
        } else if (req.kind == Request::Kind::Backend) {
            const auto bytes = std::as_bytes(std::span<const char>(req.text.data(), req.text.size()));
            const auto reply = DoHttp("POST", "/backend", "text/plain; charset=utf-8", bytes, 5000);
            std::lock_guard<std::mutex> lock(m_Mutex);
            if (reply.status == 200) {
                m_Backend = req.text;
                m_Status  = std::format("Online | {} {}", m_Backend, m_Style);
            } else {
                m_Status = std::format("Backend switch failed ({})", reply.error);
            }
        } else if (req.kind == Request::Kind::Report) {
            const auto bytes = std::as_bytes(std::span<const char>(req.text.data(), req.text.size()));
            const auto reply = DoHttp("POST", "/report", "text/plain; charset=utf-8", bytes, 10000);
            std::lock_guard<std::mutex> lock(m_Mutex);
            if (reply.status == 200) {
                const std::string_view resp(reinterpret_cast<const char*>(reply.body.data()), reply.body.size());
                std::string            rep_id;
                std::string            phns;
                std::size_t            pos = 0;
                while (pos < resp.size()) {
                    std::size_t nl = resp.find('\n', pos);
                    if (nl == std::string_view::npos) nl = resp.size();
                    const auto line = resp.substr(pos, nl - pos);
                    pos             = nl + 1;
                    if (line.starts_with("report_id=")) rep_id = std::string(line.substr(10));
                    else if (line.starts_with("phonemes=")) phns = std::string(line.substr(9));
                }
                m_ReportStatus = phns.empty()
                                     ? std::format("Sent {}", rep_id.empty() ? "OK" : rep_id)
                                     : std::format("Sent {} [{}]", rep_id, phns);
            } else {
                m_ReportStatus = std::format("Send failed ({})", reply.error);
            }
        } else if (req.kind == Request::Kind::Tts) {
            const std::string payload = std::format("{}\t{}\t{}", EmotionName(req.emotion), req.text, req.extra);
            const auto        bytes   = std::as_bytes(std::span<const char>(payload.data(), payload.size()));
            const auto        reply   = DoHttp("POST", "/tts", "text/plain; charset=utf-8", bytes, 30000);
            if (reply.status == 200) {
                m_Connected.store(true, std::memory_order_release);
                const auto segs = DecodeCsSegments(reply.body);
                if (!segs.empty()) {
                    PlaySegments(segs, req.gen);
                } else {
                    std::lock_guard<std::mutex> lock(m_Mutex);
                    m_Status = "Server returned empty TTS payload";
                }
            } else {
                std::lock_guard<std::mutex> lock(m_Mutex);
                m_Status = std::format("TTS failed ({})", reply.error);
            }
        } else if (req.kind == Request::Kind::Chat) {
            const auto bytes = std::as_bytes(std::span<const char>(req.text.data(), req.text.size()));
            const auto reply = DoHttp("POST", "/chat", "text/plain; charset=utf-8", bytes, 60000);
            if (reply.status == 200) {
                m_Connected.store(true, std::memory_order_release);
                const auto segs = DecodeCsSegments(reply.body);
                if (!segs.empty()) {
                    PlaySegments(segs, req.gen);
                } else {
                    std::lock_guard<std::mutex> lock(m_Mutex);
                    m_Status = "Server returned empty chat reply";
                }
            } else {
                std::lock_guard<std::mutex> lock(m_Mutex);
                m_Status = std::format("Chat failed ({})", reply.error);
            }
        }

        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            if (m_Queue.empty()) m_Busy.store(false, std::memory_order_release);
        }
    }
}

}  // namespace hitagi::examples::miku
