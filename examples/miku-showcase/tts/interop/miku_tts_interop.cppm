module;

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dml_provider_factory.h>
#endif
#include <onnxruntime_c_api.h>
#include <voicevox_core.h>

export module miku_tts.interop;

import std;

export namespace hitagi::examples::miku::tts_interop {

// ── VOICEVOX Core C API exports (from <voicevox_core.h>) ─────────────────────
using ::OpenJtalkRc;
using ::VOICEVOX_ACCELERATION_MODE_AUTO;
using ::VOICEVOX_ACCELERATION_MODE_CPU;
using ::VOICEVOX_ACCELERATION_MODE_GPU;
using ::VOICEVOX_RESULT_OK;
using ::VoicevoxAccelerationMode;
using ::VoicevoxInitializeOptions;
using ::VoicevoxLoadOnnxruntimeOptions;
using ::VoicevoxLoadVoiceModelOptions;
using ::VoicevoxOnnxruntime;
using ::VoicevoxResultCode;
using ::VoicevoxStyleId;
using ::VoicevoxSynthesisOptions;
using ::VoicevoxSynthesizer;
using ::VoicevoxVoiceModelFile;

using ::voicevox_bytes_free;
using ::voicevox_error_result_to_message;
using ::voicevox_get_onnxruntime_lib_recommended_unversioned_filename;
using ::voicevox_get_version;
using ::voicevox_make_default_initialize_options;
using ::voicevox_make_default_load_onnxruntime_options;
using ::voicevox_make_default_load_voice_model_options;
using ::voicevox_make_default_synthesis_options;
using ::voicevox_onnxruntime_load_once;
using ::voicevox_open_jtalk_rc_delete;
using ::voicevox_open_jtalk_rc_new;
using ::voicevox_string_free;
using ::voicevox_synthesizer_create_audio_query;
using ::voicevox_synthesizer_delete;
using ::voicevox_synthesizer_is_gpu_mode;
using ::voicevox_synthesizer_load_voice_model;
using ::voicevox_synthesizer_new;
using ::voicevox_synthesizer_synthesis;
using ::voicevox_voice_model_file_delete;
using ::voicevox_voice_model_file_open;

// ── ONNX Runtime + DirectML C++ Wrapper (from <onnxruntime_c_api.h>) ─────────
struct OrtTensorData {
    enum class DType : std::uint8_t {
        Float32 = static_cast<std::uint8_t>(::ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT),
        Int64   = static_cast<std::uint8_t>(::ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64),
    };
    DType                     dtype = DType::Float32;
    std::vector<std::int64_t> shape;
    std::vector<float>        f32;
    std::vector<std::int64_t> i64;
};

struct OrtInputFeed {
    std::string_view          name;
    OrtTensorData::DType      dtype = OrtTensorData::DType::Float32;
    std::vector<std::int64_t> shape;
    const void*               data  = nullptr;
    std::size_t               bytes = 0;
};

namespace ort_detail {

inline bool CheckStatus(const ::OrtApi* api, ::OrtStatus* st, std::string& err, std::string_view ctx) {
    if (!st) return true;
    const char* msg = api->GetErrorMessage(st);
    err             = std::string(ctx) + ": " + (msg ? msg : "unknown ORT error");
    api->ReleaseStatus(st);
    return false;
}

}  // namespace ort_detail

class OrtSession final {
public:
    OrtSession(const ::OrtApi* api, ::OrtSession* session, ::OrtMemoryInfo* mem_info, bool is_dml) noexcept
        : api_(api), session_(session), mem_info_(mem_info), is_dml_(is_dml) {}

    ~OrtSession() {
        if (api_ && session_) api_->ReleaseSession(session_);
    }

    OrtSession(const OrtSession&)            = delete;
    OrtSession& operator=(const OrtSession&) = delete;

    [[nodiscard]] bool is_directml() const noexcept { return is_dml_; }

