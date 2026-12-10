export module miku_showcase:cs_server;

import std;
import miku_net.interop;
import :expression;
import :tts_types;
import :tts_plugin;
import :llm_bridge;
import :cs_protocol;

export namespace hitagi::examples::miku {

struct SavedIssueReportInfo {
    bool                  ok = false;
    std::string           report_id;
    std::string           phonemes_summary;
    std::filesystem::path json_path;
    std::filesystem::path full_wav_path;
    std::filesystem::path clip_wav_path;
    std::string           error;
};

// Persists a structured diagnostic bundle (JSON + full WAV + marked range clip WAV + index.jsonl)
// into `report_dir` (default: temp/miku-expression/issue-reports) for rapid root-cause inspection.
auto SaveDiagnosticIssueReport(
    const AcousticIssueReport& report,
    std::span<const float> full_pcm,
    std::uint32_t sample_rate,
    const AcousticSnapshot* snapshot,
    const std::filesystem::path& report_dir = "temp/miku-expression/issue-reports") -> SavedIssueReportInfo;

struct MikuCsServerConfig {
    std::string           bind_host    = "0.0.0.0";
    std::uint16_t         port         = 18392;
    bool                  enable_llm   = true;
    int                   llm_web_port = 18391;
    std::filesystem::path report_dir   = "temp/miku-expression/issue-reports";
    std::string           auth_token;  // Optional X-Miku-Token / Bearer secret for public reverse proxies
};

// C/S Server hosting the heavy in-process MikuTtsService (RTX DirectML + Miku V4X voicebanks)
// and OpenAI Codex LLM bridge for Android & Desktop thin clients over HTTP/1.1.
class MikuCsServer final {
public:
    MikuCsServer(MikuTtsService& tts, MikuCsServerConfig config = {});
    ~MikuCsServer();

    MikuCsServer(const MikuCsServer&)            = delete;
    MikuCsServer& operator=(const MikuCsServer&) = delete;

    // Starts the listener socket and spawns the accept thread (returns false if bind fails).
    bool Start();
    void Stop();
    void RunBlocking();

    [[nodiscard]] bool          IsRunning() const noexcept { return m_Running.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint16_t Port() const noexcept { return m_Config.port; }

private:
    struct HttpRequest {
        std::string method;
        std::string path;
        std::string body;
        std::string token;
    };

    struct ArchivedTake {
        std::string                             take_id;
        std::string                             ja_text;
        std::string                             zh_text;
        std::string                             backend;
        std::string                             style;
        std::string                             voicebank;
        bool                                    xsy_enabled = true;
        std::uint32_t                           sample_rate = 44100;
        std::vector<float>                      pcm;
        std::shared_ptr<const AcousticSnapshot> acoustics;
    };

    void AcceptLoop();
    void HandleClient(net_interop::SocketHandle client);
    auto ReadHttpRequest(net_interop::SocketHandle client) -> std::optional<HttpRequest>;
    void SendHttpResponse(net_interop::SocketHandle client, int status, std::string_view reason,
                          std::string_view content_type, std::span<const std::byte> body);

    auto ArchiveTake(const MikuTtsSynthesizedResult& res, std::string_view ja, std::string_view zh) -> std::string;
    auto FindTake(std::string_view take_id) const -> std::optional<ArchivedTake>;

    auto HandleHealth() -> std::string;
    auto HandleStyle(std::string_view body) -> std::pair<int, std::string>;
    auto HandleBackend(std::string_view body) -> std::pair<int, std::string>;
    auto HandleReport(std::string_view body) -> std::pair<int, std::string>;
    auto HandleListReports() -> std::string;
    auto HandleTts(std::string_view body) -> std::pair<int, std::vector<std::byte>>;
    auto HandleChat(std::string_view body) -> std::pair<int, std::vector<std::byte>>;

    MikuTtsService&           m_Tts;
    MikuCsServerConfig        m_Config;
    LiveLlmBridge             m_Llm;
    std::mutex                m_LlmMutex;
    std::mutex                m_TtsMutex;
    mutable std::mutex        m_TakeMutex;
    std::deque<ArchivedTake>  m_TakeHistory;
    std::atomic<std::uint64_t> m_TakeSeq{1};
    net_interop::SocketHandle m_ListenSock = net_interop::kInvalidSocket;
    std::atomic<bool>         m_Running{false};
    std::thread               m_AcceptThread;
};

}  // namespace hitagi::examples::miku

namespace hitagi::examples::miku::cs_server_detail {

inline auto JsonEscape(std::string_view s) -> std::string {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) out += std::format("\\u{:04x}", static_cast<unsigned>(c));
                else out.push_back(static_cast<char>(c));
                break;
        }
    }
    return out;
}

inline auto CurrentTimestampStamp() -> std::pair<std::string, std::string> {
    const auto now  = std::chrono::system_clock::now();
    const auto secs = std::chrono::floor<std::chrono::seconds>(now);
    const auto ms   = std::chrono::duration_cast<std::chrono::milliseconds>(now - secs).count();
    std::string id_stamp = std::format("{:%Y%m%d_%H%M%S}_{:03d}", secs, ms);
    std::string iso      = std::format("{:%Y-%m-%dT%H:%M:%S}.{:03d}Z", secs, ms);
    return {std::move(id_stamp), std::move(iso)};
}

