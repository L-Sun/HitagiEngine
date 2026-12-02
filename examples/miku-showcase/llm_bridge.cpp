export module miku_showcase:llm_bridge;

import std;
import :expression;

export namespace hitagi::examples::miku {

struct LiveSpeakEvent {
    EmotionPreset            emotion = EmotionPreset::Happy;
    double                   duration_sec = 0.0;
    double                   ttfa_ms = 0.0;
    std::string              ja_text;
    std::string              zh_text;
    std::vector<SyllableCue> cues;
};

struct LiveBridgeEvent {
    enum struct Kind : std::uint8_t {
        Ready = 0,
        Status,
        Subtitle,
        ReplyLine,
        Speak,
        StopSpeech,
    };
    Kind           kind            = Kind::Status;
    std::string    a;
    std::string    b;
    std::string    c;
    bool           interrupt_first = false;
    LiveSpeakEvent speak{};
};

auto ParseEmotionName(std::string_view text) noexcept -> EmotionPreset;
auto ParseCompactVisemes(std::string_view encoded) -> std::vector<SyllableCue>;

// Zero-dependency UTF-8 mailbox bridge to tools/miku_llm_bridge.py (OpenAI Codex profile).
class LiveLlmBridge final {
public:
    LiveLlmBridge() = default;
    ~LiveLlmBridge();

    LiveLlmBridge(const LiveLlmBridge&)            = delete;
    LiveLlmBridge& operator=(const LiveLlmBridge&) = delete;

    void Start(std::filesystem::path ipc_dir, bool spawn_worker = true, int web_port = 18391);
    void Stop();

    bool IsRunning() const noexcept { return m_Running; }
    bool IsReady() const noexcept { return m_Ready; }
    auto StatusText() const noexcept -> std::string_view { return m_Status; }
    auto ModelName() const noexcept -> std::string_view { return m_Model; }

    void SendChat(std::string_view user_text);
    void Interrupt();
    void ClearHistory();

    auto PollEvents() -> std::vector<LiveBridgeEvent>;

private:
    void WriteInboxLine(std::string_view line);

    std::filesystem::path m_IpcDir;
    std::filesystem::path m_InboxPath;
    std::filesystem::path m_OutboxPath;
    std::uintmax_t        m_OutboxOffset = 0;
    bool                  m_Running      = false;
    bool                  m_Ready        = false;
    bool                  m_Spawned      = false;
    std::string           m_Model        = "gpt-6-astra";
    std::string           m_Status       = "Offline";
    std::thread           m_WorkerThread;
};

}  // namespace hitagi::examples::miku

