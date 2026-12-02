export module miku_showcase:cs_protocol;

import std;
import :expression;

export namespace hitagi::examples::miku {

enum class SynthBackend : std::uint8_t {
    Vsynth = 0,  // Zero-vocoder real-waveform pitch-synchronous OLA + 3-bank XSY
    World,       // WORLD vocoder concatenative baseline
    Neural,      // Pure DirectML ONNX Neural Timbre Transfer (VOICEVOX speech + Miku V4X RVC v2 48kHz)
};

inline auto SynthBackendName(SynthBackend b) noexcept -> std::string_view {
    switch (b) {
        case SynthBackend::Vsynth: return "vsynth";
        case SynthBackend::World:  return "world";
        case SynthBackend::Neural: return "neural";
    }
    return "vsynth";
}

inline auto ParseSynthBackend(std::string_view s) noexcept -> SynthBackend {
    if (s == "world" || s == "WORLD") return SynthBackend::World;
    if (s == "neural" || s == "Neural" || s == "NEURAL" || s == "rvc" || s == "RVC") return SynthBackend::Neural;
    return SynthBackend::Vsynth;
}

struct AcousticPhonemeSpan {
    std::string label;
    double      start_ms    = 0.0;
    double      end_ms      = 0.0;
    bool        is_vowel    = false;
    bool        is_voiced   = true;
    bool        is_devoiced = false;
    bool        is_pause    = false;
    bool        is_raw_cons = false;
};

struct AcousticSnapshot {
    std::uint64_t id               = 0;
    SynthBackend  backend          = SynthBackend::Vsynth;
    std::string   take_id;
    std::string   text;
    std::string   voicebank_name;
    bool          xsy_enabled      = true;
    std::uint32_t sample_rate      = 44100;
    double        duration_ms      = 0.0;
    double        synth_ms         = 0.0;
    double        ttfa_ms          = 0.0;
    double        rtf              = 0.0;
    double        rms              = 0.0;
    double        peak             = 0.0;
    double        local_crest      = 0.0;
    std::size_t   total_grains     = 0;
    std::size_t   diphone_hits     = 0;
    std::size_t   triphone_hits    = 0;
    std::size_t   xsy_soft_grains  = 0;
    std::size_t   xsy_solid_grains = 0;
    std::size_t   raw_cons_splices = 0;

    std::vector<float> wave_min;
    std::vector<float> wave_max;

    std::uint32_t      spec_cols = 0;
    std::uint32_t      spec_rows = 0;
    std::vector<float> spec_mag;

    double                    frame_period_ms = 5.0;
    std::vector<float>        f0_hz;
    std::vector<std::uint8_t> voiced;
    std::vector<float>        rel_log_energy;
    std::vector<float>        brightness_delta;
    std::vector<float>        breathiness_delta;
    std::vector<float>        xsy_soft;
    std::vector<float>        xsy_solid;