struct RangePcmDiag {
    double rms              = 0.0;
    double peak             = 0.0;
    double max_abs_d1       = 0.0;
    double max_abs_d2       = 0.0;
    double max_d2_time_ms   = 0.0;
    double max_rms_jump_db  = 0.0;
    double max_jump_time_ms = 0.0;
};

inline auto AnalyzeRangePcm(std::span<const float> pcm, std::uint32_t sample_rate,
                            double start_ms, double end_ms) -> RangePcmDiag {
    RangePcmDiag d;
    if (pcm.empty() || sample_rate == 0) return d;
    const double      fs = static_cast<double>(sample_rate);
    const std::size_t i0 = std::min(pcm.size(), static_cast<std::size_t>(std::max(0.0, std::floor(start_ms * 0.001 * fs))));
    const std::size_t i1 = std::min(pcm.size(), static_cast<std::size_t>(std::max(static_cast<double>(i0), std::ceil(end_ms * 0.001 * fs))));
    if (i1 <= i0 + 2) return d;

    double sq = 0.0;
    for (std::size_t i = i0; i < i1; ++i) {
        const double v = static_cast<double>(pcm[i]);
        sq += v * v;
        d.peak = std::max(d.peak, std::abs(v));
        if (i > i0) {
            d.max_abs_d1 = std::max(d.max_abs_d1, std::abs(v - static_cast<double>(pcm[i - 1])));
        }
        if (i > i0 && i + 1 < i1) {
            const double d2 = std::abs(static_cast<double>(pcm[i + 1]) - 2.0 * v + static_cast<double>(pcm[i - 1]));
            if (d2 > d.max_abs_d2) {
                d.max_abs_d2     = d2;
                d.max_d2_time_ms = static_cast<double>(i) * 1000.0 / fs;
            }
        }
    }
    d.rms = std::sqrt(sq / static_cast<double>(i1 - i0));

    // 5 ms RMS step detector for sudden energy cliffs inside the marked range
    const std::size_t win      = std::max<std::size_t>(32, static_cast<std::size_t>(0.005 * fs));
    double            prev_rms = -1.0;
    for (std::size_t p = i0; p + win <= i1; p += win / 2) {
        double wsq = 0.0;
        for (std::size_t k = 0; k < win; ++k) {
            const double v = static_cast<double>(pcm[p + k]);
            wsq += v * v;
        }
        const double cur_rms = std::sqrt(wsq / static_cast<double>(win));
        if (prev_rms > 0.008 && cur_rms > 0.008) {
            const double jump_db = std::abs(20.0 * std::log10(cur_rms / prev_rms));
            if (jump_db > d.max_rms_jump_db) {
                d.max_rms_jump_db  = jump_db;
                d.max_jump_time_ms = static_cast<double>(p) * 1000.0 / fs;
            }
        }
        prev_rms = cur_rms;
    }
    return d;
}

inline std::mutex g_ReportWriteMutex;

}  // namespace hitagi::examples::miku::cs_server_detail

