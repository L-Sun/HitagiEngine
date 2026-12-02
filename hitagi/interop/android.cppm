module;

#ifdef __ANDROID__
#include <aaudio/AAudio.h>
#include <android/asset_manager.h>
#include <android/configuration.h>
#include <android/input.h>
#include <android/log.h>
#include <android/looper.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <android/performance_hint.h>
#include <android_native_app_glue.h>
#include <jni.h>
#include <unistd.h>
#endif

export module interop.android;

import std;

#ifdef __ANDROID__
export namespace hitagi::interop::android {

// Native App Glue & Looper
using ::ALooper_pollOnce;
using ::android_app;
using ::android_poll_source;
using ::app_dummy;

inline constexpr int kAppCmdInputChanged       = APP_CMD_INPUT_CHANGED;
inline constexpr int kAppCmdInitWindow         = APP_CMD_INIT_WINDOW;
inline constexpr int kAppCmdTermWindow         = APP_CMD_TERM_WINDOW;
inline constexpr int kAppCmdWindowResized      = APP_CMD_WINDOW_RESIZED;
inline constexpr int kAppCmdWindowRedrawNeeded = APP_CMD_WINDOW_REDRAW_NEEDED;
inline constexpr int kAppCmdContentRectChanged = APP_CMD_CONTENT_RECT_CHANGED;
inline constexpr int kAppCmdGainedFocus        = APP_CMD_GAINED_FOCUS;
inline constexpr int kAppCmdLostFocus          = APP_CMD_LOST_FOCUS;
inline constexpr int kAppCmdConfigChanged      = APP_CMD_CONFIG_CHANGED;
inline constexpr int kAppCmdLowMemory          = APP_CMD_LOW_MEMORY;
inline constexpr int kAppCmdStart              = APP_CMD_START;
inline constexpr int kAppCmdResume             = APP_CMD_RESUME;
inline constexpr int kAppCmdSaveState          = APP_CMD_SAVE_STATE;
inline constexpr int kAppCmdPause              = APP_CMD_PAUSE;
inline constexpr int kAppCmdStop               = APP_CMD_STOP;
inline constexpr int kAppCmdDestroy            = APP_CMD_DESTROY;

// Native Window & Configuration
using ::AConfiguration;
using ::AConfiguration_getDensity;
using ::ANativeActivity;
using ::ANativeActivity_finish;
using ::ANativeWindow;
using ::ANativeWindow_getHeight;
using ::ANativeWindow_getWidth;

inline constexpr int kDensityDefault = ACONFIGURATION_DENSITY_DEFAULT;
inline constexpr int kDensityNone    = ACONFIGURATION_DENSITY_NONE;
inline constexpr int kDensityAny     = ACONFIGURATION_DENSITY_ANY;

// Asset Manager
using ::AAsset;
using ::AAsset_close;
using ::AAsset_getLength64;
using ::AAsset_read;
using ::AAssetDir;
using ::AAssetDir_close;
using ::AAssetDir_getNextFileName;
using ::AAssetManager;
using ::AAssetManager_open;
using ::AAssetManager_openDir;

inline constexpr int kAssetModeBuffer    = AASSET_MODE_BUFFER;
inline constexpr int kAssetModeStreaming = AASSET_MODE_STREAMING;

// Input Events
using ::AInputEvent;
using ::AInputEvent_getType;
using ::AKeyEvent_getAction;
using ::AKeyEvent_getKeyCode;
using ::AMotionEvent_getAction;
using ::AMotionEvent_getPointerCount;
using ::AMotionEvent_getPointerId;
using ::AMotionEvent_getX;
using ::AMotionEvent_getY;

inline constexpr int kInputEventTypeKey         = AINPUT_EVENT_TYPE_KEY;
inline constexpr int kInputEventTypeMotion      = AINPUT_EVENT_TYPE_MOTION;
inline constexpr int kMotionActionMask          = AMOTION_EVENT_ACTION_MASK;
inline constexpr int kMotionActionPointerShift  = AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
inline constexpr int kMotionActionPointerMask   = AMOTION_EVENT_ACTION_POINTER_INDEX_MASK;
inline constexpr int kMotionActionDown          = AMOTION_EVENT_ACTION_DOWN;
inline constexpr int kMotionActionUp            = AMOTION_EVENT_ACTION_UP;
inline constexpr int kMotionActionMove          = AMOTION_EVENT_ACTION_MOVE;
inline constexpr int kMotionActionCancel        = AMOTION_EVENT_ACTION_CANCEL;
inline constexpr int kMotionActionPointerDown   = AMOTION_EVENT_ACTION_POINTER_DOWN;
inline constexpr int kMotionActionPointerUp     = AMOTION_EVENT_ACTION_POINTER_UP;
inline constexpr int kKeyActionDown             = AKEY_EVENT_ACTION_DOWN;
inline constexpr int kKeyCodeBack               = AKEYCODE_BACK;
inline constexpr int kKeyCodeDpadLeft           = AKEYCODE_DPAD_LEFT;
inline constexpr int kKeyCodeDpadRight          = AKEYCODE_DPAD_RIGHT;
inline constexpr int kKeyCodeDel                = AKEYCODE_DEL;
inline constexpr int kKeyCodeForwardDel         = AKEYCODE_FORWARD_DEL;
inline constexpr int kKeyCodeMoveHome           = AKEYCODE_MOVE_HOME;
inline constexpr int kKeyCodeMoveEnd            = AKEYCODE_MOVE_END;
inline constexpr int kKeyCodeEnter              = AKEYCODE_ENTER;
inline constexpr int kKeyCodeNumpadEnter        = AKEYCODE_NUMPAD_ENTER;
inline constexpr int kKeyCodeEscape             = AKEYCODE_ESCAPE;

// Logging
inline void log_info(const char* tag, const char* msg) { __android_log_write(ANDROID_LOG_INFO, tag, msg); }
inline void log_warn(const char* tag, const char* msg) { __android_log_write(ANDROID_LOG_WARN, tag, msg); }
inline void log_error(const char* tag, const char* msg) { __android_log_write(ANDROID_LOG_ERROR, tag, msg); }

// AAudio (low-latency native Android audio)
using ::AAudio_convertResultToText;
using ::AAudio_createStreamBuilder;
using ::aaudio_data_callback_result_t;
using ::aaudio_result_t;
using ::AAudioStream;
using ::AAudioStream_close;
using ::AAudioStream_getChannelCount;
using ::AAudioStream_getFramesPerBurst;
using ::AAudioStream_getPerformanceMode;
using ::AAudioStream_getSampleRate;
using ::AAudioStream_requestStart;
using ::AAudioStream_requestStop;
using ::AAudioStreamBuilder;
using ::AAudioStreamBuilder_delete;
using ::AAudioStreamBuilder_openStream;
using ::AAudioStreamBuilder_setChannelCount;
using ::AAudioStreamBuilder_setDataCallback;
using ::AAudioStreamBuilder_setDirection;
using ::AAudioStreamBuilder_setFormat;
using ::AAudioStreamBuilder_setPerformanceMode;
using ::AAudioStreamBuilder_setSampleRate;
using ::AAudioStreamBuilder_setSharingMode;
using ::AAudioStreamBuilder_setUsage;

inline constexpr auto kAAudioOk                    = AAUDIO_OK;
inline constexpr auto kAAudioDirectionOutput       = AAUDIO_DIRECTION_OUTPUT;
inline constexpr auto kAAudioFormatFloat           = AAUDIO_FORMAT_PCM_FLOAT;
inline constexpr auto kAAudioSharingShared         = AAUDIO_SHARING_MODE_SHARED;
inline constexpr auto kAAudioPerfNone              = AAUDIO_PERFORMANCE_MODE_NONE;
inline constexpr auto kAAudioPerfLowLatency        = AAUDIO_PERFORMANCE_MODE_LOW_LATENCY;
inline constexpr auto kAAudioUsageMedia            = AAUDIO_USAGE_MEDIA;
inline constexpr auto kAAudioCallbackContinue      = AAUDIO_CALLBACK_RESULT_CONTINUE;
inline constexpr auto kAAudioCallbackStop          = AAUDIO_CALLBACK_RESULT_STOP;

// Android Dynamic Performance Framework (ADPF) Performance Hint API (API 33+)
using ::APerformanceHint_closeSession;
using ::APerformanceHint_createSession;
using ::APerformanceHint_getManager;
using ::APerformanceHint_reportActualWorkDuration;
using ::APerformanceHintManager;
using ::APerformanceHintSession;
inline auto current_tid() noexcept -> int32_t { return static_cast<int32_t>(::gettid()); }

// Engine-generic Android Soft Keyboard / IME bridge (binds to any NativeActivity subclass
// declaring nativeOnHitagiImeEvent, nativeOnHitagiImeHeight, and setHitagiImeActive).
struct AndroidImeEvent {
    enum class Kind : std::int32_t {
        Start  = 0,
        Update = 1,
        Commit = 2,
        End    = 3,
        Key    = 4,
        Blur   = 5,
        Select = 6,
    };
    Kind          kind     = Kind::Commit;
    std::string   utf8;
    std::uint32_t caret    = 0;
    std::int32_t  key_code = 0;
};

inline constexpr std::int32_t kImeKeyBackspace = 1;
inline constexpr std::int32_t kImeKeyDelete    = 2;
inline constexpr std::int32_t kImeKeyEnter     = 3;
inline constexpr std::int32_t kImeKeyLeft      = 4;
inline constexpr std::int32_t kImeKeyRight     = 5;
inline constexpr std::int32_t kImeKeyEscape    = 6;
inline constexpr std::int32_t kImeKeyHome      = 7;
inline constexpr std::int32_t kImeKeyEnd       = 8;

namespace ime_detail {
inline std::mutex                   g_ImeMutex;
inline std::vector<AndroidImeEvent> g_ImeEvents;
inline std::atomic<std::uint32_t>   g_ImeHeightPx{0};

inline void JNICALL NativeOnHitagiImeEvent(::JNIEnv* env, ::jclass, ::jint kind, ::jbyteArray utf8_bytes,
                                           ::jint caret, ::jint key_code) {
    AndroidImeEvent ev;
    ev.kind     = static_cast<AndroidImeEvent::Kind>(kind);
    ev.caret    = caret > 0 ? static_cast<std::uint32_t>(caret) : 0u;
    ev.key_code = static_cast<std::int32_t>(key_code);
    if (env && utf8_bytes) {
        const ::jsize len = env->GetArrayLength(utf8_bytes);
        if (len > 0) {
            ev.utf8.resize(static_cast<std::size_t>(len));
            env->GetByteArrayRegion(utf8_bytes, 0, len, reinterpret_cast<::jbyte*>(ev.utf8.data()));
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
                ev.utf8.clear();
            }
        }
    }
    std::lock_guard<std::mutex> lock(g_ImeMutex);
    g_ImeEvents.push_back(std::move(ev));
}

inline void JNICALL NativeOnHitagiImeHeight(::JNIEnv*, ::jclass, ::jint height_px) {
    g_ImeHeightPx.store(height_px > 0 ? static_cast<std::uint32_t>(height_px) : 0u, std::memory_order_release);
}
}  // namespace ime_detail

