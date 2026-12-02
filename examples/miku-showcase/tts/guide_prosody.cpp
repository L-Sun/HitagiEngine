export module miku_showcase:tts_guide;

import std;
import miku_tts.interop;
import :tts_types;

export namespace hitagi::examples::miku::tts {

class StreamingTextChunker {
public:
    void push(std::string_view utf8_chunk);
    auto pop_ready_phrases() -> std::vector<std::string>;
    auto flush() -> std::vector<std::string>;
    void reset();

private:
    static auto count_utf8_chars(std::string_view s) -> std::size_t;
    void        try_extract_phrases();

    std::string              buffer_;
    std::vector<std::string> ready_;
};

class VoicevoxGuideEngine {
public:
    VoicevoxGuideEngine();
    ~VoicevoxGuideEngine();
    VoicevoxGuideEngine(const VoicevoxGuideEngine&)            = delete;
    VoicevoxGuideEngine& operator=(const VoicevoxGuideEngine&) = delete;

    bool               init(const VoicevoxGuideConfig& cfg, std::string& error_out);
    [[nodiscard]] bool is_ready() const;
    [[nodiscard]] bool is_gpu_mode() const;

    bool generate_phrase_track(
        std::string_view           utf8_phrase,
        const VoicevoxGuideConfig& guide_cfg,
        GuideProsodyTrack&         out_track,
        std::string&               error_out) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace hitagi::examples::miku::tts

namespace hitagi::examples::miku::tts {

using std::int16_t;
using std::int32_t;
using std::size_t;
using std::uint16_t;
using std::uint32_t;
using std::uint8_t;
using std::uintptr_t;

using namespace hitagi::examples::miku::tts_interop;

namespace guide_detail {

constexpr double kVoicevoxFrameRate = 93.75;  // 24000 Hz / 256 samples

// Minimal, zero-dependency recursive-descent JSON parser for VOICEVOX AudioQuery
struct JsonVal;
using JsonArr = std::vector<JsonVal>;
using JsonObj = std::map<std::string, JsonVal>;

struct JsonVal {
    std::variant<std::nullptr_t, bool, double, std::string, JsonArr, JsonObj> data = nullptr;

    [[nodiscard]] bool is_bool() const { return std::holds_alternative<bool>(data); }
    [[nodiscard]] bool is_num() const { return std::holds_alternative<double>(data); }
    [[nodiscard]] bool is_str() const { return std::holds_alternative<std::string>(data); }
    [[nodiscard]] bool is_arr() const { return std::holds_alternative<JsonArr>(data); }
    [[nodiscard]] bool is_obj() const { return std::holds_alternative<JsonObj>(data); }

    [[nodiscard]] bool        as_bool(bool fb = false) const { return is_bool() ? std::get<bool>(data) : fb; }
    [[nodiscard]] double      as_num(double fb = 0.0) const { return is_num() ? std::get<double>(data) : fb; }
    [[nodiscard]] std::string as_str(std::string_view fb = {}) const {
        return is_str() ? std::get<std::string>(data) : std::string(fb);
    }
    [[nodiscard]] const JsonArr* as_arr() const { return std::get_if<JsonArr>(&data); }
    [[nodiscard]] const JsonObj* as_obj() const { return std::get_if<JsonObj>(&data); }

    [[nodiscard]] const JsonVal* field(const std::string& k) const {
        if (auto* o = as_obj()) {
            auto it = o->find(k);
            if (it != o->end()) return &it->second;
        }
        return nullptr;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view s) : s_(s) {}

    bool parse(JsonVal& out) {
        skip_ws();
        if (!parse_value(out)) return false;
        skip_ws();
        return pos_ == s_.size();
    }

private:
    std::string_view s_;
    size_t           pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            ++pos_;
        }
    }

    bool parse_value(JsonVal& out) {
        skip_ws();
        if (pos_ >= s_.size()) return false;
        const char c = s_[pos_];
        if (c == '{') return parse_obj(out);
        if (c == '[') return parse_arr(out);
        if (c == '"') {
            std::string str;
            if (!parse_str(str)) return false;
            out.data = std::move(str);
            return true;
        }
        if (c == 't' && s_.substr(pos_, 4) == "true") { pos_ += 4; out.data = true; return true; }
        if (c == 'f' && s_.substr(pos_, 5) == "false") { pos_ += 5; out.data = false; return true; }
        if (c == 'n' && s_.substr(pos_, 4) == "null") { pos_ += 4; out.data = nullptr; return true; }
        if (c == '-' || (c >= '0' && c <= '9')) return parse_num(out);
        return false;
    }