    bool run(std::span<const OrtInputFeed>     inputs,
             std::span<const std::string_view> output_names,
             std::vector<OrtTensorData>&       outputs_out,
             std::string&                      error_out) const {
        std::lock_guard<std::mutex> lock(run_mutex_);
        outputs_out.clear();
        if (!api_ || !session_ || !mem_info_) {
            error_out = "ORT session not initialized";
            return false;
        }

        std::vector<std::string>  in_name_storage;
        std::vector<const char*>  in_names;
        std::vector<::OrtValue*>  in_vals;
        in_name_storage.reserve(inputs.size());
        in_names.reserve(inputs.size());
        in_vals.reserve(inputs.size());

        auto cleanup_inputs = [&]() {
            for (auto* v : in_vals) api_->ReleaseValue(v);
        };

        for (const auto& inp : inputs) {
            in_name_storage.emplace_back(inp.name);
            in_names.push_back(in_name_storage.back().c_str());
            ::OrtValue* val = nullptr;
            const auto  dt  = static_cast<::ONNXTensorElementDataType>(inp.dtype);
            if (!ort_detail::CheckStatus(
                    api_,
                    api_->CreateTensorWithDataAsOrtValue(
                        mem_info_, const_cast<void*>(inp.data), inp.bytes,
                        inp.shape.data(), inp.shape.size(), dt, &val),
                    error_out, "CreateTensorWithDataAsOrtValue")) {
                cleanup_inputs();
                return false;
            }
            in_vals.push_back(val);
        }

        std::vector<std::string> out_name_storage;
        std::vector<const char*> out_names;
        out_name_storage.reserve(output_names.size());
        out_names.reserve(output_names.size());
        for (const auto sv : output_names) {
            out_name_storage.emplace_back(sv);
            out_names.push_back(out_name_storage.back().c_str());
        }

        std::vector<::OrtValue*> out_vals(output_names.size(), nullptr);
        const bool               ok = ort_detail::CheckStatus(
            api_,
            api_->Run(session_, nullptr,
                      in_names.data(), in_vals.data(), in_vals.size(),
                      out_names.data(), out_names.size(), out_vals.data()),
            error_out, "OrtApi::Run");
        cleanup_inputs();
        if (!ok) {
            for (auto* v : out_vals) {
                if (v) api_->ReleaseValue(v);
            }
            return false;
        }

        outputs_out.resize(out_vals.size());
        bool extract_ok = true;
        for (std::size_t i = 0; i < out_vals.size(); ++i) {
            auto* v = out_vals[i];
            if (!v) {
                extract_ok = false;
                error_out  = "ORT output value is null";
                break;
            }
            ::OrtTensorTypeAndShapeInfo* info = nullptr;
            if (!ort_detail::CheckStatus(api_, api_->GetTensorTypeAndShape(v, &info), error_out, "GetTensorTypeAndShape")) {
                extract_ok = false;
                break;
            }
            ::ONNXTensorElementDataType elem_type = ::ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
            std::size_t                 rank      = 0;
            std::size_t                 elem_cnt  = 0;
            bool                        info_ok   = ort_detail::CheckStatus(api_, api_->GetTensorElementType(info, &elem_type), error_out, "GetTensorElementType") &&
                                                    ort_detail::CheckStatus(api_, api_->GetDimensionsCount(info, &rank), error_out, "GetDimensionsCount") &&
                                                    ort_detail::CheckStatus(api_, api_->GetTensorShapeElementCount(info, &elem_cnt), error_out, "GetTensorShapeElementCount");
            if (info_ok) {
                outputs_out[i].shape.resize(rank);
                info_ok = ort_detail::CheckStatus(api_, api_->GetDimensions(info, outputs_out[i].shape.data(), rank), error_out, "GetDimensions");
            }
            api_->ReleaseTensorTypeAndShapeInfo(info);
            if (!info_ok) {
                extract_ok = false;
                break;
            }

            void* raw_ptr = nullptr;
            if (!ort_detail::CheckStatus(api_, api_->GetTensorMutableData(v, &raw_ptr), error_out, "GetTensorMutableData")) {
                extract_ok = false;
                break;
            }
            if (elem_type == ::ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
                outputs_out[i].dtype = OrtTensorData::DType::Float32;
                outputs_out[i].f32.resize(elem_cnt);
                if (elem_cnt > 0) std::memcpy(outputs_out[i].f32.data(), raw_ptr, elem_cnt * sizeof(float));
            } else if (elem_type == ::ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64) {
                outputs_out[i].dtype = OrtTensorData::DType::Int64;
                outputs_out[i].i64.resize(elem_cnt);
                if (elem_cnt > 0) std::memcpy(outputs_out[i].i64.data(), raw_ptr, elem_cnt * sizeof(std::int64_t));
            } else {
                error_out  = "Unsupported ORT output element type: " + std::to_string(static_cast<int>(elem_type));
                extract_ok = false;
                break;
            }
        }
        for (auto* v : out_vals) {
            if (v) api_->ReleaseValue(v);
        }
        return extract_ok;
    }

private:
    const ::OrtApi*    api_      = nullptr;
    ::OrtSession*      session_  = nullptr;
    ::OrtMemoryInfo*   mem_info_ = nullptr;
    bool               is_dml_   = false;
    mutable std::mutex run_mutex_;
};

class OrtRuntime final {
public:
    OrtRuntime() = default;

