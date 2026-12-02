export module miku_showcase:tts_types;

import std;
import :cs_protocol;

export namespace hitagi::examples::miku::tts {

using hitagi::examples::miku::AcousticPhonemeSpan;
using hitagi::examples::miku::AcousticSnapshot;
using hitagi::examples::miku::ParseSynthBackend;
using hitagi::examples::miku::SynthBackend;
using hitagi::examples::miku::SynthBackendName;

enum class GuideDevice : std::uint8_t {
    Auto = 0,  // Prefer DirectML GPU if available, fall back to CPU
    Cpu,
    Gpu,
};

struct SynthConfig {
    std::uint32_t sample_rate           = 44100;
    double        pitch_shift_semitones = 0.0;
    float         master_gain           = 0.90f;
};

struct SynthMetrics {
    double frontend_ms            = 0.0;
    double synth_ms               = 0.0;
    double audio_duration_ms      = 0.0;
    double first_chunk_latency_ms = 0.0;

    [[nodiscard]] auto rtf() const noexcept -> double {
        return audio_duration_ms > 0.0 ? (synth_ms / audio_duration_ms) : 0.0;
    }
};

struct GuidePhonemeSpan {
    std::string oj_phoneme;
    double      start_ms    = 0.0;
    double      end_ms      = 0.0;
    bool        is_vowel    = false;
    bool        is_voiced   = true;
    bool        is_devoiced = false;
    bool        is_pause    = false;
    bool        is_geminate = false;
};

struct GuideProsodyTrack {
    std::string                   source_text;
    std::vector<GuidePhonemeSpan> spans;
    double                        total_duration_ms = 0.0;
    double                        guide_synth_ms    = 0.0;
    std::vector<std::int16_t>     guide_pcm;
    std::uint32_t                 guide_sample_rate = 24000;
};

struct VoicevoxGuideConfig {
    std::filesystem::path openjtalk_dic_dir            = R"(F:\workspace\miku-v4x-tts\data\open_jtalk_dic_utf_8-1.11)";
    std::filesystem::path vvm_path                     = R"(F:\workspace\miku-v4x-tts\third_party\voicevox_core\dist\models\vvms\0.vvm)";
    std::uint32_t         style_id                     = 8;  // Kasukabe Tsumugi Normal
    GuideDevice           device                       = GuideDevice::Auto;
    double                speed_scale                  = 1.14;
    double                pre_phoneme_sec              = 0.04;
    double                post_phoneme_sec             = 0.05;
    double                max_pause_sec                = 0.14;
    bool                  enable_interrogative_upspeak = true;
    std::uint16_t         cpu_threads                  = 0;
};

inline auto ParseGuideDevice(std::string_view s) noexcept -> GuideDevice {
    if (s == "gpu" || s == "dml" || s == "directml") return GuideDevice::Gpu;
    if (s == "cpu") return GuideDevice::Cpu;
    return GuideDevice::Auto;
}

inline bool write_wav_mono_16(const std::filesystem::path& path, std::span<const float> samples, std::uint32_t sample_rate) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;

    const std::uint16_t channels        = 1;
    const std::uint16_t bits_per_sample = 16;
    const std::uint32_t byte_rate       = sample_rate * channels * (bits_per_sample / 8);
    const std::uint16_t block_align     = channels * (bits_per_sample / 8);
    const std::uint32_t data_bytes      = static_cast<std::uint32_t>(samples.size() * sizeof(std::int16_t));
    const std::uint32_t riff_size       = 36u + data_bytes;

    auto write_u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    auto write_u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };

    out.write("RIFF", 4);
    write_u32(riff_size);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    write_u32(16u);
    write_u16(1u);  // PCM
    write_u16(channels);
    write_u32(sample_rate);
    write_u32(byte_rate);
    write_u16(block_align);
    write_u16(bits_per_sample);
    out.write("data", 4);
    write_u32(data_bytes);

    std::vector<std::int16_t> pcm16(samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const float clamped = std::clamp(samples[i], -1.0f, 1.0f);
        pcm16[i]            = static_cast<std::int16_t>(std::lround(clamped * 32767.0f));
    }
    if (!pcm16.empty()) {
        out.write(reinterpret_cast<const char*>(pcm16.data()), static_cast<std::streamsize>(data_bytes));
    }
    return static_cast<bool>(out);
}

}  // namespace hitagi::examples::miku::tts