namespace hitagi::examples::miku {

auto SaveDiagnosticIssueReport(
    const AcousticIssueReport& report,
    std::span<const float> full_pcm,
    std::uint32_t sample_rate,
    const AcousticSnapshot* snapshot,
    const std::filesystem::path& report_dir) -> SavedIssueReportInfo {
    using namespace cs_server_detail;

    SavedIssueReportInfo info;
    std::lock_guard<std::mutex> lock(g_ReportWriteMutex);

    std::error_code ec;
    std::filesystem::create_directories(report_dir, ec);
    if (ec) {
        info.error = "Failed creating report dir: " + ec.message();
        return info;
    }

    const auto [stamp, iso_ts] = CurrentTimestampStamp();
    info.report_id             = "rep_" + stamp;
    info.json_path             = report_dir / (info.report_id + ".json");
    info.full_wav_path         = report_dir / (info.report_id + "_full.wav");
    info.clip_wav_path         = report_dir / (info.report_id + "_clip.wav");

    const std::uint32_t sr     = sample_rate ? sample_rate : 44100u;
    const double        dur_ms = !full_pcm.empty()
                                     ? (static_cast<double>(full_pcm.size()) * 1000.0 / static_cast<double>(sr))
                                     : (snapshot ? snapshot->duration_ms : report.duration_ms);
    const double        s_ms   = std::clamp(report.range_start_ms, 0.0, std::max(0.0, dur_ms));
    const double        e_ms   = std::clamp(report.range_end_ms, s_ms, std::max(s_ms, dur_ms));

    bool wrote_full = false;
    bool wrote_clip = false;
    if (!full_pcm.empty()) {
        wrote_full = tts::write_wav_mono_16(info.full_wav_path, full_pcm, sr);
        // Save exact marked range +/- 80 ms context so artifact onset & release are audible
        const double      cs_ms = std::max(0.0, s_ms - 80.0);
        const double      ce_ms = std::min(dur_ms, e_ms + 80.0);
        const std::size_t i0    = std::min(full_pcm.size(), static_cast<std::size_t>(std::floor(cs_ms * 0.001 * sr)));
        const std::size_t i1    = std::min(full_pcm.size(), static_cast<std::size_t>(std::ceil(ce_ms * 0.001 * sr)));
        if (i1 > i0 + 16) {
            wrote_clip = tts::write_wav_mono_16(info.clip_wav_path, full_pcm.subspan(i0, i1 - i0), sr);
        }
    }

    const auto pcm_diag = AnalyzeRangePcm(full_pcm, sr, s_ms, e_ms);

    // Collect overlapping phonemes & frame-level acoustic stats inside [s_ms, e_ms]
    std::vector<AcousticPhonemeSpan> hit_spans;
    double                           f0_min = 0.0, f0_max = 0.0, f0_max_jump = 0.0;
    double                           mean_soft = 0.0, mean_solid = 0.0, mean_bri = 0.0;
    int                              voiced_frames = 0, total_frames_in_range = 0;

    if (snapshot) {
        for (const auto& sp : snapshot->spans) {
            if (sp.end_ms > s_ms && sp.start_ms < e_ms) {
                hit_spans.push_back(sp);
                if (!sp.is_pause && !sp.label.empty()) {
                    if (!info.phonemes_summary.empty()) info.phonemes_summary.push_back(',');
                    info.phonemes_summary += sp.label;
                }
            }
        }
        const double fp = snapshot->frame_period_ms > 0.1 ? snapshot->frame_period_ms : 5.0;
        const int    f0 = std::max(0, static_cast<int>(std::floor(s_ms / fp)));
        const int    f1 = std::min(static_cast<int>(snapshot->f0_hz.size()) - 1, static_cast<int>(std::ceil(e_ms / fp)));
        double       prev_f0 = 0.0;
        for (int t = f0; t <= f1; ++t) {
            ++total_frames_in_range;
            const bool v = t < static_cast<int>(snapshot->voiced.size()) && snapshot->voiced[t] != 0 && snapshot->f0_hz[t] > 60.0f;
            if (v) {
                const double hz = static_cast<double>(snapshot->f0_hz[t]);
                if (voiced_frames == 0) f0_min = f0_max = hz;
                else {
                    f0_min = std::min(f0_min, hz);
                    f0_max = std::max(f0_max, hz);
                }
                if (prev_f0 > 60.0) f0_max_jump = std::max(f0_max_jump, std::abs(hz - prev_f0));
                prev_f0 = hz;
                ++voiced_frames;
            } else {
                prev_f0 = 0.0;
            }
            if (t < static_cast<int>(snapshot->xsy_soft.size())) mean_soft += snapshot->xsy_soft[t];
            if (t < static_cast<int>(snapshot->xsy_solid.size())) mean_solid += snapshot->xsy_solid[t];
            if (t < static_cast<int>(snapshot->brightness_delta.size())) mean_bri += snapshot->brightness_delta[t];
        }
        if (total_frames_in_range > 0) {
            mean_soft /= static_cast<double>(total_frames_in_range);
            mean_solid /= static_cast<double>(total_frames_in_range);
            mean_bri /= static_cast<double>(total_frames_in_range);
        }
    }

    // Write structured diagnostic JSON
    std::ostringstream js;
    js << std::fixed << std::setprecision(3);
    js << "{\n";
    js << "  \"report_id\": \"" << JsonEscape(info.report_id) << "\",\n";
    js << "  \"created_at\": \"" << JsonEscape(iso_ts) << "\",\n";
    js << "  \"take_id\": \"" << JsonEscape(report.take_id) << "\",\n";
    js << "  \"client_platform\": \"" << JsonEscape(report.client_platform) << "\",\n";
    js << "  \"backend\": \"" << JsonEscape(report.backend) << "\",\n";
    js << "  \"style\": \"" << JsonEscape(report.style) << "\",\n";
    js << "  \"voicebank\": \"" << JsonEscape(report.voicebank) << "\",\n";
    js << "  \"xsy_enabled\": " << (report.xsy_enabled ? "true" : "false") << ",\n";
    js << "  \"ja_text\": \"" << JsonEscape(report.ja_text) << "\",\n";
    js << "  \"zh_text\": \"" << JsonEscape(report.zh_text) << "\",\n";
    js << "  \"tag\": \"" << JsonEscape(report.tag) << "\",\n";
    js << "  \"note\": \"" << JsonEscape(report.note) << "\",\n";
    js << "  \"duration_ms\": " << dur_ms << ",\n";
    js << "  \"range_start_ms\": " << s_ms << ",\n";
    js << "  \"range_end_ms\": " << e_ms << ",\n";
    js << "  \"files\": {\n";
    js << "    \"full_wav\": \"" << JsonEscape(wrote_full ? info.full_wav_path.generic_string() : "") << "\",\n";
    js << "    \"clip_wav\": \"" << JsonEscape(wrote_clip ? info.clip_wav_path.generic_string() : "") << "\"\n";
    js << "  },\n";
    js << "  \"range_diagnostics\": {\n";
    js << "    \"rms\": " << pcm_diag.rms << ",\n";
    js << "    \"peak\": " << pcm_diag.peak << ",\n";
    js << "    \"max_abs_d1\": " << pcm_diag.max_abs_d1 << ",\n";
    js << "    \"max_abs_d2\": " << pcm_diag.max_abs_d2 << ",\n";
    js << "    \"max_d2_time_ms\": " << pcm_diag.max_d2_time_ms << ",\n";
    js << "    \"max_5ms_rms_jump_db\": " << pcm_diag.max_rms_jump_db << ",\n";
    js << "    \"max_jump_time_ms\": " << pcm_diag.max_jump_time_ms << ",\n";
    js << "    \"f0_min_hz\": " << f0_min << ",\n";
    js << "    \"f0_max_hz\": " << f0_max << ",\n";
    js << "    \"f0_max_frame_jump_hz\": " << f0_max_jump << ",\n";
    js << "    \"voiced_frames\": " << voiced_frames << ",\n";
    js << "    \"total_frames\": " << total_frames_in_range << ",\n";
    js << "    \"mean_xsy_soft\": " << mean_soft << ",\n";
    js << "    \"mean_xsy_solid\": " << mean_solid << ",\n";
    js << "    \"mean_brightness_delta\": " << mean_bri << "\n";
    js << "  },\n";
    js << "  \"phonemes_in_range\": [";
    for (std::size_t i = 0; i < hit_spans.size(); ++i) {
        const auto& sp = hit_spans[i];
        if (i > 0) js << ",";
        js << "\n    {\"label\":\"" << JsonEscape(sp.label)
           << "\",\"start_ms\":" << sp.start_ms
           << ",\"end_ms\":" << sp.end_ms
           << ",\"vowel\":" << (sp.is_vowel ? "true" : "false")
           << ",\"raw_cons\":" << (sp.is_raw_cons ? "true" : "false")
           << ",\"devoiced\":" << (sp.is_devoiced ? "true" : "false")
           << ",\"pause\":" << (sp.is_pause ? "true" : "false") << "}";
    }
    if (!hit_spans.empty()) js << "\n  ";
    js << "]\n}\n";

    {
        std::ofstream jf(info.json_path, std::ios::binary | std::ios::trunc);
        const auto    body = js.str();
        jf.write(body.data(), static_cast<std::streamsize>(body.size()));
        if (!jf) {
            info.error = "Failed writing report JSON";
            return info;
        }
    }

    // Append 1-line summary into index.jsonl for instant triage
    {
        std::ofstream idx(report_dir / "index.jsonl", std::ios::binary | std::ios::app);
        idx << std::format(
            "{{\"report_id\":\"{}\",\"created_at\":\"{}\",\"platform\":\"{}\",\"backend\":\"{}\",\"style\":\"{}\","
            "\"tag\":\"{}\",\"range_ms\":[{:.1f},{:.1f}],\"phonemes\":\"{}\",\"max_d2\":{:.4f},\"max_jump_db\":{:.2f},"
            "\"ja\":\"{}\",\"note\":\"{}\",\"clip\":\"{}\"}}\n",
            JsonEscape(info.report_id), JsonEscape(iso_ts), JsonEscape(report.client_platform),
            JsonEscape(report.backend), JsonEscape(report.style), JsonEscape(report.tag),
            s_ms, e_ms, JsonEscape(info.phonemes_summary),
            pcm_diag.max_abs_d2, pcm_diag.max_rms_jump_db,
            JsonEscape(report.ja_text), JsonEscape(report.note),
            JsonEscape(wrote_clip ? info.clip_wav_path.generic_string() : ""));
    }

    info.ok = true;
    return info;
}

MikuCsServer::MikuCsServer(MikuTtsService& tts, MikuCsServerConfig config)
    : m_Tts(tts), m_Config(std::move(config)) {}

MikuCsServer::~MikuCsServer() { Stop(); }

bool MikuCsServer::Start() {
    Stop();
    m_ListenSock = net_interop::ListenTcp(m_Config.bind_host, m_Config.port);
    if (m_ListenSock == net_interop::kInvalidSocket) {
        std::cerr << "[MikuCsServer] Failed to bind " << m_Config.bind_host << ":" << m_Config.port << '\n';
        return false;
    }
    if (m_Config.enable_llm) {
        m_Llm.Start("temp/miku-expression/cs_server_ipc", true, m_Config.llm_web_port);
        const auto wait_end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!m_Llm.IsReady() && std::chrono::steady_clock::now() < wait_end) {
            (void)m_Llm.PollEvents();
            if (!m_Llm.IsReady()) std::this_thread::sleep_for(std::chrono::milliseconds(40));
        }
    }
    m_Running.store(true, std::memory_order_release);
    m_AcceptThread = std::thread(&MikuCsServer::AcceptLoop, this);
    std::cout << "[MikuCsServer] Listening on http://" << m_Config.bind_host << ":" << m_Config.port
              << " (TTS=" << m_Tts.StatusText() << ", LLM=" << (m_Config.enable_llm ? std::string(m_Llm.ModelName()) : std::string("Off"))
              << ", Reports=" << m_Config.report_dir.string() << ")\n";
    return true;
}