    bool parse_str(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                const char e = s_[pos_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) return false;
                        unsigned cp = 0;
                        for (int k = 0; k < 4; ++k) {
                            const char h = s_[pos_++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                            else return false;
                        }
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_num(JsonVal& out) {
        const size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        try {
            out.data = std::stod(std::string(s_.substr(start, pos_ - start)));
            return true;
        } catch (...) {
            return false;
        }
    }

    bool parse_arr(JsonVal& out) {
        ++pos_;
        JsonArr arr;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            out.data = std::move(arr);
            return true;
        }
        while (pos_ < s_.size()) {
            JsonVal elem;
            if (!parse_value(elem)) return false;
            arr.push_back(std::move(elem));
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; out.data = std::move(arr); return true; }
            return false;
        }
        return false;
    }

    bool parse_obj(JsonVal& out) {
        ++pos_;
        JsonObj obj;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            out.data = std::move(obj);
            return true;
        }
        while (pos_ < s_.size()) {
            skip_ws();
            std::string key;
            if (!parse_str(key)) return false;
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ':') return false;
            ++pos_;
            JsonVal val;
            if (!parse_value(val)) return false;
            obj.emplace(std::move(key), std::move(val));
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; out.data = std::move(obj); return true; }
            return false;
        }
        return false;
    }
};

std::string patch_json_number_field(std::string json, std::string_view key, double value) {
    const std::string needle = "\"" + std::string(key) + "\"";
    const size_t      kpos   = json.find(needle);
    if (kpos == std::string::npos) return json;
    const size_t colon = json.find(':', kpos + needle.size());
    if (colon == std::string::npos) return json;
    size_t vstart = colon + 1;
    while (vstart < json.size() && (json[vstart] == ' ' || json[vstart] == '\t')) ++vstart;
    size_t vend = vstart;
    while (vend < json.size() && json[vend] != ',' && json[vend] != '}' && json[vend] != ' ') ++vend;
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(4) << value;
    json.replace(vstart, vend - vstart, oss.str());
    return json;
}

std::string clamp_pause_mora_lengths(std::string json, double max_sec) {
    if (max_sec <= 0.0) return json;
    size_t pos = 0;
    while ((pos = json.find("\"pause_mora\"", pos)) != std::string::npos) {
        const size_t colon = json.find(':', pos + 12);
        if (colon == std::string::npos) break;
        size_t p = colon + 1;
        while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) ++p;
        if (p < json.size() && json[p] == '{') {
            size_t obj_end = json.find('}', p);
            if (obj_end == std::string::npos) break;
            const size_t vl = json.find("\"vowel_length\"", p);
            if (vl != std::string::npos && vl < obj_end) {
                const size_t vc = json.find(':', vl + 14);
                if (vc != std::string::npos && vc < obj_end) {
                    size_t vs = vc + 1;
                    while (vs < obj_end && (json[vs] == ' ' || json[vs] == '\t')) ++vs;
                    size_t ve = vs;
                    while (ve < obj_end && json[ve] != ',' && json[ve] != '}' && json[ve] != ' ') ++ve;
                    if (ve > vs) {
                        try {
                            const double cur = std::stod(json.substr(vs, ve - vs));
                            if (cur > max_sec) {
                                std::ostringstream oss;
                                oss << std::fixed << std::setprecision(4) << max_sec;
                                const std::string rep = oss.str();
                                json.replace(vs, ve - vs, rep);
                                obj_end = obj_end + rep.size() - (ve - vs);
                            }
                        } catch (...) {
                        }
                    }
                }
            }
            pos = obj_end + 1;
        } else {
            pos = p + 1;
        }
    }
    return json;
}

double vv_round_ties_even_f(float x) {
    const double d    = static_cast<double>(x);
    const double f    = std::floor(d);
    const double frac = d - f;
    if (frac < 0.5) return f;
    if (frac > 0.5) return f + 1.0;
    return (std::fmod(f, 2.0) == 0.0) ? f : (f + 1.0);
}

