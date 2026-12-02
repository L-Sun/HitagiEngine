export module miku_showcase:tts_neural_vc;

import std;
import miku_tts.interop;
import :tts_types;

export namespace hitagi::examples::miku::tts {

struct NeuralVcConfig {
    std::filesystem::path model_dir          = R"(F:\workspace\miku-v4x-tts\models\miku_rvc_v4x)";
    GuideDevice           device             = GuideDevice::Auto;
    double                target_median_hz   = 355.0;
    double                min_shift_st       = -1.0;
    float                 codebook_rate      = 0.45f;
    float                 consonant_protect  = 0.33f;
    double                presence_eq_hz     = 2600.0;
    double                presence_eq_db     = 3.5;
    double                presence_eq_q      = 1.0;
    float                 rmvpe_threshold    = 0.03f;
    float                 pad_sec            = 0.10f;
};

struct NeuralVcMetrics {
    double             rmvpe_ms       = 0.0;
    double             contentvec_ms  = 0.0;
    double             generator_ms   = 0.0;
    double             total_ms       = 0.0;
    double             pitch_shift_st = 0.0;
    bool               used_directml  = false;
    std::vector<float> f0_100hz;  // Unpadded RMVPE F0 contour (10 ms / frame) after Miku pitch shift
};

auto BuildAcousticSnapshot(
    std::uint64_t            snapshot_id,
    std::string_view         text,
    std::string_view         model_name,
    std::span<const float>   pcm,
    std::uint32_t            sample_rate,
    std::span<const float>   f0_100hz,
    const GuideProsodyTrack* guide,
    double                   synth_ms,
    double                   ttfa_ms) -> AcousticSnapshot;

class NeuralVcEngine final {
public:
    NeuralVcEngine()  = default;
    ~NeuralVcEngine() = default;

    NeuralVcEngine(const NeuralVcEngine&)            = delete;
    NeuralVcEngine& operator=(const NeuralVcEngine&) = delete;

    bool init(const NeuralVcConfig& cfg, std::string& error_out);
    [[nodiscard]] bool is_ready() const noexcept { return ready_; }
    [[nodiscard]] bool is_gpu_mode() const noexcept { return gpu_mode_; }
    [[nodiscard]] auto model_name() const noexcept -> std::string_view { return "Miku_V4X_RVC_48k"; }

    // Converts VOICEVOX guide PCM (typically 24 kHz PCM16) into Miku V4X Original timbre,
    // returning float32 PCM at `out_sample_rate` (e.g. 44100 or 48000 Hz).
    bool convert(
        std::span<const std::int16_t> guide_pcm16,
        std::uint32_t                 guide_sample_rate,
        std::uint32_t                 out_sample_rate,
        double                        pitch_shift_semitones,
        float                         master_gain,
        std::vector<float>&           out_pcm,
        NeuralVcMetrics*              metrics,
        std::string&                  error_out) const;

private:
    NeuralVcConfig                            cfg_{};
    tts_interop::OrtRuntime                   runtime_;
    std::unique_ptr<tts_interop::OrtSession>  cv_sess_;
    std::unique_ptr<tts_interop::OrtSession>  rmvpe_sess_;
    std::unique_ptr<tts_interop::OrtSession>  gen_sess_;
    std::vector<float>                        rmvpe_mel_basis_;  // [128 * 513] row-major
    std::vector<float>                        rmvpe_hann_;       // [1024]
    std::array<double, 368>                   cents_mapping_{};
    std::vector<float>                        codebook_;         // [codebook_count_ * 768] row-major
    std::vector<float>                        codebook_norm2_;   // [codebook_count_]
    std::size_t                               codebook_count_ = 0;
    bool                                      ready_    = false;
    bool                                      gpu_mode_ = false;
};

}  // namespace hitagi::examples::miku::tts

namespace hitagi::examples::miku::tts {

namespace neural_vc_detail {

constexpr double        kPi          = std::numbers::pi_v<double>;
constexpr std::uint32_t kModelInSr   = 16000;
constexpr std::uint32_t kModelOutSr  = 48000;
constexpr int           kRmvpeFft    = 1024;
constexpr int           kRmvpeBins   = kRmvpeFft / 2 + 1;  // 513
constexpr int           kRmvpeHop    = 160;                // 10 ms @ 16 kHz
constexpr int           kRmvpeMels   = 128;

inline auto ResampleWindowedSinc(std::span<const float> src, std::uint32_t src_sr, std::uint32_t dst_sr) -> std::vector<float> {
    if (src.empty() || src_sr == 0 || dst_sr == 0) return {};
    if (src_sr == dst_sr) return std::vector<float>(src.begin(), src.end());

    const double      ratio   = static_cast<double>(dst_sr) / static_cast<double>(src_sr);
    const std::size_t dst_len = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(static_cast<double>(src.size()) * ratio)));
    std::vector<float> dst(dst_len, 0.0f);

    // Anti-aliasing lowpass cutoff when downsampling; 16-lobe Hann-windowed sinc (~80 dB stopband).
    const double cutoff = std::min(1.0, ratio) * 0.94;
    const int    half_w = (ratio < 1.0) ? static_cast<int>(std::ceil(12.0 / ratio)) : 12;
    const double inv_hw = 1.0 / static_cast<double>(half_w);