namespace hitagi::examples::miku {

auto ParseEmotionName(std::string_view text) noexcept -> EmotionPreset {
    const auto eq_ci = [](std::string_view a, std::string_view b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        return true;
    };
    if (eq_ci(text, "Happy")) return EmotionPreset::Happy;
    if (eq_ci(text, "Surprised")) return EmotionPreset::Surprised;
    if (eq_ci(text, "Shy")) return EmotionPreset::Shy;
    if (eq_ci(text, "Sad")) return EmotionPreset::Sad;
    if (eq_ci(text, "Angry")) return EmotionPreset::Angry;
    if (eq_ci(text, "Wink")) return EmotionPreset::Wink;
    if (eq_ci(text, "Starry")) return EmotionPreset::Starry;
    return EmotionPreset::Neutral;
}

auto ParseCompactVisemes(std::string_view encoded) -> std::vector<SyllableCue> {
    std::vector<SyllableCue> out;
    std::size_t              pos = 0;
    while (pos < encoded.size()) {
        std::size_t semi = encoded.find(';', pos);
        if (semi == std::string_view::npos) semi = encoded.size();
        const auto item = encoded.substr(pos, semi - pos);
        pos             = semi + 1;
        if (item.empty()) continue;

        const auto c1 = item.find(',');
        const auto c2 = (c1 == std::string_view::npos) ? std::string_view::npos : item.find(',', c1 + 1);
        const auto c3 = (c2 == std::string_view::npos) ? std::string_view::npos : item.find(',', c2 + 1);
        if (c1 == std::string_view::npos || c2 == std::string_view::npos || c3 == std::string_view::npos) continue;

        double start_ms = 0.0, end_ms = 0.0;
        float  peak = 0.85f;
        try {
            start_ms = std::stod(std::string(item.substr(0, c1)));
            end_ms   = std::stod(std::string(item.substr(c1 + 1, c2 - c1 - 1)));
            peak     = std::stof(std::string(item.substr(c3 + 1)));
        } catch (...) {
            continue;
        }
        const auto vtok = item.substr(c2 + 1, c3 - c2 - 1);
        Viseme     v    = Viseme::Silent;
        if (!vtok.empty()) {
            switch (vtok[0]) {
                case 'A': v = Viseme::A; break;
                case 'I': v = Viseme::I; break;
                case 'U': v = Viseme::U; break;
                case 'E': v = Viseme::E; break;
                case 'O': v = Viseme::O; break;
                default: break;
            }
        }
        if (v != Viseme::Silent && end_ms > start_ms) {
            out.push_back({.start = start_ms * 0.001, .end = end_ms * 0.001, .viseme = v, .peak = std::clamp(peak, 0.0f, 1.0f)});
        }
    }
    return out;
}

auto SplitTabs(std::string_view line) -> std::vector<std::string> {
    std::vector<std::string> parts;
    std::size_t              pos = 0;
    while (pos <= line.size()) {
        const auto tab = line.find('\t', pos);
        if (tab == std::string_view::npos) {
            parts.emplace_back(line.substr(pos));
            break;
        }
        parts.emplace_back(line.substr(pos, tab - pos));
        pos = tab + 1;
    }
    return parts;
}

auto SanitizeForTabProtocol(std::string_view s) -> std::string {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\t' || c == '\r' || c == '\n')
            out.push_back(' ');
        else
            out.push_back(c);
    }
    return out;
}

LiveLlmBridge::~LiveLlmBridge() { Stop(); }

void LiveLlmBridge::Start(std::filesystem::path ipc_dir, bool spawn_worker, int web_port) {
    Stop();
    m_IpcDir       = std::move(ipc_dir);
    m_InboxPath    = m_IpcDir / "inbox.txt";
    m_OutboxPath   = m_IpcDir / "outbox.txt";
    m_OutboxOffset = 0;
    m_Ready        = false;
    m_Running      = true;
    m_Status       = "Starting OpenAI LLM bridge...";

    std::error_code ec;
    std::filesystem::create_directories(m_IpcDir, ec);
    if (spawn_worker) {
        { std::ofstream(m_InboxPath, std::ios::binary | std::ios::trunc); }
        { std::ofstream(m_OutboxPath, std::ios::binary | std::ios::trunc); }
        m_Spawned = true;
        const auto cmd = std::format(
            "python examples/miku-showcase/tools/miku_llm_bridge.py --ipc-dir=\"{}\" --web-port={}",
            m_IpcDir.string(), web_port);
        m_WorkerThread = std::thread([cmd] {
            [[maybe_unused]] const int rc = std::system(cmd.c_str());
        });
    }
}

void LiveLlmBridge::Stop() {
    if (!m_Running) return;
    if (m_Spawned) {
        WriteInboxLine("SHUTDOWN");
        if (m_WorkerThread.joinable()) m_WorkerThread.join();
    }
    m_Running = false;
    m_Ready   = false;
    m_Spawned = false;
    m_Status  = "Offline";
}

void LiveLlmBridge::WriteInboxLine(std::string_view line) {
    if (!m_Running) return;
    std::ofstream out(m_InboxPath, std::ios::binary | std::ios::app);
    if (!out) return;
    out.write(line.data(), static_cast<std::streamsize>(line.size()));
    out.put('\n');
    out.flush();
}