inline void InitAndroidIme(ANativeActivity* activity) noexcept {
    if (!activity || !activity->vm || !activity->clazz) return;
    ::JNIEnv*  env      = nullptr;
    bool       attached = false;
    const auto gres     = activity->vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (gres == JNI_EDETACHED) {
        if (activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
        attached = true;
    } else if (gres != JNI_OK || !env) {
        return;
    }
    if (::jclass cls = env->GetObjectClass(activity->clazz)) {
        static const ::JNINativeMethod kMethods[] = {
            {"nativeOnHitagiImeEvent", "(I[BII)V", reinterpret_cast<void*>(&ime_detail::NativeOnHitagiImeEvent)},
            {"nativeOnHitagiImeHeight", "(I)V", reinterpret_cast<void*>(&ime_detail::NativeOnHitagiImeHeight)},
        };
        env->RegisterNatives(cls, kMethods, 2);
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
    }
    if (attached) activity->vm->DetachCurrentThread();
}

inline void SetAndroidImeActive(ANativeActivity* activity, bool active) noexcept {
    if (!activity || !activity->vm || !activity->clazz) return;
    ::JNIEnv*  env      = nullptr;
    bool       attached = false;
    const auto gres     = activity->vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (gres == JNI_EDETACHED) {
        if (activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
        attached = true;
    } else if (gres != JNI_OK || !env) {
        return;
    }
    if (env->PushLocalFrame(8) == 0) {
        ::jclass    cls = env->GetObjectClass(activity->clazz);
        ::jmethodID mid = cls ? env->GetMethodID(cls, "setHitagiImeActive", "(Z)V") : nullptr;
        if (mid) {
            env->CallVoidMethod(activity->clazz, mid, static_cast<::jboolean>(active ? JNI_TRUE : JNI_FALSE));
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
    if (attached) activity->vm->DetachCurrentThread();
}

inline void SyncAndroidImeState(ANativeActivity* activity, std::string_view utf8,
                                std::int32_t sel_start_utf16, std::int32_t sel_end_utf16,
                                std::int32_t comp_start_utf16, std::int32_t comp_end_utf16) noexcept {
    if (!activity || !activity->vm || !activity->clazz) return;
    ::JNIEnv*  env      = nullptr;
    bool       attached = false;
    const auto gres     = activity->vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (gres == JNI_EDETACHED) {
        if (activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
        attached = true;
    } else if (gres != JNI_OK || !env) {
        return;
    }
    if (env->PushLocalFrame(8) == 0) {
        ::jclass    cls = env->GetObjectClass(activity->clazz);
        ::jmethodID mid = cls ? env->GetMethodID(cls, "syncHitagiImeState", "([BIIII)V") : nullptr;
        if (mid) {
            ::jbyteArray arr = env->NewByteArray(static_cast<::jsize>(utf8.size()));
            if (arr && !utf8.empty()) {
                env->SetByteArrayRegion(arr, 0, static_cast<::jsize>(utf8.size()),
                                        reinterpret_cast<const ::jbyte*>(utf8.data()));
            }
            env->CallVoidMethod(activity->clazz, mid, arr,
                                static_cast<::jint>(sel_start_utf16), static_cast<::jint>(sel_end_utf16),
                                static_cast<::jint>(comp_start_utf16), static_cast<::jint>(comp_end_utf16));
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
    if (attached) activity->vm->DetachCurrentThread();
}

inline auto DrainAndroidImeEvents() -> std::vector<AndroidImeEvent> {
    std::lock_guard<std::mutex>  lock(ime_detail::g_ImeMutex);
    std::vector<AndroidImeEvent> out;
    out.swap(ime_detail::g_ImeEvents);
    return out;
}

inline auto GetAndroidImeHeightPx() noexcept -> std::uint32_t {
    return ime_detail::g_ImeHeightPx.load(std::memory_order_acquire);
}

}  // namespace hitagi::interop::android
#endif