    for (std::size_t i = 0; i < dst_len; ++i) {
        const double center = static_cast<double>(i) / ratio;
        const int    c_idx  = static_cast<int>(std::floor(center));
        const int    j0     = std::max(0, c_idx - half_w);
        const int    j1     = std::min(static_cast<int>(src.size()) - 1, c_idx + half_w);
        double       acc    = 0.0;
        double       wsum   = 0.0;
        for (int j = j0; j <= j1; ++j) {
            const double x = static_cast<double>(j) - center;
            const double u = x * inv_hw;
            if (std::abs(u) >= 1.0) continue;
            const double win  = 0.5 * (1.0 + std::cos(kPi * u));
            const double sx   = kPi * cutoff * x;
            const double sinc = (std::abs(sx) < 1e-8) ? 1.0 : (std::sin(sx) / sx);
            const double w    = cutoff * sinc * win;
            acc += static_cast<double>(src[static_cast<std::size_t>(j)]) * w;
            wsum += w;
        }
        dst[i] = (wsum > 1e-9) ? static_cast<float>(acc / wsum) : 0.0f;
    }
    return dst;
}

inline void FftRadix2InPlace(std::vector<std::complex<double>>& a) {
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double               ang = -2.0 * kPi / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            const std::size_t    half = len >> 1;
            for (std::size_t j = 0; j < half; ++j) {
                const auto u      = a[i + j];
                const auto v      = a[i + j + half] * w;
                a[i + j]          = u + v;
                a[i + j + half]   = u - v;
                w *= wlen;
            }
        }
    }
}

// Exact replica of librosa.filters.mel(sr=16000, n_fft=1024, n_mels=128, fmin=30, fmax=8000, htk=True, norm="slaney")
inline auto BuildRmvpeMelBasis() -> std::vector<float> {
    const auto hz_to_mel_htk = [](double f) -> double { return 2595.0 * std::log10(1.0 + f / 700.0); };
    const auto mel_to_hz_htk = [](double m) -> double { return 700.0 * (std::pow(10.0, m / 2595.0) - 1.0); };

    const double m_min = hz_to_mel_htk(30.0);
    const double m_max = hz_to_mel_htk(8000.0);

    std::array<double, kRmvpeMels + 2> mel_f{};
    for (int i = 0; i < kRmvpeMels + 2; ++i) {
        const double frac = static_cast<double>(i) / static_cast<double>(kRmvpeMels + 1);
        mel_f[static_cast<std::size_t>(i)] = mel_to_hz_htk(m_min + frac * (m_max - m_min));
    }

    std::array<double, kRmvpeBins> fft_f{};
    for (int k = 0; k < kRmvpeBins; ++k) {
        fft_f[static_cast<std::size_t>(k)] = static_cast<double>(k) * static_cast<double>(kModelInSr) / static_cast<double>(kRmvpeFft);
    }

    std::vector<float> basis(static_cast<std::size_t>(kRmvpeMels * kRmvpeBins), 0.0f);
    for (int m = 0; m < kRmvpeMels; ++m) {
        const double f_lo  = mel_f[static_cast<std::size_t>(m)];
        const double f_mid = mel_f[static_cast<std::size_t>(m + 1)];
        const double f_hi  = mel_f[static_cast<std::size_t>(m + 2)];
        const double enorm = 2.0 / std::max(1e-9, f_hi - f_lo);
        for (int k = 0; k < kRmvpeBins; ++k) {
            const double f  = fft_f[static_cast<std::size_t>(k)];
            const double lo = (f - f_lo) / std::max(1e-9, f_mid - f_lo);
            const double hi = (f_hi - f) / std::max(1e-9, f_hi - f_mid);
            const double w  = std::max(0.0, std::min(lo, hi)) * enorm;
            basis[static_cast<std::size_t>(m * kRmvpeBins + k)] = static_cast<float>(w);
        }
    }
    return basis;
}

// Exact replica of RMVPE MelSpectrogram(128, 16000, 1024, 160, None, 30, 8000, clamp=1e-5) with center=True reflect pad
inline auto ComputeRmvpeLogMel(
    std::span<const float> audio16,
    std::span<const float> mel_basis,
    std::span<const float> hann_win,
    std::size_t&           out_frames,
    std::size_t&           out_padded_frames) -> std::vector<float> {
    const int n_in = static_cast<int>(audio16.size());
    const int pad  = kRmvpeFft / 2;  // 512

    // Reflect-pad audio by 512 samples on both sides (matching torch.stft center=True, pad_mode="reflect")
    std::vector<float> padded(static_cast<std::size_t>(n_in + 2 * pad), 0.0f);
    for (int i = 0; i < n_in; ++i) padded[static_cast<std::size_t>(pad + i)] = audio16[static_cast<std::size_t>(i)];
    if (n_in > 1) {
        for (int i = 0; i < pad; ++i) {
            const int l_idx = std::min(n_in - 1, pad - i);
            const int r_idx = std::max(0, n_in - 2 - i);
            padded[static_cast<std::size_t>(i)]                 = audio16[static_cast<std::size_t>(l_idx)];
            padded[static_cast<std::size_t>(pad + n_in + i)]    = audio16[static_cast<std::size_t>(r_idx)];
        }
    }

    out_frames        = static_cast<std::size_t>(std::max(1, (static_cast<int>(padded.size()) - kRmvpeFft) / kRmvpeHop + 1));
    out_padded_frames = ((out_frames + 31) / 32) * 32;

    // Layout: [1, 128, out_padded_frames] row-major
    std::vector<float>                log_mel(static_cast<std::size_t>(kRmvpeMels) * out_padded_frames, 0.0f);
    std::vector<std::complex<double>> buf(static_cast<std::size_t>(kRmvpeFft));
    std::array<float, kRmvpeBins>     mag{};

    for (std::size_t t = 0; t < out_frames; ++t) {
        const std::size_t off = t * static_cast<std::size_t>(kRmvpeHop);
        for (int n = 0; n < kRmvpeFft; ++n) {
            buf[static_cast<std::size_t>(n)] = std::complex<double>(
                static_cast<double>(padded[off + static_cast<std::size_t>(n)]) * static_cast<double>(hann_win[static_cast<std::size_t>(n)]),
                0.0);
        }
        FftRadix2InPlace(buf);
        for (int k = 0; k < kRmvpeBins; ++k) {
            mag[static_cast<std::size_t>(k)] = static_cast<float>(std::abs(buf[static_cast<std::size_t>(k)]));
        }
        for (int m = 0; m < kRmvpeMels; ++m) {
            const float* row = mel_basis.data() + static_cast<std::size_t>(m * kRmvpeBins);
            float        acc = 0.0f;
            for (int k = 0; k < kRmvpeBins; ++k) acc += row[k] * mag[static_cast<std::size_t>(k)];
            log_mel[static_cast<std::size_t>(m) * out_padded_frames + t] = std::log(std::max(acc, 1e-5f));
        }
    }
    return log_mel;
}