size_t vv_to_frame_length(float secs, float speed_scale) {
    const float f1 = static_cast<float>(vv_round_ties_even_f(secs * static_cast<float>(kVoicevoxFrameRate)));
    const float f2 = static_cast<float>(vv_round_ties_even_f(f1 / speed_scale));
    return f2 > 0.0f ? static_cast<size_t>(f2) : 0;
}

bool is_oj_vowel(std::string_view p) {
    return p == "a" || p == "i" || p == "u" || p == "e" || p == "o" ||
           p == "A" || p == "I" || p == "U" || p == "E" || p == "O";
}

bool is_oj_devoiced_vowel(std::string_view p) {
    return p == "A" || p == "I" || p == "U" || p == "E" || p == "O";
}

bool is_oj_unvoiced_cons(std::string_view p) {
    return p == "k" || p == "ky" || p == "s" || p == "sh" || p == "t" || p == "ty" ||
           p == "ts" || p == "ch" || p == "h" || p == "hy" || p == "f" ||
           p == "p" || p == "py" || p == "cl" || p == "sil" || p == "pau";
}

bool parse_wav_pcm16(const uint8_t* data, size_t len, uint32_t& out_sr, std::vector<int16_t>& out_pcm) {
    if (!data || len < 44 || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0) {
        return false;
    }
    out_sr     = 24000;
    size_t pos = 12;
    while (pos + 8 <= len) {
        uint32_t chunk_sz = 0;
        std::memcpy(&chunk_sz, data + pos + 4, 4);
        if (std::memcmp(data + pos, "fmt ", 4) == 0 && pos + 8 + 16 <= len) {
            std::memcpy(&out_sr, data + pos + 8 + 4, 4);
        } else if (std::memcmp(data + pos, "data", 4) == 0) {
            const size_t data_off = pos + 8;
            const size_t avail    = std::min<size_t>(chunk_sz, len - data_off);
            const size_t n_samp   = avail / 2;
            out_pcm.resize(n_samp);
            if (n_samp > 0) std::memcpy(out_pcm.data(), data + data_off, n_samp * 2);
            return true;
        }
        pos += 8 + chunk_sz + (chunk_sz & 1);
    }
    return false;
}

}  // namespace guide_detail

// ── StreamingTextChunker ─────────────────────────────────────────────────────

void StreamingTextChunker::push(std::string_view utf8_chunk) {
    buffer_.append(utf8_chunk);
    try_extract_phrases();
}

auto StreamingTextChunker::pop_ready_phrases() -> std::vector<std::string> {
    std::vector<std::string> out;
    out.swap(ready_);
    return out;
}

auto StreamingTextChunker::flush() -> std::vector<std::string> {
    if (!buffer_.empty()) {
        std::size_t s = 0;
        while (s < buffer_.size() && (buffer_[s] == ' ' || buffer_[s] == '\t' || buffer_[s] == '\r' || buffer_[s] == '\n')) ++s;
        std::size_t e = buffer_.size();
        while (e > s && (buffer_[e - 1] == ' ' || buffer_[e - 1] == '\t' || buffer_[e - 1] == '\r' || buffer_[e - 1] == '\n')) --e;
        if (e > s) ready_.push_back(buffer_.substr(s, e - s));
        buffer_.clear();
    }
    return pop_ready_phrases();
}

void StreamingTextChunker::reset() {
    buffer_.clear();
    ready_.clear();
}

auto StreamingTextChunker::count_utf8_chars(std::string_view s) -> std::size_t {
    std::size_t count = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++count;
    }
    return count;
}

void StreamingTextChunker::try_extract_phrases() {
    static constexpr std::array<std::string_view, 6> kStrongDelims{"。", "！", "？", "\n", "!", "?"};
    static constexpr std::array<std::string_view, 3> kClauseDelims{"、", "，", ","};

    while (!buffer_.empty()) {
        std::size_t best_end = std::string::npos;
        for (const auto d : kStrongDelims) {
            if (const std::size_t f = buffer_.find(d); f != std::string::npos) {
                const std::size_t e = f + d.size();
                if (best_end == std::string::npos || e < best_end) best_end = e;
            }
        }
        if (best_end != std::string::npos) {
            std::string phrase = buffer_.substr(0, best_end);
            buffer_.erase(0, best_end);
            if (!phrase.empty()) ready_.push_back(std::move(phrase));
            continue;
        }

        const std::size_t n_chars = count_utf8_chars(buffer_);
        if (n_chars >= 6) {
            std::size_t clause_end = std::string::npos;
            for (const auto d : kClauseDelims) {
                if (const std::size_t f = buffer_.find(d); f != std::string::npos) {
                    const std::size_t e = f + d.size();
                    if (count_utf8_chars(std::string_view(buffer_).substr(0, e)) >= 4 &&
                        (clause_end == std::string::npos || e < clause_end)) {
                        clause_end = e;
                    }
                }
            }
            if (clause_end != std::string::npos) {
                ready_.push_back(buffer_.substr(0, clause_end));
                buffer_.erase(0, clause_end);
                continue;
            }
        }

        if (n_chars >= 20) {
            ready_.push_back(std::move(buffer_));
            buffer_.clear();
        }
        break;
    }
}