    std::vector<AcousticPhonemeSpan> spans;
};

struct TimelineClip {
    std::uint64_t                             clip_id     = 0;
    double                                    start_sec   = 0.0;
    double                                    end_sec     = 0.0;
    std::shared_ptr<const AcousticSnapshot>   snapshot;
    std::shared_ptr<const std::vector<float>> pcm;
    std::uint32_t                             sample_rate = 44100;
    std::string                               take_id;
    std::string                               ja_text;
    std::string                               zh_text;
    std::string                               style;
    std::string                               backend;
    std::string                               voicebank;
};

struct TimelineState {
    std::uint64_t             revision     = 0;
    double                    total_sec    = 0.0;
    double                    playhead_sec = -1.0;
    bool                      is_playing   = false;
    bool                      is_paused    = false;
    std::vector<TimelineClip> clips;
};

struct AcousticIssueReport {
    std::string take_id;
    std::string client_platform = "desktop";  // "desktop" or "android"
    std::string backend         = "vsynth";
    std::string style           = "original";
    std::string voicebank;
    bool        xsy_enabled     = true;
    std::string ja_text;
    std::string zh_text;
    double      duration_ms     = 0.0;
    double      range_start_ms  = 0.0;
    double      range_end_ms    = 0.0;
    std::string tag             = "pop";      // "pop", "pitch", "timbre", "cut", "noise"
    std::string note;
};

struct CsSpeechSegment {
    EmotionPreset                   emotion      = EmotionPreset::Happy;
    std::uint32_t                   sample_rate  = 44100;
    float                           duration_sec = 0.0f;
    float                           ttfa_ms      = 0.0f;
    std::string                     take_id;
    std::string                     ja_text;
    std::string                     zh_text;
    std::vector<SyllableCue>        cues;
    std::vector<std::int16_t>       pcm16;
    std::optional<AcousticSnapshot> acoustics;
    std::uint32_t                   ref_sample_rate = 0;
    std::vector<std::int16_t>       ref_pcm16;
};

struct CsServerHealth {
    bool        ok       = false;
    bool        gpu_mode = false;
    std::string model;
    std::string style;
    std::string backend;
    std::string voicebank;
    std::string error;
};

auto EncodeCsSegments(std::span<const CsSpeechSegment> segments) -> std::vector<std::byte>;
auto DecodeCsSegments(std::span<const std::byte> data) -> std::vector<CsSpeechSegment>;
auto EncodeFloatToPcm16(std::span<const float> pcm) -> std::vector<std::int16_t>;
auto DecodePcm16ToFloat(std::span<const std::int16_t> pcm16) -> std::vector<float>;
auto FormatCsHealthBody(const CsServerHealth& health) -> std::string;
auto ParseCsHealthBody(std::string_view body) -> CsServerHealth;
auto FormatIssueReportBody(const AcousticIssueReport& report) -> std::string;
auto ParseIssueReportBody(std::string_view body) -> AcousticIssueReport;

}  // namespace hitagi::examples::miku