inline auto DecodeRmvpeF0(
    std::span<const float>         salience,  // [T_padded * 360]
    std::size_t                    n_frames,
    const std::array<double, 368>& cents_map,
    float                          thred) -> std::vector<float> {
    std::vector<float> f0(n_frames, 0.0f);
    for (std::size_t t = 0; t < n_frames; ++t) {
        const float* row  = salience.data() + t * 360;
        int          best = 0;
        float        vmax = row[0];
        for (int k = 1; k < 360; ++k) {
            if (row[k] > vmax) {
                vmax = row[k];
                best = k;
            }
        }
        if (vmax <= thred) {
            f0[t] = 0.0f;
            continue;
        }
        double prod = 0.0;
        double wsum = 0.0;
        for (int d = -4; d <= 4; ++d) {
            const int k = best + d;
            const double w = (k >= 0 && k < 360) ? static_cast<double>(row[k]) : 0.0;
            prod += w * cents_map[static_cast<std::size_t>(k + 4)];
            wsum += w;
        }
        const double cents = (wsum > 1e-12) ? (prod / wsum) : 0.0;
        const double hz    = 10.0 * std::pow(2.0, cents / 1200.0);
        f0[t]              = (hz <= 10.001) ? 0.0f : static_cast<float>(hz);
    }
    return f0;
}

