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

inline constexpr int kInputEventTypeKey        = AINPUT_EVENT_TYPE_KEY;
inline constexpr int kInputEventTypeMotion     = AINPUT_EVENT_TYPE_MOTION;
inline constexpr int kMotionActionMask         = AMOTION_EVENT_ACTION_MASK;
inline constexpr int kMotionActionPointerShift = AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
inline constexpr int kMotionActionPointerMask  = AMOTION_EVENT_ACTION_POINTER_INDEX_MASK;
inline constexpr int kMotionActionDown         = AMOTION_EVENT_ACTION_DOWN;
inline constexpr int kMotionActionUp           = AMOTION_EVENT_ACTION_UP;
inline constexpr int kMotionActionMove         = AMOTION_EVENT_ACTION_MOVE;
inline constexpr int kMotionActionCancel       = AMOTION_EVENT_ACTION_CANCEL;
inline constexpr int kMotionActionPointerDown  = AMOTION_EVENT_ACTION_POINTER_DOWN;
inline constexpr int kMotionActionPointerUp    = AMOTION_EVENT_ACTION_POINTER_UP;
inline constexpr int kKeyActionDown            = AKEY_EVENT_ACTION_DOWN;
inline constexpr int kKeyCodeBack              = AKEYCODE_BACK;
inline constexpr int kKeyCodeDpadLeft          = AKEYCODE_DPAD_LEFT;
inline constexpr int kKeyCodeDpadRight         = AKEYCODE_DPAD_RIGHT;
inline constexpr int kKeyCodeDel               = AKEYCODE_DEL;
inline constexpr int kKeyCodeForwardDel        = AKEYCODE_FORWARD_DEL;
inline constexpr int kKeyCodeMoveHome          = AKEYCODE_MOVE_HOME;
inline constexpr int kKeyCodeMoveEnd           = AKEYCODE_MOVE_END;
inline constexpr int kKeyCodeEnter             = AKEYCODE_ENTER;
inline constexpr int kKeyCodeNumpadEnter       = AKEYCODE_NUMPAD_ENTER;
inline constexpr int kKeyCodeEscape            = AKEYCODE_ESCAPE;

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

inline constexpr auto kAAudioOk               = AAUDIO_OK;
inline constexpr auto kAAudioDirectionOutput  = AAUDIO_DIRECTION_OUTPUT;
inline constexpr auto kAAudioFormatFloat      = AAUDIO_FORMAT_PCM_FLOAT;
inline constexpr auto kAAudioSharingShared    = AAUDIO_SHARING_MODE_SHARED;
inline constexpr auto kAAudioPerfNone         = AAUDIO_PERFORMANCE_MODE_NONE;
inline constexpr auto kAAudioPerfLowLatency   = AAUDIO_PERFORMANCE_MODE_LOW_LATENCY;
inline constexpr auto kAAudioUsageMedia       = AAUDIO_USAGE_MEDIA;
inline constexpr auto kAAudioCallbackContinue = AAUDIO_CALLBACK_RESULT_CONTINUE;
inline constexpr auto kAAudioCallbackStop     = AAUDIO_CALLBACK_RESULT_STOP;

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
    Kind          kind = Kind::Commit;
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

void InitAndroidIme(ANativeActivity* activity) noexcept;
void SetAndroidImeActive(ANativeActivity* activity, bool active) noexcept;
void SyncAndroidImeState(ANativeActivity* activity, std::string_view utf8,
                         std::int32_t sel_start_utf16, std::int32_t sel_end_utf16,
                         std::int32_t comp_start_utf16, std::int32_t comp_end_utf16) noexcept;
auto DrainAndroidImeEvents() -> std::vector<AndroidImeEvent>;
auto GetAndroidImeHeightPx() noexcept -> std::uint32_t;

auto GetAndroidNativeLibraryDir(ANativeActivity* activity) noexcept -> std::string;
void SetAndroidNativeLibraryDir(std::string_view dir);
auto GetCachedAndroidNativeLibraryDir() -> std::string;
void SetCurrentThreadBackgroundPriority() noexcept;

}  // namespace hitagi::interop::android
#endif