namespace hitagi::examples::miku {

namespace cs_detail {

template <typename T>
void WritePod(std::vector<std::byte>& out, const T& value) {
    const auto* ptr = reinterpret_cast<const std::byte*>(&value);
    out.insert(out.end(), ptr, ptr + sizeof(T));
}

template <typename T>
bool ReadPod(std::span<const std::byte> in, std::size_t& offset, T& value) {
    if (offset + sizeof(T) > in.size()) return false;
    std::memcpy(&value, in.data() + offset, sizeof(T));
    offset += sizeof(T);
    return true;
}

void WriteString(std::vector<std::byte>& out, std::string_view s) {
    const std::uint32_t len = static_cast<std::uint32_t>(s.size());
    WritePod(out, len);
    if (len > 0) {
        const auto* ptr = reinterpret_cast<const std::byte*>(s.data());
        out.insert(out.end(), ptr, ptr + len);
    }
}

bool ReadString(std::span<const std::byte> in, std::size_t& offset, std::string& s) {
    std::uint32_t len = 0;
    if (!ReadPod(in, offset, len)) return false;
    if (len > (16u << 20) || offset + len > in.size()) return false;
    s.assign(reinterpret_cast<const char*>(in.data() + offset), len);
    offset += len;
    return true;
}

void WriteFloatVec(std::vector<std::byte>& out, const std::vector<float>& v) {
    const std::uint32_t n = static_cast<std::uint32_t>(v.size());
    WritePod(out, n);
    if (n > 0) {
        const auto* ptr = reinterpret_cast<const std::byte*>(v.data());
        out.insert(out.end(), ptr, ptr + static_cast<std::size_t>(n) * sizeof(float));
    }
}

bool ReadFloatVec(std::span<const std::byte> in, std::size_t& offset, std::vector<float>& v, std::uint32_t max_len = 262144u) {
    std::uint32_t n = 0;
    if (!ReadPod(in, offset, n) || n > max_len) return false;
    const std::size_t bytes = static_cast<std::size_t>(n) * sizeof(float);
    if (offset + bytes > in.size()) return false;
    v.resize(n);
    if (bytes > 0) {
        std::memcpy(v.data(), in.data() + offset, bytes);
        offset += bytes;
    }
    return true;
}

void WriteU8Vec(std::vector<std::byte>& out, const std::vector<std::uint8_t>& v) {
    const std::uint32_t n = static_cast<std::uint32_t>(v.size());
    WritePod(out, n);
    if (n > 0) {
        const auto* ptr = reinterpret_cast<const std::byte*>(v.data());
        out.insert(out.end(), ptr, ptr + n);
    }
}

bool ReadU8Vec(std::span<const std::byte> in, std::size_t& offset, std::vector<std::uint8_t>& v, std::uint32_t max_len = 262144u) {
    std::uint32_t n = 0;
    if (!ReadPod(in, offset, n) || n > max_len) return false;
    if (offset + n > in.size()) return false;
    v.resize(n);
    if (n > 0) {
        std::memcpy(v.data(), in.data() + offset, n);
        offset += n;
    }
    return true;
}

void WriteAcousticSnapshot(std::vector<std::byte>& out, const AcousticSnapshot& snap) {
    WritePod(out, snap.id);
    WritePod(out, static_cast<std::uint8_t>(snap.backend));
    WritePod(out, static_cast<std::uint8_t>(snap.xsy_enabled ? 1 : 0));
    WritePod(out, snap.sample_rate);
    WriteString(out, snap.take_id);
    WriteString(out, snap.text);
    WriteString(out, snap.voicebank_name);
    WritePod(out, static_cast<float>(snap.duration_ms));
    WritePod(out, static_cast<float>(snap.synth_ms));
    WritePod(out, static_cast<float>(snap.ttfa_ms));
    WritePod(out, static_cast<float>(snap.rtf));
    WritePod(out, static_cast<float>(snap.rms));
    WritePod(out, static_cast<float>(snap.peak));
    WritePod(out, static_cast<float>(snap.local_crest));
    WritePod(out, static_cast<std::uint32_t>(snap.total_grains));
    WritePod(out, static_cast<std::uint32_t>(snap.xsy_soft_grains));
    WritePod(out, static_cast<std::uint32_t>(snap.xsy_solid_grains));
    WritePod(out, static_cast<std::uint32_t>(snap.raw_cons_splices));

    WriteFloatVec(out, snap.wave_min);
    WriteFloatVec(out, snap.wave_max);
    WritePod(out, snap.spec_cols);
    WritePod(out, snap.spec_rows);
    // Compact u8 spectrogram quantization (4x smaller over network!)
    std::vector<std::uint8_t> spec_q(snap.spec_mag.size());
    for (std::size_t i = 0; i < snap.spec_mag.size(); ++i) {
        spec_q[i] = static_cast<std::uint8_t>(std::clamp(snap.spec_mag[i] * 255.0f + 0.5f, 0.0f, 255.0f));
    }
    WriteU8Vec(out, spec_q);

    WritePod(out, static_cast<float>(snap.frame_period_ms));
    WriteFloatVec(out, snap.f0_hz);
    WriteU8Vec(out, snap.voiced);
    WriteFloatVec(out, snap.brightness_delta);
    WriteFloatVec(out, snap.xsy_soft);
    WriteFloatVec(out, snap.xsy_solid);

    const std::uint32_t n_spans = static_cast<std::uint32_t>(snap.spans.size());
    WritePod(out, n_spans);
    for (const auto& sp : snap.spans) {
        WriteString(out, sp.label);
        WritePod(out, static_cast<float>(sp.start_ms));
        WritePod(out, static_cast<float>(sp.end_ms));
        const std::uint8_t flags =
            (sp.is_vowel ? 1u : 0u) |
            (sp.is_voiced ? 2u : 0u) |
            (sp.is_devoiced ? 4u : 0u) |
            (sp.is_pause ? 8u : 0u) |
            (sp.is_raw_cons ? 16u : 0u);
        WritePod(out, flags);
    }
}

bool ReadAcousticSnapshot(std::span<const std::byte> in, std::size_t& offset, AcousticSnapshot& snap) {
    std::uint8_t  be = 0, xsy = 0;
    float         dur = 0, synth = 0, ttfa = 0, rtf = 0, rms = 0, peak = 0, crest = 0, fperiod = 5.0f;
    std::uint32_t grains = 0, soft_g = 0, solid_g = 0, raw_c = 0;

    if (!ReadPod(in, offset, snap.id) ||
        !ReadPod(in, offset, be) ||
        !ReadPod(in, offset, xsy) ||
        !ReadPod(in, offset, snap.sample_rate) ||
        !ReadString(in, offset, snap.take_id) ||
        !ReadString(in, offset, snap.text) ||
        !ReadString(in, offset, snap.voicebank_name) ||
        !ReadPod(in, offset, dur) ||
        !ReadPod(in, offset, synth) ||
        !ReadPod(in, offset, ttfa) ||
        !ReadPod(in, offset, rtf) ||
        !ReadPod(in, offset, rms) ||
        !ReadPod(in, offset, peak) ||
        !ReadPod(in, offset, crest) ||
        !ReadPod(in, offset, grains) ||
        !ReadPod(in, offset, soft_g) ||
        !ReadPod(in, offset, solid_g) ||
        !ReadPod(in, offset, raw_c)) {
        return false;
    }

    snap.backend          = (be == 2) ? SynthBackend::Neural : ((be == 1) ? SynthBackend::World : SynthBackend::Vsynth);
    snap.xsy_enabled      = (xsy != 0);
    snap.duration_ms      = static_cast<double>(dur);
    snap.synth_ms         = static_cast<double>(synth);
    snap.ttfa_ms          = static_cast<double>(ttfa);
    snap.rtf              = static_cast<double>(rtf);
    snap.rms              = static_cast<double>(rms);
    snap.peak             = static_cast<double>(peak);
    snap.local_crest      = static_cast<double>(crest);
    snap.total_grains     = grains;
    snap.xsy_soft_grains  = soft_g;
    snap.xsy_solid_grains = solid_g;
    snap.raw_cons_splices = raw_c;

    std::vector<std::uint8_t> spec_q;
    if (!ReadFloatVec(in, offset, snap.wave_min, 8192u) ||
        !ReadFloatVec(in, offset, snap.wave_max, 8192u) ||
        !ReadPod(in, offset, snap.spec_cols) ||
        !ReadPod(in, offset, snap.spec_rows) ||
        !ReadU8Vec(in, offset, spec_q, 65536u) ||
        !ReadPod(in, offset, fperiod) ||
        !ReadFloatVec(in, offset, snap.f0_hz, 32768u) ||
        !ReadU8Vec(in, offset, snap.voiced, 32768u) ||
        !ReadFloatVec(in, offset, snap.brightness_delta, 32768u) ||
        !ReadFloatVec(in, offset, snap.xsy_soft, 32768u) ||
        !ReadFloatVec(in, offset, snap.xsy_solid, 32768u)) {
        return false;
    }
    snap.frame_period_ms = static_cast<double>(fperiod);
    snap.spec_mag.resize(spec_q.size());
    for (std::size_t i = 0; i < spec_q.size(); ++i) {
        snap.spec_mag[i] = static_cast<float>(spec_q[i]) / 255.0f;
    }

    std::uint32_t n_spans = 0;
    if (!ReadPod(in, offset, n_spans) || n_spans > 4096u) return false;
    snap.spans.reserve(n_spans);
    for (std::uint32_t i = 0; i < n_spans; ++i) {
        AcousticPhonemeSpan sp;
        float               s_ms = 0, e_ms = 0;
        std::uint8_t        flags = 0;
        if (!ReadString(in, offset, sp.label) ||
            !ReadPod(in, offset, s_ms) ||
            !ReadPod(in, offset, e_ms) ||
            !ReadPod(in, offset, flags)) {
            return false;
        }
        sp.start_ms    = static_cast<double>(s_ms);
        sp.end_ms      = static_cast<double>(e_ms);
        sp.is_vowel    = (flags & 1u) != 0;
        sp.is_voiced   = (flags & 2u) != 0;
        sp.is_devoiced = (flags & 4u) != 0;
        sp.is_pause    = (flags & 8u) != 0;
        sp.is_raw_cons = (flags & 16u) != 0;
        snap.spans.push_back(std::move(sp));
    }
    return true;
}

auto EscapeField(std::string_view s) -> std::string {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\\') out += "\\\\";
        else out.push_back(c);
    }
    return out;
}

auto UnescapeField(std::string_view s) -> std::string {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char nx = s[i + 1];
            if (nx == 'n') {
                out.push_back('\n');
                ++i;
                continue;
            }
            if (nx == 'r') {
                out.push_back('\r');
                ++i;
                continue;
            }
            if (nx == '\\') {
                out.push_back('\\');
                ++i;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

}  // namespace cs_detail

auto EncodeFloatToPcm16(std::span<const float> pcm) -> std::vector<std::int16_t> {
    std::vector<std::int16_t> out(pcm.size());
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        const float v = std::clamp(pcm[i], -1.0f, 1.0f);
        out[i]        = static_cast<std::int16_t>(std::lround(v * 32767.0f));
    }
    return out;
}

auto DecodePcm16ToFloat(std::span<const std::int16_t> pcm16) -> std::vector<float> {
    std::vector<float> out(pcm16.size());
    constexpr float    kInv = 1.0f / 32768.0f;
    for (std::size_t i = 0; i < pcm16.size(); ++i) {
        out[i] = static_cast<float>(pcm16[i]) * kInv;
    }
    return out;
}

auto EncodeCsSegments(std::span<const CsSpeechSegment> segments) -> std::vector<std::byte> {
    std::vector<std::byte> out;
    out.reserve(8192);
    const char magic[4] = {'M', 'K', 'C', 'S'};
    cs_detail::WritePod(out, magic);
    const std::uint32_t version = 3;
    const std::uint32_t count   = static_cast<std::uint32_t>(segments.size());
    cs_detail::WritePod(out, version);
    cs_detail::WritePod(out, count);

    for (const auto& seg : segments) {
        cs_detail::WritePod(out, static_cast<std::uint32_t>(seg.emotion));
        cs_detail::WritePod(out, seg.sample_rate);
        cs_detail::WritePod(out, seg.duration_sec);
        cs_detail::WritePod(out, seg.ttfa_ms);
        cs_detail::WriteString(out, seg.ja_text);
        cs_detail::WriteString(out, seg.zh_text);

        const std::uint32_t cue_count = static_cast<std::uint32_t>(seg.cues.size());
        cs_detail::WritePod(out, cue_count);
        for (const auto& c : seg.cues) {
            cs_detail::WritePod(out, static_cast<float>(c.start));
            cs_detail::WritePod(out, static_cast<float>(c.end));
            cs_detail::WritePod(out, static_cast<std::uint32_t>(c.viseme));
            cs_detail::WritePod(out, c.peak);
        }

        const std::uint32_t pcm_count = static_cast<std::uint32_t>(seg.pcm16.size());
        cs_detail::WritePod(out, pcm_count);
        if (pcm_count > 0) {
            const auto* ptr = reinterpret_cast<const std::byte*>(seg.pcm16.data());
            out.insert(out.end(), ptr, ptr + static_cast<std::size_t>(pcm_count) * sizeof(std::int16_t));
        }

        // MKCS v2 extension: server take_id + optional AcousticSnapshot
        cs_detail::WriteString(out, seg.take_id);
        const std::uint8_t has_ac = seg.acoustics.has_value() ? 1u : 0u;
        cs_detail::WritePod(out, has_ac);
        if (seg.acoustics.has_value()) {
            cs_detail::WriteAcousticSnapshot(out, *seg.acoustics);
        }

        // MKCS v3 extension: optional aligned reference (VOICEVOX guide original) PCM16
        const std::uint32_t ref_count = static_cast<std::uint32_t>(seg.ref_pcm16.size());
        cs_detail::WritePod(out, seg.ref_sample_rate);
        cs_detail::WritePod(out, ref_count);
        if (ref_count > 0) {
            const auto* ptr = reinterpret_cast<const std::byte*>(seg.ref_pcm16.data());
            out.insert(out.end(), ptr, ptr + static_cast<std::size_t>(ref_count) * sizeof(std::int16_t));
        }
    }
    return out;
}

auto DecodeCsSegments(std::span<const std::byte> data) -> std::vector<CsSpeechSegment> {
    std::size_t   offset  = 0;
    char          magic[4]{};
    std::uint32_t version = 0;
    std::uint32_t count   = 0;
    if (!cs_detail::ReadPod(data, offset, magic) ||
        magic[0] != 'M' || magic[1] != 'K' || magic[2] != 'C' || magic[3] != 'S' ||
        !cs_detail::ReadPod(data, offset, version) || (version < 1 || version > 3) ||
        !cs_detail::ReadPod(data, offset, count) || count > 64) {
        return {};
    }

    std::vector<CsSpeechSegment> segments;
    segments.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        CsSpeechSegment seg;
        std::uint32_t   emo_u32 = 0;
        if (!cs_detail::ReadPod(data, offset, emo_u32) ||
            !cs_detail::ReadPod(data, offset, seg.sample_rate) ||
            !cs_detail::ReadPod(data, offset, seg.duration_sec) ||
            !cs_detail::ReadPod(data, offset, seg.ttfa_ms) ||
            !cs_detail::ReadString(data, offset, seg.ja_text) ||
            !cs_detail::ReadString(data, offset, seg.zh_text)) {
            return {};
        }
        seg.emotion = static_cast<EmotionPreset>(std::min<std::uint32_t>(emo_u32, 7u));

        std::uint32_t cue_count = 0;
        if (!cs_detail::ReadPod(data, offset, cue_count) || cue_count > 4096) return {};
        seg.cues.reserve(cue_count);
        for (std::uint32_t j = 0; j < cue_count; ++j) {
            float         start = 0.0f, end = 0.0f, peak = 0.85f;
            std::uint32_t vis = 0;
            if (!cs_detail::ReadPod(data, offset, start) ||
                !cs_detail::ReadPod(data, offset, end) ||
                !cs_detail::ReadPod(data, offset, vis) ||
                !cs_detail::ReadPod(data, offset, peak)) {
                return {};
            }
            seg.cues.push_back({
                .start  = static_cast<double>(start),
                .end    = static_cast<double>(end),
                .viseme = static_cast<Viseme>(std::min<std::uint32_t>(vis, 5u)),
                .peak   = std::clamp(peak, 0.0f, 1.0f),
            });
        }

        std::uint32_t pcm_count = 0;
        if (!cs_detail::ReadPod(data, offset, pcm_count) || pcm_count > (44100u * 120u)) return {};
        const std::size_t pcm_bytes = static_cast<std::size_t>(pcm_count) * sizeof(std::int16_t);
        if (offset + pcm_bytes > data.size()) return {};
        seg.pcm16.resize(pcm_count);
        if (pcm_bytes > 0) {
            std::memcpy(seg.pcm16.data(), data.data() + offset, pcm_bytes);
            offset += pcm_bytes;
        }

        if (version >= 2) {
            std::uint8_t has_ac = 0;
            if (!cs_detail::ReadString(data, offset, seg.take_id) ||
                !cs_detail::ReadPod(data, offset, has_ac)) {
                return {};
            }
            if (has_ac != 0) {
                AcousticSnapshot snap;
                if (!cs_detail::ReadAcousticSnapshot(data, offset, snap)) return {};
                if (snap.take_id.empty()) snap.take_id = seg.take_id;
                seg.acoustics = std::move(snap);
            }
        }
        if (version >= 3) {
            std::uint32_t ref_count = 0;
            if (!cs_detail::ReadPod(data, offset, seg.ref_sample_rate) ||
                !cs_detail::ReadPod(data, offset, ref_count) ||
                ref_count > (44100u * 120u)) {
                return {};
            }
            const std::size_t ref_bytes = static_cast<std::size_t>(ref_count) * sizeof(std::int16_t);
            if (offset + ref_bytes > data.size()) return {};
            seg.ref_pcm16.resize(ref_count);
            if (ref_bytes > 0) {
                std::memcpy(seg.ref_pcm16.data(), data.data() + offset, ref_bytes);
                offset += ref_bytes;
            }
        }
        segments.push_back(std::move(seg));
    }
    return segments;
}