inline auto HalfToFloat(std::uint16_t h) noexcept -> float {
    const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000u) << 16;
    const std::uint32_t exp  = (h >> 10) & 0x1Fu;
    const std::uint32_t frac = h & 0x03FFu;
    std::uint32_t       bits = 0;
    if (exp == 0) {
        if (frac == 0) {
            bits = sign;
        } else {
            // Subnormal half -> normalized float
            std::uint32_t f = frac;
            std::uint32_t e = 127 - 14;
            while ((f & 0x0400u) == 0) {
                f <<= 1;
                --e;
            }
            f &= 0x03FFu;
            bits = sign | (e << 23) | (f << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (frac << 13);
    } else {
        bits = sign | ((exp + (127 - 15)) << 23) | (frac << 13);
    }
    return std::bit_cast<float>(bits);
}

inline void ApplyMikuCodebook(
    std::vector<float>&      feat50,         // [t50 * 768] modified in place
    std::size_t              t50,
    std::span<const float>   f0_100hz,
    std::span<const float>   codebook,       // [n_cb * 768]
    std::span<const float>   cb_norm2,       // [n_cb]
    std::size_t              n_cb,
    float                    rate,
    float                    protect) {
    if (n_cb == 0 || rate <= 0.01f || t50 == 0) return;
    constexpr std::size_t kDim = 768;
    constexpr std::size_t kTop = 8;
    std::array<float, kDim>       retr{};
    std::array<float, kTop>       best_d2{};
    std::array<std::size_t, kTop> best_idx{};

    for (std::size_t t = 0; t < t50; ++t) {
        float* x  = feat50.data() + t * kDim;
        float  x2 = 0.0f;
        for (std::size_t d = 0; d < kDim; ++d) x2 += x[d] * x[d];

        best_d2.fill(1e30f);
        best_idx.fill(0);
        for (std::size_t c = 0; c < n_cb; ++c) {
            const float* cb  = codebook.data() + c * kDim;
            float        dot = 0.0f;
            for (std::size_t d = 0; d < kDim; ++d) dot += x[d] * cb[d];
            const float d2 = std::max(1e-6f, x2 + cb_norm2[c] - 2.0f * dot);
            if (d2 < best_d2[kTop - 1]) {
                std::size_t pos = kTop - 1;
                while (pos > 0 && d2 < best_d2[pos - 1]) {
                    best_d2[pos]  = best_d2[pos - 1];
                    best_idx[pos] = best_idx[pos - 1];
                    --pos;
                }
                best_d2[pos]  = d2;
                best_idx[pos] = c;
            }
        }

        float wsum = 0.0f;
        std::array<float, kTop> w{};
        for (std::size_t k = 0; k < kTop; ++k) {
            w[k] = 1.0f / std::max(best_d2[k], 1e-6f);
            wsum += w[k];
        }
        const float inv_wsum = (wsum > 1e-12f) ? (1.0f / wsum) : (1.0f / static_cast<float>(kTop));
        retr.fill(0.0f);
        for (std::size_t k = 0; k < kTop; ++k) {
            const float  wk = w[k] * inv_wsum;
            const float* cb = codebook.data() + best_idx[k] * kDim;
            for (std::size_t d = 0; d < kDim; ++d) retr[d] += wk * cb[d];
        }

        // Protect unvoiced consonant frames (f0 == 0) from over-retrieving vowel centroids
        const std::size_t f0_i     = std::min(f0_100hz.size() - 1, t * 2);
        const bool        unvoiced = (f0_100hz[f0_i] < 1.0f);
        const float       eff_rate = unvoiced ? (rate * protect) : rate;
        const float       keep     = 1.0f - eff_rate;
        for (std::size_t d = 0; d < kDim; ++d) {
            x[d] = x[d] * keep + retr[d] * eff_rate;
        }
    }
}

inline auto ShiftF0ToTargetMedian(
    std::vector<float>& f0,
    double              target_median_hz,
    double              semitone_bias,
    double              min_shift_st) -> double {
    std::vector<float> voiced;
    voiced.reserve(f0.size());
    for (float v : f0) {
        if (v > 60.0f) voiced.push_back(v);
    }
    if (voiced.empty()) return 0.0;

    const std::size_t mid = voiced.size() / 2;
    std::nth_element(voiced.begin(), voiced.begin() + static_cast<std::ptrdiff_t>(mid), voiced.end());
    const double src_med  = std::max(80.0, static_cast<double>(voiced[mid]));
    const double shift_st = std::clamp(12.0 * std::log2(target_median_hz / src_med) + semitone_bias, min_shift_st, 7.0);
    const float  ratio    = static_cast<float>(std::pow(2.0, shift_st / 12.0));
    for (float& v : f0) {
        if (v > 60.0f) v = std::clamp(v * ratio, 0.0f, 1050.0f);
    }
    return shift_st;
}

inline void ApplyPeakingEqBiquad(
    std::vector<float>& pcm,
    std::uint32_t       sample_rate,
    double              center_hz,
    double              gain_db,
    double              q) {
    if (pcm.empty() || sample_rate == 0 || std::abs(gain_db) < 0.05) return;
    const double A     = std::pow(10.0, gain_db / 40.0);
    const double w0    = 2.0 * kPi * center_hz / static_cast<double>(sample_rate);
    const double cos_w = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * std::max(0.1, q));
    const double a0    = 1.0 + alpha / A;
    const double b0    = (1.0 + alpha * A) / a0;
    const double b1    = (-2.0 * cos_w) / a0;
    const double b2    = (1.0 - alpha * A) / a0;
    const double a1    = (-2.0 * cos_w) / a0;
    const double a2    = (1.0 - alpha / A) / a0;

    double z1 = 0.0;
    double z2 = 0.0;
    for (float& s : pcm) {
        const double x = static_cast<double>(s);
        const double y = b0 * x + z1;
        z1             = b1 * x - a1 * y + z2;
        z2             = b2 * x - a2 * y;
        s              = static_cast<float>(y);
    }
}

inline auto F0ToCoarse(std::span<const float> f0) -> std::vector<std::int64_t> {
    const double f0_mel_min = 1127.0 * std::log(1.0 + 50.0 / 700.0);
    const double f0_mel_max = 1127.0 * std::log(1.0 + 1100.0 / 700.0);
    std::vector<std::int64_t> out(f0.size(), 1);
    for (std::size_t i = 0; i < f0.size(); ++i) {
        double m = 1127.0 * std::log(1.0 + static_cast<double>(std::max(0.0f, f0[i])) / 700.0);
        if (m > 0.0) {
            m = (m - f0_mel_min) * 254.0 / (f0_mel_max - f0_mel_min) + 1.0;
        }
        m      = std::clamp(m, 1.0, 255.0);
        out[i] = static_cast<std::int64_t>(std::llround(m));
    }
    return out;
}

}  // namespace neural_vc_detail