    ~OrtRuntime() {
        if (api_) {
            if (mem_info_) api_->ReleaseMemoryInfo(mem_info_);
            if (env_) api_->ReleaseEnv(env_);
        }
    }

    OrtRuntime(const OrtRuntime&)            = delete;
    OrtRuntime& operator=(const OrtRuntime&) = delete;

    bool init(std::string& error_out) {
        if (env_) return true;
        const auto* base = ::OrtGetApiBase();
        if (!base || !base->GetApi) {
            error_out = "OrtGetApiBase returned null";
            return false;
        }
        api_ = base->GetApi(ORT_API_VERSION);
        if (!api_) {
            error_out = "OrtApiBase::GetApi(ORT_API_VERSION) returned null";
            return false;
        }
        if (!ort_detail::CheckStatus(api_, api_->CreateEnv(::ORT_LOGGING_LEVEL_ERROR, "miku_neural_vc", &env_), error_out, "CreateEnv")) {
            return false;
        }
        if (!ort_detail::CheckStatus(
                api_, api_->CreateCpuMemoryInfo(::OrtArenaAllocator, ::OrtMemTypeDefault, &mem_info_),
                error_out, "CreateCpuMemoryInfo")) {
            return false;
        }
        return true;
    }

    [[nodiscard]] bool has_directml() const noexcept {
#ifdef _WIN32
        return api_ != nullptr;
#else
        return false;
#endif
    }

    auto create_session(const std::filesystem::path& model_path, bool prefer_dml, std::string& error_out) const
        -> std::unique_ptr<OrtSession> {
        if (!api_ || !env_ || !mem_info_) {
            error_out = "OrtRuntime not initialized";
            return nullptr;
        }
        ::OrtSessionOptions* opts = nullptr;
        if (!ort_detail::CheckStatus(api_, api_->CreateSessionOptions(&opts), error_out, "CreateSessionOptions")) {
            return nullptr;
        }

        bool used_dml = false;
        (void)api_->SetSessionGraphOptimizationLevel(opts, ::ORT_ENABLE_ALL);
#ifdef _WIN32
        if (prefer_dml) {
            (void)api_->SetSessionExecutionMode(opts, ::ORT_SEQUENTIAL);
            (void)api_->DisableMemPattern(opts);
            ::OrtStatus* dml_st = ::OrtSessionOptionsAppendExecutionProvider_DML(opts, 0);
            if (!dml_st) {
                used_dml = true;
            } else {
                api_->ReleaseStatus(dml_st);
            }
        }
#else
        (void)prefer_dml;
#endif
        if (!used_dml) {
            (void)api_->SetIntraOpNumThreads(opts, 4);
            (void)api_->SetInterOpNumThreads(opts, 1);
        }

        ::OrtSession* sess = nullptr;
        const bool    ok   = ort_detail::CheckStatus(
            api_, api_->CreateSession(env_, model_path.c_str(), opts, &sess),
            error_out, "CreateSession(" + model_path.filename().string() + ")");
        api_->ReleaseSessionOptions(opts);
        if (!ok || !sess) return nullptr;
        return std::make_unique<OrtSession>(api_, sess, mem_info_, used_dml);
    }

private:
    const ::OrtApi*  api_      = nullptr;
    ::OrtEnv*        env_      = nullptr;
    ::OrtMemoryInfo* mem_info_ = nullptr;
};

}  // namespace hitagi::examples::miku::tts_interop