auto FormatCsHealthBody(const CsServerHealth& health) -> std::string {
    return std::format(
        "ok={}\ngpu={}\nmodel={}\nstyle={}\nbackend={}\nvoicebank={}\nerror={}\n",
        health.ok ? 1 : 0,
        health.gpu_mode ? 1 : 0,
        health.model,
        health.style,
        health.backend,
        health.voicebank,
        health.error);
}

auto ParseCsHealthBody(std::string_view body) -> CsServerHealth {
    CsServerHealth out;
    std::size_t    pos = 0;
    while (pos < body.size()) {
        std::size_t nl = body.find('\n', pos);
        if (nl == std::string_view::npos) nl = body.size();
        auto line = body.substr(pos, nl - pos);
        pos       = nl + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const auto eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const auto key = line.substr(0, eq);
        const auto val = line.substr(eq + 1);
        if (key == "ok") out.ok = (val == "1" || val == "true");
        else if (key == "gpu") out.gpu_mode = (val == "1" || val == "true");
        else if (key == "model") out.model = std::string(val);
        else if (key == "style") out.style = std::string(val);
        else if (key == "backend") out.backend = std::string(val);
        else if (key == "voicebank") out.voicebank = std::string(val);
        else if (key == "error") out.error = std::string(val);
    }
    return out;
}