bool NeuralVcEngine::init(const NeuralVcConfig& cfg, std::string& error_out) {
    using namespace neural_vc_detail;
    cfg_ = cfg;
    ready_    = false;
    gpu_mode_ = false;

    const auto cv_path    = cfg_.model_dir / "contentvec_768.onnx";
    const auto rmvpe_path = cfg_.model_dir / "rmvpe.onnx";
    const auto gen_path   = cfg_.model_dir / "miku_v4x_orig_48k.onnx";
    for (const auto& p : {cv_path, rmvpe_path, gen_path}) {
        if (!std::filesystem::exists(p)) {
            error_out = "Missing Neural VC model: " + p.string();
            return false;
        }
    }

    const bool want_gpu = (cfg_.device != GuideDevice::Cpu);
    if (!runtime_.init(error_out)) return false;

    const bool use_dml = want_gpu && runtime_.has_directml();
    cv_sess_           = runtime_.create_session(cv_path, use_dml, error_out);
    if (!cv_sess_) return false;
    rmvpe_sess_ = runtime_.create_session(rmvpe_path, use_dml, error_out);
    if (!rmvpe_sess_) return false;
    gen_sess_ = runtime_.create_session(gen_path, use_dml, error_out);
    if (!gen_sess_) return false;

    rmvpe_mel_basis_ = BuildRmvpeMelBasis();
    rmvpe_hann_.resize(static_cast<std::size_t>(kRmvpeFft));
    for (int n = 0; n < kRmvpeFft; ++n) {
        rmvpe_hann_[static_cast<std::size_t>(n)] = static_cast<float>(
            0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(n) / static_cast<double>(kRmvpeFft))));
    }
    cents_mapping_.fill(0.0);
    for (int i = 0; i < 360; ++i) {
        cents_mapping_[static_cast<std::size_t>(i + 4)] = 20.0 * static_cast<double>(i) + 1997.3794084376191;
    }

    // Load optional compact float16 Miku ContentVec codebook (miku_cv_codebook.bin) for timbre locking
    codebook_.clear();
    codebook_norm2_.clear();
    codebook_count_ = 0;
    const auto cb_path = cfg_.model_dir / "miku_cv_codebook.bin";
    if (std::filesystem::exists(cb_path)) {
        std::ifstream ifs(cb_path, std::ios::binary);
        char          magic[4]{};
        std::uint32_t n_cb = 0;
        std::uint32_t dim  = 0;
        if (ifs.read(magic, 4) && std::memcmp(magic, "MKCB", 4) == 0 &&
            ifs.read(reinterpret_cast<char*>(&n_cb), 4) &&
            ifs.read(reinterpret_cast<char*>(&dim), 4) &&
            dim == 768 && n_cb > 0 && n_cb <= 16384) {
            std::vector<std::uint16_t> raw_fp16(static_cast<std::size_t>(n_cb) * 768u);
            if (ifs.read(reinterpret_cast<char*>(raw_fp16.data()),
                         static_cast<std::streamsize>(raw_fp16.size() * sizeof(std::uint16_t)))) {
                codebook_.resize(raw_fp16.size());
                codebook_norm2_.resize(n_cb, 0.0f);
                for (std::size_t c = 0; c < n_cb; ++c) {
                    float n2 = 0.0f;
                    for (std::size_t d = 0; d < 768; ++d) {
                        const float v = HalfToFloat(raw_fp16[c * 768 + d]);
                        codebook_[c * 768 + d] = v;
                        n2 += v * v;
                    }
                    codebook_norm2_[c] = n2;
                }
                codebook_count_ = n_cb;
            }
        }
    }

    gpu_mode_ = cv_sess_->is_directml() || rmvpe_sess_->is_directml() || gen_sess_->is_directml();
    ready_    = true;
    return true;
}