// ── VoicevoxGuideEngine ──────────────────────────────────────────────────────

using namespace guide_detail;

struct VoicevoxGuideEngine::Impl {
    const VoicevoxOnnxruntime* ort   = nullptr;
    OpenJtalkRc*               ojt   = nullptr;
    VoicevoxSynthesizer*       synth = nullptr;
    VoicevoxVoiceModelFile*    model = nullptr;

    ~Impl() {
        if (model) voicevox_voice_model_file_delete(model);
        if (synth) voicevox_synthesizer_delete(synth);
        if (ojt) voicevox_open_jtalk_rc_delete(ojt);
    }

    static std::string format_err(std::string_view step, VoicevoxResultCode rc) {
        const char*       raw = voicevox_error_result_to_message(rc);
        const std::string msg = raw ? std::string(raw) : ("code " + std::to_string(rc));
        return std::string(step) + " failed (rc=" + std::to_string(rc) + "): " + msg;
    }
};

VoicevoxGuideEngine::VoicevoxGuideEngine() : impl_(std::make_unique<Impl>()) {}
VoicevoxGuideEngine::~VoicevoxGuideEngine() = default;

bool VoicevoxGuideEngine::is_ready() const {
    return impl_ && impl_->synth != nullptr;
}

bool VoicevoxGuideEngine::is_gpu_mode() const {
    return is_ready() && voicevox_synthesizer_is_gpu_mode(impl_->synth);
}

bool VoicevoxGuideEngine::init(const VoicevoxGuideConfig& cfg, std::string& error_out) {
    if (!std::filesystem::exists(cfg.vvm_path)) {
        error_out = "VOICEVOX .vvm voice model not found: " + cfg.vvm_path.string();
        return false;
    }
    if (!std::filesystem::exists(cfg.openjtalk_dic_dir)) {
        error_out = "OpenJTalk dictionary not found: " + cfg.openjtalk_dic_dir.string();
        return false;
    }

    const auto to_utf8 = [](const std::filesystem::path& p) {
        const auto u8 = p.u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    };

    auto ort_opts     = voicevox_make_default_load_onnxruntime_options();
    ort_opts.filename = voicevox_get_onnxruntime_lib_recommended_unversioned_filename();
    VoicevoxResultCode rc = voicevox_onnxruntime_load_once(ort_opts, &impl_->ort);
    if (rc != VOICEVOX_RESULT_OK) {
        error_out = Impl::format_err("voicevox_onnxruntime_load_once", rc);
        return false;
    }

    const std::string dic_utf8 = to_utf8(cfg.openjtalk_dic_dir);
    rc                         = voicevox_open_jtalk_rc_new(dic_utf8.c_str(), &impl_->ojt);
    if (rc != VOICEVOX_RESULT_OK) {
        error_out = Impl::format_err("voicevox_open_jtalk_rc_new", rc);
        return false;
    }

    auto init_opts = voicevox_make_default_initialize_options();
    if (cfg.device == GuideDevice::Cpu) {
        init_opts.acceleration_mode = VOICEVOX_ACCELERATION_MODE_CPU;
    } else if (cfg.device == GuideDevice::Gpu) {
        init_opts.acceleration_mode = VOICEVOX_ACCELERATION_MODE_GPU;
    } else {
        init_opts.acceleration_mode = VOICEVOX_ACCELERATION_MODE_AUTO;
    }
    init_opts.cpu_num_threads = cfg.cpu_threads;
    rc                        = voicevox_synthesizer_new(impl_->ort, impl_->ojt, init_opts, &impl_->synth);
    if (rc != VOICEVOX_RESULT_OK) {
        error_out = Impl::format_err("voicevox_synthesizer_new", rc);
        return false;
    }

    const std::string vvm_utf8 = to_utf8(cfg.vvm_path);
    rc                         = voicevox_voice_model_file_open(vvm_utf8.c_str(), &impl_->model);
    if (rc != VOICEVOX_RESULT_OK) {
        error_out = Impl::format_err("voicevox_voice_model_file_open", rc);
        return false;
    }

    const auto load_opts = voicevox_make_default_load_voice_model_options();
    rc                   = voicevox_synthesizer_load_voice_model(impl_->synth, impl_->model, load_opts);
    if (rc != VOICEVOX_RESULT_OK) {
        error_out = Impl::format_err("voicevox_synthesizer_load_voice_model", rc);
        return false;
    }
    return true;
}