void LiveLlmBridge::SendChat(std::string_view user_text) {
    const auto clean = SanitizeForTabProtocol(user_text);
    if (clean.empty()) return;
    m_Status = "Thinking...";
    WriteInboxLine(std::format("CHAT\t{}", clean));
}

void LiveLlmBridge::Interrupt() { WriteInboxLine("INTERRUPT"); }

void LiveLlmBridge::ClearHistory() { WriteInboxLine("CLEAR"); }

auto LiveLlmBridge::PollEvents() -> std::vector<LiveBridgeEvent> {
    std::vector<LiveBridgeEvent> events;
    if (!m_Running) return events;

    std::error_code ec;
    if (!std::filesystem::exists(m_OutboxPath, ec)) return events;
    const auto sz = std::filesystem::file_size(m_OutboxPath, ec);
    if (ec || sz == 0) return events;
    if (sz < m_OutboxOffset) m_OutboxOffset = 0;
    if (sz == m_OutboxOffset) return events;

    std::ifstream in(m_OutboxPath, std::ios::binary);
    if (!in) return events;
    in.seekg(static_cast<std::streamoff>(m_OutboxOffset));
    std::string chunk(static_cast<std::size_t>(sz - m_OutboxOffset), '\0');
    in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    const auto got = static_cast<std::size_t>(in.gcount());
    chunk.resize(got);

    // Only advance offset past the last complete newline so partial writes are never torn.
    const auto last_nl = chunk.rfind('\n');
    if (last_nl == std::string::npos) return events;
    m_OutboxOffset += last_nl + 1;
    chunk.resize(last_nl + 1);

    std::size_t pos = 0;
    while (pos < chunk.size()) {
        const auto nl = chunk.find('\n', pos);
        if (nl == std::string::npos) break;
        std::string_view line(chunk.data() + pos, nl - pos);
        pos = nl + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;

        const auto parts = SplitTabs(line);
        if (parts.empty()) continue;
        const auto& cmd = parts[0];
        if (cmd == "READY" && parts.size() >= 2) {
            m_Model = parts[1];
            m_Ready = true;
            events.push_back({.kind = LiveBridgeEvent::Kind::Ready, .a = m_Model});
        } else if (cmd == "STATUS" && parts.size() >= 3) {
            m_Status = parts[2];
            events.push_back({.kind = LiveBridgeEvent::Kind::Status, .a = parts[1], .b = parts[2]});
        } else if (cmd == "REPLY" && parts.size() >= 4) {
            const bool first = (parts.size() >= 5 && parts[4] == "1");
            events.push_back({.kind = LiveBridgeEvent::Kind::ReplyLine, .a = parts[1], .b = parts[2], .c = parts[3], .interrupt_first = first});
        } else if (cmd == "SUBTITLE" && parts.size() >= 4) {
            events.push_back({.kind = LiveBridgeEvent::Kind::Subtitle, .a = parts[1], .b = parts[2], .c = parts[3]});
        } else if (cmd == "SPEAK" && parts.size() >= 7) {
            LiveSpeakEvent ev;
            ev.emotion = ParseEmotionName(parts[1]);
            try {
                ev.duration_sec = std::stod(parts[2]) * 0.001;
                ev.ttfa_ms      = std::stod(parts[3]);
            } catch (...) {
            }
            ev.ja_text = parts[4];
            ev.zh_text = parts[5];
            ev.cues    = ParseCompactVisemes(parts[6]);
            events.push_back({.kind = LiveBridgeEvent::Kind::Speak, .speak = std::move(ev)});
        } else if (cmd == "STOP_SPEECH") {
            events.push_back({.kind = LiveBridgeEvent::Kind::StopSpeech});
        }
    }
    return events;
}

}  // namespace hitagi::examples::miku