bool NeuralVcEngine::convert(
    std::span<const std::int16_t> guide_pcm16,
    std::uint32_t                 guide_sample_rate,
    std::uint32_t                 out_sample_rate,
    double                        pitch_shift_semitones,
    float                         master_gain,
    std::vector<float>&           out_pcm,
    NeuralVcMetrics*              metrics,
    std::string&                  error_out) const {
    using namespace neural_vc_detail;
    out_pcm.clear();
    if (!ready_) {
        error_out = "NeuralVcEngine is not initialized";
        return false;
    }
    if (guide_pcm16.empty() || guide_sample_rate == 0) {
        error_out = "Empty VOICEVOX guide PCM";
        return false;
    }

    const auto t_total0 = std::chrono::steady_clock::now();

    // 1. Convert PCM16 -> float32, resample guide_sr (24 kHz) -> 16 kHz, pad 100 ms silence on both ends
    std::vector<float> guide_f(guide_pcm16.size());
    constexpr float    kInvI16 = 1.0f / 32768.0f;
    for (std::size_t i = 0; i < guide_pcm16.size(); ++i) {
        guide_f[i] = static_cast<float>(guide_pcm16[i]) * kInvI16;
    }
    const auto        wav16     = ResampleWindowedSinc(guide_f, guide_sample_rate, kModelInSr);
    const std::size_t pad16     = static_cast<std::size_t>(std::llround(static_cast<double>(cfg_.pad_sec) * kModelInSr));
    std::vector<float> wav16_pad(wav16.size() + 2 * pad16, 0.0f);
    std::copy(wav16.begin(), wav16.end(), wav16_pad.begin() + static_cast<std::ptrdiff_t>(pad16));

    // 2. RMVPE F0 extraction (100 Hz)
    const auto  t_rmvpe0 = std::chrono::steady_clock::now();
    std::size_t mel_frames = 0;
    std::size_t mel_pad32  = 0;
    auto        log_mel    = ComputeRmvpeLogMel(wav16_pad, rmvpe_mel_basis_, rmvpe_hann_, mel_frames, mel_pad32);

    std::vector<tts_interop::OrtTensorData> rmvpe_outs;
    const std::array<tts_interop::OrtInputFeed, 1> rmvpe_in = {{
        {
            .name  = "mel",
            .dtype = tts_interop::OrtTensorData::DType::Float32,
            .shape = {1, static_cast<std::int64_t>(kRmvpeMels), static_cast<std::int64_t>(mel_pad32)},
            .data  = log_mel.data(),
            .bytes = log_mel.size() * sizeof(float),
        },
    }};
    const std::array<std::string_view, 1> rmvpe_out_names = {"hidden"};
    if (!rmvpe_sess_->run(rmvpe_in, rmvpe_out_names, rmvpe_outs, error_out)) return false;

    auto         f0       = DecodeRmvpeF0(rmvpe_outs[0].f32, mel_frames, cents_mapping_, cfg_.rmvpe_threshold);
    const double shift_st = ShiftF0ToTargetMedian(f0, cfg_.target_median_hz, pitch_shift_semitones, cfg_.min_shift_st);
    auto         f0c      = F0ToCoarse(f0);
    const double rmvpe_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_rmvpe0).count();

    // 3. ContentVec-768 semantic extraction (50 Hz -> 2x nearest upsample to 100 Hz)
    const auto t_cv0 = std::chrono::steady_clock::now();
    std::vector<tts_interop::OrtTensorData> cv_outs;
    const std::array<tts_interop::OrtInputFeed, 1> cv_in = {{
        {
            .name  = "audio_16k",
            .dtype = tts_interop::OrtTensorData::DType::Float32,
            .shape = {1, static_cast<std::int64_t>(wav16_pad.size())},
            .data  = wav16_pad.data(),
            .bytes = wav16_pad.size() * sizeof(float),
        },
    }};
    const std::array<std::string_view, 1> cv_out_names = {"feats_50hz"};
    if (!cv_sess_->run(cv_in, cv_out_names, cv_outs, error_out)) return false;
    if (cv_outs[0].shape.size() != 3 || cv_outs[0].shape[2] != 768) {
        error_out = "Unexpected ContentVec output shape";
        return false;
    }
    const std::size_t t50  = static_cast<std::size_t>(cv_outs[0].shape[1]);
    const std::size_t t100 = std::min(t50 * 2, f0.size());
    if (t100 < 4) {
        error_out = "Too few frames for Neural VC synthesis";
        return false;
    }

    if (codebook_count_ > 0 && cfg_.codebook_rate > 0.01f) {
        ApplyMikuCodebook(cv_outs[0].f32, t50, f0, codebook_, codebook_norm2_, codebook_count_,
                          cfg_.codebook_rate, cfg_.consonant_protect);
    }

    std::vector<float> phone(t100 * 768, 0.0f);
    for (std::size_t t = 0; t < t100; ++t) {
        const std::size_t src_t = std::min(t50 - 1, t / 2);
        std::memcpy(phone.data() + t * 768, cv_outs[0].f32.data() + src_t * 768, 768 * sizeof(float));
    }
    f0.resize(t100);
    f0c.resize(t100);
    const double cv_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_cv0).count();

    // 4. Miku V4X Original 48 kHz NSF-HiFiGAN Generator
    const auto         t_gen0 = std::chrono::steady_clock::now();
    const std::int64_t plen   = static_cast<std::int64_t>(t100);
    const std::int64_t sid    = 0;

    // Deterministic standard normal noise [1, 192, T] for flow prior
    std::vector<float> rnd(192 * t100);
    std::mt19937       rng(1234u);
    std::normal_distribution<float> ndist(0.0f, 1.0f);
    for (float& v : rnd) v = ndist(rng);

    std::vector<tts_interop::OrtTensorData> gen_outs;
    const std::array<tts_interop::OrtInputFeed, 6> gen_in = {{
        {.name = "phone",         .dtype = tts_interop::OrtTensorData::DType::Float32, .shape = {1, plen, 768},  .data = phone.data(), .bytes = phone.size() * sizeof(float)},
        {.name = "phone_lengths", .dtype = tts_interop::OrtTensorData::DType::Int64,   .shape = {1},             .data = &plen,        .bytes = sizeof(plen)},
        {.name = "pitch",         .dtype = tts_interop::OrtTensorData::DType::Int64,   .shape = {1, plen},       .data = f0c.data(),   .bytes = f0c.size() * sizeof(std::int64_t)},
        {.name = "pitchf",        .dtype = tts_interop::OrtTensorData::DType::Float32, .shape = {1, plen},       .data = f0.data(),    .bytes = f0.size() * sizeof(float)},
        {.name = "sid",           .dtype = tts_interop::OrtTensorData::DType::Int64,   .shape = {1},             .data = &sid,         .bytes = sizeof(sid)},
        {.name = "rnd",           .dtype = tts_interop::OrtTensorData::DType::Float32, .shape = {1, 192, plen},  .data = rnd.data(),   .bytes = rnd.size() * sizeof(float)},
    }};
    const std::array<std::string_view, 1> gen_out_names = {"audio"};
    if (!gen_sess_->run(gen_in, gen_out_names, gen_outs, error_out)) return false;
    const double gen_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_gen0).count();

    // 5. Trim 100 ms padding, resample 48 kHz -> out_sample_rate, match studio active RMS loudness
    const auto&       raw48       = gen_outs[0].f32;
    const std::size_t pad48       = static_cast<std::size_t>(std::llround(static_cast<double>(cfg_.pad_sec) * kModelOutSr));
    const std::size_t target48    = static_cast<std::size_t>(std::llround(
        static_cast<double>(guide_pcm16.size()) * static_cast<double>(kModelOutSr) / static_cast<double>(guide_sample_rate)));
    std::vector<float> trimmed48(target48, 0.0f);
    if (pad48 < raw48.size()) {
        const std::size_t copy_n = std::min(target48, raw48.size() - pad48);
        std::memcpy(trimmed48.data(), raw48.data() + pad48, copy_n * sizeof(float));
    }

    // Miku 2.6 kHz presence formant lift (calibrated from sm30088097 pure vocal profile)
    ApplyPeakingEqBiquad(trimmed48, kModelOutSr, cfg_.presence_eq_hz, cfg_.presence_eq_db, cfg_.presence_eq_q);

    const std::uint32_t dst_sr = out_sample_rate ? out_sample_rate : kModelOutSr;
    out_pcm                    = ResampleWindowedSinc(trimmed48, kModelOutSr, dst_sr);

    // Match studio active RMS (~0.172) & soft-limit peaks (seamless A/B with Hold-to-Ref VOICEVOX)
    double peak = 0.0;
    for (float s : out_pcm) peak = std::max(peak, std::abs(static_cast<double>(s)));
    if (peak > 1e-4) {
        const double thresh = peak * 0.04;
        double       sq     = 0.0;
        std::size_t  act    = 0;
        for (float s : out_pcm) {
            const double a = std::abs(static_cast<double>(s));
            if (a > thresh) {
                sq += a * a;
                ++act;
            }
        }
        const double rms   = (act > 0) ? std::sqrt(sq / static_cast<double>(act)) : peak;
        const double gain  = std::clamp((rms > 1e-5) ? (0.172 / rms) : 1.0, 0.25, 3.5) * static_cast<double>(master_gain);
        for (float& s : out_pcm) {
            double v = static_cast<double>(s) * gain;
            if (std::abs(v) > 0.82) {
                const double sgn = (v >= 0.0) ? 1.0 : -1.0;
                v                = sgn * (0.82 + 0.14 * std::tanh((std::abs(v) - 0.82) / 0.14));
            }
            s = static_cast<float>(v);
        }
    }

    if (metrics) {
        metrics->rmvpe_ms       = rmvpe_ms;
        metrics->contentvec_ms  = cv_ms;
        metrics->generator_ms   = gen_ms;
        metrics->total_ms       = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_total0).count();
        metrics->pitch_shift_st = shift_st;
        metrics->used_directml  = gpu_mode_;

        // Slice unpadded 100 Hz (10 ms) RMVPE F0 contour matching [0 .. guide duration]
        const std::size_t pad100 = static_cast<std::size_t>(std::llround(static_cast<double>(cfg_.pad_sec) * 100.0));
        const std::size_t dur100 = std::max<std::size_t>(
            1, static_cast<std::size_t>(std::llround(static_cast<double>(guide_pcm16.size()) * 100.0 / static_cast<double>(guide_sample_rate))));
        metrics->f0_100hz.assign(dur100, 0.0f);
        if (pad100 < f0.size()) {
            const std::size_t copy_n = std::min(dur100, f0.size() - pad100);
            std::memcpy(metrics->f0_100hz.data(), f0.data() + pad100, copy_n * sizeof(float));
        }
    }
    return true;
}