bool VoicevoxGuideEngine::generate_phrase_track(
    std::string_view           utf8_phrase,
    const VoicevoxGuideConfig& guide_cfg,
    GuideProsodyTrack&         out_track,
    std::string&               error_out) const {
    if (!is_ready()) {
        error_out = "VoicevoxGuideEngine not initialized";
        return false;
    }

    const auto  t0 = std::chrono::steady_clock::now();
    std::string sent_str(utf8_phrase);

    char*              query_raw = nullptr;
    VoicevoxResultCode rc        = voicevox_synthesizer_create_audio_query(impl_->synth, sent_str.c_str(), guide_cfg.style_id, &query_raw);
    if (rc != VOICEVOX_RESULT_OK || !query_raw) {
        error_out = Impl::format_err("voicevox_synthesizer_create_audio_query", rc);
        return false;
    }
    std::string query_json(query_raw);
    voicevox_string_free(query_raw);

    if (std::abs(guide_cfg.speed_scale - 1.0) > 1e-3) {
        query_json = patch_json_number_field(std::move(query_json), "speedScale", guide_cfg.speed_scale);
    }
    if (guide_cfg.pre_phoneme_sec > 0.0) {
        query_json = patch_json_number_field(std::move(query_json), "prePhonemeLength", guide_cfg.pre_phoneme_sec);
    }
    if (guide_cfg.post_phoneme_sec > 0.0) {
        query_json = patch_json_number_field(std::move(query_json), "postPhonemeLength", guide_cfg.post_phoneme_sec);
    }
    if (guide_cfg.max_pause_sec > 0.0) {
        query_json = clamp_pause_mora_lengths(std::move(query_json), guide_cfg.max_pause_sec);
    }

    JsonVal    root;
    JsonParser parser(query_json);
    if (!parser.parse(root) || !root.is_obj()) {
        error_out = "Failed to parse VOICEVOX AudioQuery JSON";
        return false;
    }

    auto synth_opts                         = voicevox_make_default_synthesis_options();
    synth_opts.enable_interrogative_upspeak = guide_cfg.enable_interrogative_upspeak;
    uintptr_t wav_len                       = 0;
    uint8_t*  wav_bytes                     = nullptr;
    rc                                      = voicevox_synthesizer_synthesis(impl_->synth, query_json.c_str(), guide_cfg.style_id, synth_opts, &wav_len, &wav_bytes);
    if (rc != VOICEVOX_RESULT_OK || !wav_bytes || wav_len < 44) {
        if (wav_bytes) voicevox_bytes_free(wav_bytes);
        error_out = Impl::format_err("voicevox_synthesizer_synthesis", rc);
        return false;
    }

    out_track             = {};
    out_track.source_text = std::move(sent_str);
    const bool wav_ok     = parse_wav_pcm16(wav_bytes, wav_len, out_track.guide_sample_rate, out_track.guide_pcm);
    voicevox_bytes_free(wav_bytes);
    if (!wav_ok || out_track.guide_pcm.empty()) {
        error_out = "Failed to parse VOICEVOX WAV PCM";
        return false;
    }
    out_track.guide_synth_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    // Exact VOICEVOX frame math -> zero-drift phoneme spans for lip-sync & timeline display
    const float speed_scale = static_cast<float>(root.field("speedScale") ? root.field("speedScale")->as_num(1.0) : 1.0);
    const float pre_sec     = static_cast<float>(root.field("prePhonemeLength") ? root.field("prePhonemeLength")->as_num(0.1) : 0.1);
    const float post_sec    = static_cast<float>(root.field("postPhonemeLength") ? root.field("postPhonemeLength")->as_num(0.1) : 0.1);

    struct RawSeg {
        std::string oj;
        size_t      vv_frames = 0;
    };
    std::vector<RawSeg> segs;
    const auto          push_seg = [&](std::string oj, size_t nframes) {
        if (nframes > 0) segs.push_back(RawSeg{std::move(oj), nframes});
    };

    push_seg("sil", vv_to_frame_length(pre_sec, speed_scale));
    if (const auto* aps = root.field("accent_phrases") ? root.field("accent_phrases")->as_arr() : nullptr) {
        for (const auto& ap : *aps) {
            const bool  is_interrog = ap.field("is_interrogative") ? ap.field("is_interrogative")->as_bool(false) : false;
            std::string last_vowel;
            double      last_pitch = 0.0;

            if (const auto* moras = ap.field("moras") ? ap.field("moras")->as_arr() : nullptr) {
                for (const auto& m : *moras) {
                    const double pitch = m.field("pitch") ? m.field("pitch")->as_num(0.0) : 0.0;
                    if (const auto* cf = m.field("consonant"); cf && cf->is_str()) {
                        const std::string c    = cf->as_str();
                        const float       clen = static_cast<float>(m.field("consonant_length") ? m.field("consonant_length")->as_num(0.0) : 0.0);
                        if (!c.empty() && clen > 0.0f) push_seg(c, vv_to_frame_length(clen, speed_scale));
                    }
                    if (const auto* vf = m.field("vowel"); vf && vf->is_str()) {
                        const std::string v    = vf->as_str();
                        const float       vlen = static_cast<float>(m.field("vowel_length") ? m.field("vowel_length")->as_num(0.0) : 0.0);
                        if (!v.empty() && vlen > 0.0f) {
                            push_seg(v, vv_to_frame_length(vlen, speed_scale));
                            last_vowel = v;
                            last_pitch = pitch;
                        }
                    }
                }
            }

            if (guide_cfg.enable_interrogative_upspeak && is_interrog && last_pitch > 0.0 && !segs.empty() && !last_vowel.empty()) {
                segs.back().vv_frames += vv_to_frame_length(0.15f, speed_scale);
            }
            if (const auto* pm = ap.field("pause_mora"); pm && pm->is_obj()) {
                const float plen = static_cast<float>(pm->field("vowel_length") ? pm->field("vowel_length")->as_num(0.0) : 0.0);
                if (plen > 0.0f) push_seg("pau", vv_to_frame_length(plen, speed_scale));
            }
        }
    }
    push_seg("sil", vv_to_frame_length(post_sec, speed_scale));

    size_t total_vv_frames = 0;
    for (const auto& sg : segs) total_vv_frames += sg.vv_frames;
    const double wav_dur_ms = (static_cast<double>(out_track.guide_pcm.size()) * 1000.0) / static_cast<double>(out_track.guide_sample_rate);
    const double vv_dur_ms  = (static_cast<double>(total_vv_frames) * 1000.0) / kVoicevoxFrameRate;
    const double time_scale = (vv_dur_ms > 1.0) ? (wav_dur_ms / vv_dur_ms) : 1.0;

    size_t cur_vv = 0;
    out_track.spans.reserve(segs.size());
    for (const auto& sg : segs) {
        const double t_start_ms = (static_cast<double>(cur_vv) * 1000.0 / kVoicevoxFrameRate) * time_scale;
        cur_vv += sg.vv_frames;
        const double t_end_ms = (static_cast<double>(cur_vv) * 1000.0 / kVoicevoxFrameRate) * time_scale;

        const bool is_dev = is_oj_devoiced_vowel(sg.oj);
        out_track.spans.push_back(GuidePhonemeSpan{
            .oj_phoneme  = sg.oj,
            .start_ms    = t_start_ms,
            .end_ms      = t_end_ms,
            .is_vowel    = is_oj_vowel(sg.oj),
            .is_voiced   = !is_oj_unvoiced_cons(sg.oj) && !is_dev,
            .is_devoiced = is_dev,
            .is_pause    = (sg.oj == "sil" || sg.oj == "pau"),
            .is_geminate = (sg.oj == "cl"),
        });
    }
    out_track.total_duration_ms = wav_dur_ms;
    return true;
}

}  // namespace hitagi::examples::miku::tts