auto FormatIssueReportBody(const AcousticIssueReport& r) -> std::string {
    return std::format(
        "take_id={}\nplatform={}\nbackend={}\nstyle={}\nvoicebank={}\nxsy={}\nja={}\nzh={}\nduration_ms={:.2f}\nstart_ms={:.2f}\nend_ms={:.2f}\ntag={}\nnote={}\n",
        cs_detail::EscapeField(r.take_id),
        cs_detail::EscapeField(r.client_platform),
        cs_detail::EscapeField(r.backend),
        cs_detail::EscapeField(r.style),
        cs_detail::EscapeField(r.voicebank),
        r.xsy_enabled ? 1 : 0,
        cs_detail::EscapeField(r.ja_text),
        cs_detail::EscapeField(r.zh_text),
        r.duration_ms,
        r.range_start_ms,
        r.range_end_ms,
        cs_detail::EscapeField(r.tag),
        cs_detail::EscapeField(r.note));
}

auto ParseIssueReportBody(std::string_view body) -> AcousticIssueReport {
    AcousticIssueReport out;
    std::size_t         pos = 0;
    while (pos < body.size()) {
        std::size_t nl = body.find('\n', pos);
        if (nl == std::string_view::npos) nl = body.size();
        auto line = body.substr(pos, nl - pos);
        pos       = nl + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const auto eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const auto key = line.substr(0, eq);
        const auto val = cs_detail::UnescapeField(line.substr(eq + 1));
        try {
            if (key == "take_id") out.take_id = val;
            else if (key == "platform") out.client_platform = val;
            else if (key == "backend") out.backend = val;
            else if (key == "style") out.style = val;
            else if (key == "voicebank") out.voicebank = val;
            else if (key == "xsy") out.xsy_enabled = (val == "1" || val == "true");
            else if (key == "ja") out.ja_text = val;
            else if (key == "zh") out.zh_text = val;
            else if (key == "duration_ms") out.duration_ms = std::stod(val);
            else if (key == "start_ms") out.range_start_ms = std::stod(val);
            else if (key == "end_ms") out.range_end_ms = std::stod(val);
            else if (key == "tag") out.tag = val;
            else if (key == "note") out.note = val;
        } catch (...) {
        }
    }
    if (out.range_end_ms < out.range_start_ms) std::swap(out.range_start_ms, out.range_end_ms);
    return out;
}

}  // namespace hitagi::examples::miku