auto BuildAcousticSnapshot(
    std::uint64_t            snapshot_id,
    std::string_view         text,
    std::string_view         model_name,
    std::span<const float>   pcm,
    std::uint32_t            sample_rate,
    std::span<const float>   f0_100hz,
    const GuideProsodyTrack* guide,
    double                   synth_ms,
    double                   ttfa_ms) -> AcousticSnapshot {
    using namespace neural_vc_detail;

    AcousticSnapshot snap;
    snap.id              = snapshot_id;
    snap.backend         = SynthBackend::Neural;
    snap.text            = std::string(text);
    snap.voicebank_name  = std::string(model_name);
    snap.xsy_enabled     = false;
    snap.sample_rate     = sample_rate ? sample_rate : 44100u;
    snap.synth_ms        = synth_ms;
    snap.ttfa_ms         = ttfa_ms;
    snap.frame_period_ms = 10.0;

    if (!pcm.empty()) {
        snap.duration_ms = (static_cast<double>(pcm.size()) * 1000.0) / static_cast<double>(snap.sample_rate);
        snap.rtf         = (snap.duration_ms > 0.0) ? (synth_ms / snap.duration_ms) : 0.0;

        double sum_sq = 0.0;
        double peak   = 0.0;
        for (float s : pcm) {
            const double v = static_cast<double>(s);
            sum_sq += v * v;
            peak = std::max(peak, std::abs(v));
        }
        snap.rms  = std::sqrt(sum_sq / static_cast<double>(pcm.size()));
        snap.peak = peak;

        const std::size_t win = std::max<std::size_t>(1, static_cast<std::size_t>(0.010 * static_cast<double>(snap.sample_rate)));
        double            max_crest = 0.0;
        for (std::size_t i = 0; i + win <= pcm.size(); i += win) {
            double wsq = 0.0;
            double wpk = 0.0;
            for (std::size_t k = 0; k < win; ++k) {
                const double v = static_cast<double>(pcm[i + k]);
                wsq += v * v;
                wpk = std::max(wpk, std::abs(v));
            }
            const double wrms = std::sqrt(wsq / static_cast<double>(win));
            if (wrms > 0.015) max_crest = std::max(max_crest, wpk / wrms);
        }
        snap.local_crest = max_crest;

        // 1. 480-bin waveform min/max envelope
        constexpr std::size_t kWaveBins = 480;
        snap.wave_min.assign(kWaveBins, 0.0f);
        snap.wave_max.assign(kWaveBins, 0.0f);
        for (std::size_t b = 0; b < kWaveBins; ++b) {
            const std::size_t i0 = (b * pcm.size()) / kWaveBins;
            const std::size_t i1 = std::max(i0 + 1, ((b + 1) * pcm.size()) / kWaveBins);
            float             mn = 0.0f;
            float             mx = 0.0f;
            for (std::size_t i = i0; i < std::min(i1, pcm.size()); ++i) {
                mn = std::min(mn, pcm[i]);
                mx = std::max(mx, pcm[i]);
            }
            snap.wave_min[b] = mn;
            snap.wave_max[b] = mx;
        }

        // 2. 144x44 log-magnitude STFT spectrogram (0..8 kHz)
        constexpr std::uint32_t kSpecCols = 144;
        constexpr std::uint32_t kSpecRows = 44;
        constexpr std::size_t   kFftN     = 512;
        snap.spec_cols                    = kSpecCols;
        snap.spec_rows                    = kSpecRows;
        snap.spec_mag.assign(static_cast<std::size_t>(kSpecCols) * kSpecRows, 0.0f);

        std::array<double, kFftN> hann{};
        for (std::size_t i = 0; i < kFftN; ++i) {
            hann[i] = 0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(kFftN)));
        }
        const double                      max_freq_hz = 8000.0;
        const double                      bin_hz      = static_cast<double>(snap.sample_rate) / static_cast<double>(kFftN);
        std::vector<std::complex<double>> buf(kFftN);
        std::vector<double>               mag_db(static_cast<std::size_t>(kSpecCols) * kSpecRows, -90.0);
        double                            global_max_db = -90.0;

        for (std::uint32_t c = 0; c < kSpecCols; ++c) {
            const std::size_t center = (static_cast<std::size_t>(c) * pcm.size()) / kSpecCols;
            const int         start  = static_cast<int>(center) - static_cast<int>(kFftN / 2);
            for (std::size_t i = 0; i < kFftN; ++i) {
                const int idx = start + static_cast<int>(i);
                const double s = (idx >= 0 && idx < static_cast<int>(pcm.size())) ? static_cast<double>(pcm[static_cast<std::size_t>(idx)]) : 0.0;
                buf[i] = std::complex<double>(s * hann[i], 0.0);
            }
            FftRadix2InPlace(buf);
            for (std::uint32_t r = 0; r < kSpecRows; ++r) {
                const double      f_lo = (static_cast<double>(r) / static_cast<double>(kSpecRows)) * max_freq_hz;
                const double      f_hi = (static_cast<double>(r + 1) / static_cast<double>(kSpecRows)) * max_freq_hz;
                const std::size_t k0   = std::clamp<std::size_t>(static_cast<std::size_t>(std::floor(f_lo / bin_hz)), 1u, kFftN / 2 - 1);
                const std::size_t k1   = std::clamp<std::size_t>(static_cast<std::size_t>(std::ceil(f_hi / bin_hz)), k0 + 1, kFftN / 2);
                double            e    = 0.0;
                for (std::size_t k = k0; k < k1; ++k) e = std::max(e, std::abs(buf[k]));
                const double db = 20.0 * std::log10(std::max(1e-5, e / static_cast<double>(kFftN)));
                mag_db[static_cast<std::size_t>(r) * kSpecCols + c] = db;
                global_max_db = std::max(global_max_db, db);
            }
        }
        const double floor_db = global_max_db - 62.0;
        for (std::size_t i = 0; i < snap.spec_mag.size(); ++i) {
            snap.spec_mag[i] = static_cast<float>(std::clamp((mag_db[i] - floor_db) / 62.0, 0.0, 1.0));
        }
    }

    // 3. 10 ms frame-level RMVPE F0 + RMS energy envelope
    const std::size_t n_frames = std::max<std::size_t>(
        f0_100hz.size(),
        snap.duration_ms > 0.0 ? static_cast<std::size_t>(std::ceil(snap.duration_ms / snap.frame_period_ms)) : 0u);
    if (n_frames > 0) {
        snap.f0_hz.assign(n_frames, 0.0f);
        snap.voiced.assign(n_frames, 0u);
        snap.rel_log_energy.assign(n_frames, -3.0f);
        snap.brightness_delta.assign(n_frames, 0.0f);
        snap.breathiness_delta.assign(n_frames, 0.0f);
        snap.xsy_soft.assign(n_frames, 0.0f);
        snap.xsy_solid.assign(n_frames, 0.0f);

        for (std::size_t t = 0; t < std::min(n_frames, f0_100hz.size()); ++t) {
            if (f0_100hz[t] > 60.0f) {
                snap.f0_hz[t]  = f0_100hz[t];
                snap.voiced[t] = 1u;
            }
        }
        if (!pcm.empty()) {
            const double      ref_rms = std::max(1e-4, snap.rms);
            const std::size_t hop     = std::max<std::size_t>(1, static_cast<std::size_t>(0.010 * static_cast<double>(snap.sample_rate)));
            for (std::size_t t = 0; t < n_frames; ++t) {
                const std::size_t i0 = std::min(pcm.size(), t * hop);
                const std::size_t i1 = std::min(pcm.size(), i0 + hop);
                if (i1 <= i0) continue;
                double sq = 0.0;
                for (std::size_t i = i0; i < i1; ++i) sq += static_cast<double>(pcm[i]) * static_cast<double>(pcm[i]);
                const double r = std::sqrt(sq / static_cast<double>(i1 - i0));
                snap.rel_log_energy[t] = static_cast<float>(std::clamp(2.0 * std::log(std::max(1e-3, r / ref_rms)), -3.2, 1.0));
            }
        }
    }

    // 4. Phoneme alignment spans from VOICEVOX guide
    if (guide) {
        snap.spans.reserve(guide->spans.size());
        for (const auto& sp : guide->spans) {
            snap.spans.push_back(AcousticPhonemeSpan{
                .label       = sp.oj_phoneme,
                .start_ms    = sp.start_ms,
                .end_ms      = sp.end_ms,
                .is_vowel    = sp.is_vowel,
                .is_voiced   = sp.is_voiced,
                .is_devoiced = sp.is_devoiced,
                .is_pause    = sp.is_pause,
                .is_raw_cons = false,
            });
        }
    }

    return snap;
}

}  // namespace hitagi::examples::miku::tts