void MikuCsServer::Stop() {
    m_Running.store(false, std::memory_order_release);
    if (m_ListenSock != net_interop::kInvalidSocket) {
        net_interop::CloseSocket(m_ListenSock);
        m_ListenSock = net_interop::kInvalidSocket;
    }
    if (m_AcceptThread.joinable()) m_AcceptThread.join();
    m_Llm.Stop();
}

void MikuCsServer::RunBlocking() {
    if (!Start()) return;
    while (m_Running.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
}

void MikuCsServer::AcceptLoop() {
    while (m_Running.load(std::memory_order_acquire)) {
        const auto client = net_interop::AcceptTcp(m_ListenSock, 60000);
        if (client == net_interop::kInvalidSocket) {
            if (!m_Running.load(std::memory_order_acquire)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        std::thread([this, client] { HandleClient(client); }).detach();
    }
}

auto MikuCsServer::ArchiveTake(const MikuTtsSynthesizedResult& res, std::string_view ja, std::string_view zh) -> std::string {
    const auto [stamp, _] = cs_server_detail::CurrentTimestampStamp();
    const auto seq        = m_TakeSeq.fetch_add(1, std::memory_order_relaxed);
    const auto take_id    = std::format("take_{}_{:03d}", stamp, seq % 1000);

    ArchivedTake t;
    t.take_id     = take_id;
    t.ja_text     = std::string(ja);
    t.zh_text     = std::string(zh);
    t.backend     = "neural";
    t.style       = "original";
    t.voicebank   = res.voicebank_name;
    t.xsy_enabled = false;
    t.sample_rate = res.sample_rate;
    t.pcm         = res.pcm;
    if (res.acoustics) {
        auto copy     = std::make_shared<AcousticSnapshot>(*res.acoustics);
        copy->take_id = take_id;
        t.acoustics   = std::move(copy);
    }

    std::lock_guard<std::mutex> lock(m_TakeMutex);
    m_TakeHistory.push_back(std::move(t));
    while (m_TakeHistory.size() > 32) m_TakeHistory.pop_front();
    return take_id;
}

auto MikuCsServer::FindTake(std::string_view take_id) const -> std::optional<ArchivedTake> {
    std::lock_guard<std::mutex> lock(m_TakeMutex);
    if (!take_id.empty()) {
        for (auto it = m_TakeHistory.rbegin(); it != m_TakeHistory.rend(); ++it) {
            if (it->take_id == take_id) return *it;
        }
    }
    if (!m_TakeHistory.empty()) return m_TakeHistory.back();
    return std::nullopt;
}

auto MikuCsServer::ReadHttpRequest(net_interop::SocketHandle client) -> std::optional<HttpRequest> {
    std::string                 raw;
    std::array<std::byte, 8192> buf{};
    std::size_t                 header_end     = std::string::npos;
    std::size_t                 content_length = 0;
    std::string                 parsed_token;

    const auto trim_ws = [](std::string_view s) -> std::string_view {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
        return s;
    };

    while (true) {
        const auto n = net_interop::RecvSome(client, buf);
        if (n <= 0) break;
        raw.append(reinterpret_cast<const char*>(buf.data()), static_cast<std::size_t>(n));
        if (header_end == std::string::npos) {
            header_end = raw.find("\r\n\r\n");
            if (header_end != std::string::npos) {
                const std::string_view headers(raw.data(), header_end);
                std::size_t            pos = 0;
                while (pos < headers.size()) {
                    std::size_t nl = headers.find("\r\n", pos);
                    if (nl == std::string_view::npos) nl = headers.size();
                    const auto line = headers.substr(pos, nl - pos);
                    pos             = nl + 2;
                    const auto col  = line.find(':');
                    if (col != std::string_view::npos) {
                        std::string key(line.substr(0, col));
                        for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                        const auto val = trim_ws(line.substr(col + 1));
                        if (key == "content-length") {
                            try {
                                content_length = static_cast<std::size_t>(std::stoull(std::string(val)));
                            } catch (...) {
                                content_length = 0;
                            }
                        } else if (key == "x-miku-token") {
                            parsed_token = std::string(val);
                        } else if (key == "authorization" && parsed_token.empty()) {
                            if (val.size() > 7 &&
                                (val.starts_with("Bearer ") || val.starts_with("bearer "))) {
                                parsed_token = std::string(trim_ws(val.substr(7)));
                            }
                        }
                    }
                }
            }
        }
        if (header_end != std::string::npos && raw.size() >= header_end + 4 + content_length) break;
        if (raw.size() > (4u << 20)) return std::nullopt;
    }

    if (header_end == std::string::npos) return std::nullopt;
    const std::string_view first_line = std::string_view(raw.data(), raw.find("\r\n"));
    const auto             sp1        = first_line.find(' ');
    const auto             sp2        = (sp1 == std::string_view::npos) ? std::string_view::npos : first_line.find(' ', sp1 + 1);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos) return std::nullopt;

    HttpRequest req;
    req.method = std::string(first_line.substr(0, sp1));
    req.path   = std::string(first_line.substr(sp1 + 1, sp2 - sp1 - 1));
    if (const auto q = req.path.find('?'); q != std::string::npos) req.path.resize(q);
    req.body  = raw.substr(header_end + 4, std::min(content_length, raw.size() - (header_end + 4)));
    req.token = std::move(parsed_token);
    return req;
}

void MikuCsServer::SendHttpResponse(net_interop::SocketHandle client, int status, std::string_view reason,
                                    std::string_view content_type, std::span<const std::byte> body) {
    const std::string header = std::format(
        "HTTP/1.1 {} {}\r\n"
        "Content-Type: {}\r\n"
        "Content-Length: {}\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Headers: Content-Type, X-Miku-Token, Authorization\r\n"
        "Connection: close\r\n\r\n",
        status, reason, content_type, body.size());
    const auto hbytes = std::as_bytes(std::span<const char>(header.data(), header.size()));
    net_interop::SendAll(client, hbytes);
    if (!body.empty()) net_interop::SendAll(client, body);
}

auto MikuCsServer::HandleHealth() -> std::string {
    if (m_Config.enable_llm && m_Llm.IsRunning() && !m_Llm.IsReady()) {
        std::unique_lock<std::mutex> lock(m_LlmMutex, std::try_to_lock);
        if (lock.owns_lock()) {
            (void)m_Llm.PollEvents();
        }
    }
    CsServerHealth h;
    h.ok        = m_Tts.IsReady();
    h.gpu_mode  = m_Tts.IsGpuMode();
    h.model     = m_Config.enable_llm ? std::string(m_Llm.ModelName()) : "tts-only";
    h.style     = "original";
    h.backend   = "neural";
    h.voicebank = std::string(m_Tts.StatusText());
    if (!h.ok) h.error = std::string(m_Tts.StatusText());
    return FormatCsHealthBody(h);
}

auto MikuCsServer::HandleStyle(std::string_view /*body*/) -> std::pair<int, std::string> {
    return {200, "original"};
}

auto MikuCsServer::HandleBackend(std::string_view /*body*/) -> std::pair<int, std::string> {
    return {200, "neural"};
}

auto MikuCsServer::HandleReport(std::string_view body) -> std::pair<int, std::string> {
    auto report = ParseIssueReportBody(body);
    if (report.range_end_ms <= report.range_start_ms) {
        return {400, "invalid range"};
    }

    const auto          take = FindTake(report.take_id);
    std::vector<float>  pcm;
    std::uint32_t       sr = 44100;
    const AcousticSnapshot* snap = nullptr;
    if (take.has_value()) {
        if (report.take_id.empty()) report.take_id = take->take_id;
        if (report.ja_text.empty()) report.ja_text = take->ja_text;
        if (report.zh_text.empty()) report.zh_text = take->zh_text;
        if (report.backend.empty()) report.backend = take->backend;
        if (report.style.empty()) report.style = take->style;
        if (report.voicebank.empty()) report.voicebank = take->voicebank;
        report.xsy_enabled = take->xsy_enabled;
        pcm                = take->pcm;
        sr                 = take->sample_rate;
        snap               = take->acoustics.get();
    }

    const auto saved = SaveDiagnosticIssueReport(report, pcm, sr, snap, m_Config.report_dir);
    if (!saved.ok) {
        return {500, saved.error};
    }

    std::cout << "[MikuCsServer] /report saved: " << saved.report_id
              << " (" << report.client_platform << ", tag=" << report.tag
              << ", range=" << std::fixed << std::setprecision(1) << report.range_start_ms
              << ".." << report.range_end_ms << "ms, phonemes=[" << saved.phonemes_summary << "])\n";
    return {200, std::format("report_id={}\nphonemes={}\nclip={}\n",
                             saved.report_id, saved.phonemes_summary, saved.clip_wav_path.generic_string())};
}

auto MikuCsServer::HandleListReports() -> std::string {
    std::ifstream idx(m_Config.report_dir / "index.jsonl");
    if (!idx) return {};
    std::deque<std::string> lines;
    std::string             line;
    while (std::getline(idx, line)) {
        if (!line.empty()) lines.push_back(std::move(line));
        if (lines.size() > 30) lines.pop_front();
    }
    std::string out;
    for (const auto& l : lines) {
        out += l;
        out.push_back('\n');
    }
    return out;
}

auto MikuCsServer::HandleTts(std::string_view body) -> std::pair<int, std::vector<std::byte>> {
    EmotionPreset emo = EmotionPreset::Happy;
    std::string   ja;
    std::string   zh;
    const auto    t1 = body.find('\t');
    if (t1 == std::string_view::npos) {
        ja = std::string(body);
    } else {
        emo           = ParseEmotionName(body.substr(0, t1));
        const auto t2 = body.find('\t', t1 + 1);
        if (t2 == std::string_view::npos) {
            ja = std::string(body.substr(t1 + 1));
        } else {
            ja = std::string(body.substr(t1 + 1, t2 - t1 - 1));
            zh = std::string(body.substr(t2 + 1));
        }
    }
    if (ja.empty()) {
        const std::string err = "empty text";
        const auto        b   = std::as_bytes(std::span<const char>(err.data(), err.size()));
        return {400, {b.begin(), b.end()}};
    }

    MikuTtsSynthesizedResult res;
    {
        std::lock_guard<std::mutex> lock(m_TtsMutex);
        res = m_Tts.SynthesizeSync(ja);
    }
    if (!res.ok) {
        const auto b = std::as_bytes(std::span<const char>(res.error.data(), res.error.size()));
        return {500, {b.begin(), b.end()}};
    }

    const auto take_id = ArchiveTake(res, ja, zh);

    CsSpeechSegment seg;
    seg.emotion      = emo;
    seg.sample_rate  = res.sample_rate;
    seg.duration_sec = static_cast<float>(res.duration_sec);
    seg.ttfa_ms      = static_cast<float>(res.ttfa_ms);
    seg.take_id      = take_id;
    seg.ja_text      = std::move(ja);
    seg.zh_text      = std::move(zh);
    seg.cues         = std::move(res.cues);
    seg.pcm16        = EncodeFloatToPcm16(res.pcm);
    if (!res.ref_pcm.empty()) {
        // Pack aligned guide original audio at half rate (22.05 kHz, 2-sample box filter) for snappy HTTPS transfer
        const std::size_t  n2 = res.ref_pcm.size() / 2;
        std::vector<float> ref_half(n2);
        for (std::size_t i = 0; i < n2; ++i) {
            ref_half[i] = 0.5f * (res.ref_pcm[2 * i] + res.ref_pcm[2 * i + 1]);
        }
        seg.ref_sample_rate = std::max<std::uint32_t>(8000u, res.sample_rate / 2u);
        seg.ref_pcm16       = EncodeFloatToPcm16(ref_half);
    }
    if (res.acoustics) {
        auto snap    = *res.acoustics;
        snap.take_id = take_id;
        seg.acoustics = std::move(snap);
    }

    std::cout << "[MikuCsServer] /tts ok: take=" << take_id << ", dur=" << std::fixed << std::setprecision(2) << seg.duration_sec
              << "s, ttfa=" << std::setprecision(1) << seg.ttfa_ms << "ms, pcm=" << (seg.pcm16.size() * 2) << "B\n";
    return {200, EncodeCsSegments(std::span<const CsSpeechSegment>(&seg, 1))};
}

auto MikuCsServer::HandleChat(std::string_view body) -> std::pair<int, std::vector<std::byte>> {
    std::string prompt(body);
    while (!prompt.empty() && (prompt.back() == '\r' || prompt.back() == '\n')) prompt.pop_back();
    if (prompt.empty()) {
        const std::string err = "empty prompt";
        const auto        b   = std::as_bytes(std::span<const char>(err.data(), err.size()));
        return {400, {b.begin(), b.end()}};
    }

    struct ReplyLine {
        EmotionPreset emo = EmotionPreset::Happy;
        std::string   ja;
        std::string   zh;
    };
    std::vector<ReplyLine> lines;
    std::string            llm_error;

    if (m_Config.enable_llm && m_Llm.IsRunning()) {
        std::lock_guard<std::mutex> lock(m_LlmMutex);
        (void)m_Llm.PollEvents();
        m_Llm.SendChat(prompt);

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(55);
        bool       done     = false;
        while (!done && std::chrono::steady_clock::now() < deadline && m_Running.load(std::memory_order_acquire)) {
            for (auto& ev : m_Llm.PollEvents()) {
                if (ev.kind == LiveBridgeEvent::Kind::ReplyLine) {
                    lines.push_back({.emo = ParseEmotionName(ev.a), .ja = std::move(ev.b), .zh = std::move(ev.c)});
                } else if (ev.kind == LiveBridgeEvent::Kind::Status) {
                    if (ev.a == "idle") {
                        done = true;
                        break;
                    }
                    if (ev.a == "error") {
                        llm_error = ev.b;
                        done      = true;
                        break;
                    }
                }
            }
            if (!done) std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }

    if (lines.empty()) {
        if (!llm_error.empty()) {
            std::cerr << "[MikuCsServer] LLM error: " << llm_error << " — falling back to built-in greeting.\n";
        }
        lines.push_back({
            .emo = EmotionPreset::Happy,
            .ja  = "こんにちは！ミクだよ、サーバーから元気に声を届けてるよ！",
            .zh  = "你好呀！我是初音，正在从服务器把声音传给你哦！",
        });
    }

    std::vector<CsSpeechSegment> segments;
    segments.reserve(lines.size());
    for (auto& line : lines) {
        MikuTtsSynthesizedResult res;
        {
            std::lock_guard<std::mutex> lock(m_TtsMutex);
            res = m_Tts.SynthesizeSync(line.ja);
        }
        if (!res.ok) continue;
        const auto      take_id = ArchiveTake(res, line.ja, line.zh);
        CsSpeechSegment seg;
        seg.emotion      = line.emo;
        seg.sample_rate  = res.sample_rate;
        seg.duration_sec = static_cast<float>(res.duration_sec);
        seg.ttfa_ms      = static_cast<float>(res.ttfa_ms);
        seg.take_id      = take_id;
        seg.ja_text      = std::move(line.ja);
        seg.zh_text      = std::move(line.zh);
        seg.cues         = std::move(res.cues);
        seg.pcm16        = EncodeFloatToPcm16(res.pcm);
        if (!res.ref_pcm.empty()) {
            const std::size_t  n2 = res.ref_pcm.size() / 2;
            std::vector<float> ref_half(n2);
            for (std::size_t i = 0; i < n2; ++i) {
                ref_half[i] = 0.5f * (res.ref_pcm[2 * i] + res.ref_pcm[2 * i + 1]);
            }
            seg.ref_sample_rate = std::max<std::uint32_t>(8000u, res.sample_rate / 2u);
            seg.ref_pcm16       = EncodeFloatToPcm16(ref_half);
        }
        if (res.acoustics) {
            auto snap     = *res.acoustics;
            snap.take_id  = take_id;
            seg.acoustics = std::move(snap);
        }
        segments.push_back(std::move(seg));
    }

    if (segments.empty()) {
        const std::string err = "TTS synthesis failed for chat reply";
        const auto        b   = std::as_bytes(std::span<const char>(err.data(), err.size()));
        return {500, {b.begin(), b.end()}};
    }
    std::cout << "[MikuCsServer] /chat ok: prompt=\"" << prompt << "\", segments=" << segments.size() << '\n';
    return {200, EncodeCsSegments(segments)};
}

void MikuCsServer::HandleClient(net_interop::SocketHandle client) {
    const auto req = ReadHttpRequest(client);
    if (!req) {
        net_interop::CloseSocket(client);
        return;
    }

    if (req->method == "OPTIONS") {
        SendHttpResponse(client, 200, "OK", "text/plain", {});
    } else if (!m_Config.auth_token.empty() && req->token != m_Config.auth_token) {
        const std::string msg = "Unauthorized";
        SendHttpResponse(client, 401, "Unauthorized", "text/plain",
                         std::as_bytes(std::span<const char>(msg.data(), msg.size())));
    } else if (req->method == "GET" && req->path == "/health") {
        const auto body = HandleHealth();
        SendHttpResponse(client, 200, "OK", "text/plain; charset=utf-8",
                         std::as_bytes(std::span<const char>(body.data(), body.size())));
    } else if (req->method == "GET" && req->path == "/reports") {
        const auto body = HandleListReports();
        SendHttpResponse(client, 200, "OK", "application/x-ndjson; charset=utf-8",
                         std::as_bytes(std::span<const char>(body.data(), body.size())));
    } else if (req->method == "POST" && req->path == "/style") {
        const auto [code, body] = HandleStyle(req->body);
        SendHttpResponse(client, code, code == 200 ? "OK" : "Bad Request", "text/plain; charset=utf-8",
                         std::as_bytes(std::span<const char>(body.data(), body.size())));
    } else if (req->method == "POST" && req->path == "/backend") {
        const auto [code, body] = HandleBackend(req->body);
        SendHttpResponse(client, code, code == 200 ? "OK" : "Bad Request", "text/plain; charset=utf-8",
                         std::as_bytes(std::span<const char>(body.data(), body.size())));
    } else if (req->method == "POST" && req->path == "/report") {
        const auto [code, body] = HandleReport(req->body);
        SendHttpResponse(client, code, code == 200 ? "OK" : "Bad Request", "text/plain; charset=utf-8",
                         std::as_bytes(std::span<const char>(body.data(), body.size())));
    } else if (req->method == "POST" && req->path == "/tts") {
        const auto [code, body] = HandleTts(req->body);
        SendHttpResponse(client, code, code == 200 ? "OK" : "Error",
                         code == 200 ? "application/octet-stream" : "text/plain; charset=utf-8", body);
    } else if (req->method == "POST" && req->path == "/chat") {
        const auto [code, body] = HandleChat(req->body);
        SendHttpResponse(client, code, code == 200 ? "OK" : "Error",
                         code == 200 ? "application/octet-stream" : "text/plain; charset=utf-8", body);
    } else {
        const std::string msg = "Not Found";
        SendHttpResponse(client, 404, "Not Found", "text/plain",
                         std::as_bytes(std::span<const char>(msg.data(), msg.size())));
    }
    net_interop::CloseSocket(client);
}

}  // namespace hitagi::examples::miku
