module;

#ifdef __ANDROID__
#include <android/native_activity.h>
#include <jni.h>
#include <sys/resource.h>
#endif

module interop.android;

import std;

#ifdef __ANDROID__
namespace hitagi::interop::android {

namespace jni_detail {

class ScopedJniEnv final {
public:
    explicit ScopedJniEnv(ANativeActivity* activity) noexcept
        : m_Vm((activity && activity->vm && activity->clazz) ? activity->vm : nullptr) {
        if (!m_Vm) return;
        const auto res = m_Vm->GetEnv(reinterpret_cast<void**>(&m_Env), JNI_VERSION_1_6);
        if (res == JNI_EDETACHED) {
            if (m_Vm->AttachCurrentThread(&m_Env, nullptr) == JNI_OK && m_Env) {
                m_Attached = true;
            } else {
                m_Env = nullptr;
            }
        } else if (res != JNI_OK) {
            m_Env = nullptr;
        }
    }

    ~ScopedJniEnv() noexcept {
        if (m_Attached && m_Vm) {
            m_Vm->DetachCurrentThread();
        }
    }

    ScopedJniEnv(const ScopedJniEnv&)            = delete;
    ScopedJniEnv& operator=(const ScopedJniEnv&) = delete;

    [[nodiscard]] auto Get() const noexcept -> ::JNIEnv* { return m_Env; }
    explicit operator bool() const noexcept { return m_Env != nullptr; }

private:
    ::JavaVM* m_Vm       = nullptr;
    ::JNIEnv* m_Env      = nullptr;
    bool      m_Attached = false;
};

std::mutex                   g_ImeMutex;
std::vector<AndroidImeEvent> g_ImeEvents;
std::atomic<std::uint32_t>   g_ImeHeightPx{0};

std::mutex  g_NativeLibDirMutex;
std::string g_NativeLibDir;

void JNICALL NativeOnHitagiImeEvent(::JNIEnv* env, ::jclass, ::jint kind, ::jbyteArray utf8_bytes,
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
    std::scoped_lock lock(g_ImeMutex);
    g_ImeEvents.push_back(std::move(ev));
}

void JNICALL NativeOnHitagiImeHeight(::JNIEnv*, ::jclass, ::jint height_px) {
    g_ImeHeightPx.store(height_px > 0 ? static_cast<std::uint32_t>(height_px) : 0u, std::memory_order_release);
}

}  // namespace jni_detail

void InitAndroidIme(ANativeActivity* activity) noexcept {
    jni_detail::ScopedJniEnv jni(activity);
    if (!jni) return;
    ::JNIEnv* env = jni.Get();
    if (env->PushLocalFrame(8) == 0) {
        if (::jclass cls = env->GetObjectClass(activity->clazz)) {
            static const ::JNINativeMethod kMethods[] = {
                {"nativeOnHitagiImeEvent", "(I[BII)V", reinterpret_cast<void*>(&jni_detail::NativeOnHitagiImeEvent)},
                {"nativeOnHitagiImeHeight", "(I)V", reinterpret_cast<void*>(&jni_detail::NativeOnHitagiImeHeight)},
            };
            env->RegisterNatives(cls, kMethods, 2);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
}

void SetAndroidImeActive(ANativeActivity* activity, bool active) noexcept {
    jni_detail::ScopedJniEnv jni(activity);
    if (!jni) return;
    ::JNIEnv* env = jni.Get();
    if (env->PushLocalFrame(8) == 0) {
        ::jclass    cls = env->GetObjectClass(activity->clazz);
        ::jmethodID mid = cls ? env->GetMethodID(cls, "setHitagiImeActive", "(Z)V") : nullptr;
        if (mid) {
            env->CallVoidMethod(activity->clazz, mid, static_cast<::jboolean>(active ? JNI_TRUE : JNI_FALSE));
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
}

void SyncAndroidImeState(ANativeActivity* activity, std::string_view utf8,
                         std::int32_t sel_start_utf16, std::int32_t sel_end_utf16,
                         std::int32_t comp_start_utf16, std::int32_t comp_end_utf16) noexcept {
    jni_detail::ScopedJniEnv jni(activity);
    if (!jni) return;
    ::JNIEnv* env = jni.Get();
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
}

auto DrainAndroidImeEvents() -> std::vector<AndroidImeEvent> {
    std::lock_guard<std::mutex>  lock(jni_detail::g_ImeMutex);
    std::vector<AndroidImeEvent> out;
    out.swap(jni_detail::g_ImeEvents);
    return out;
}

auto GetAndroidImeHeightPx() noexcept -> std::uint32_t {
    return jni_detail::g_ImeHeightPx.load(std::memory_order_acquire);
}

auto GetAndroidNativeLibraryDir(ANativeActivity* activity) noexcept -> std::string {
    jni_detail::ScopedJniEnv jni(activity);
    if (!jni) return {};
    ::JNIEnv*   env = jni.Get();
    std::string result;
    if (env->PushLocalFrame(16) == 0) {
        ::jclass    act_cls  = env->GetObjectClass(activity->clazz);
        ::jmethodID get_ai   = act_cls ? env->GetMethodID(act_cls, "getApplicationInfo", "()Landroid/content/pm/ApplicationInfo;") : nullptr;
        ::jobject   app_info = get_ai ? env->CallObjectMethod(activity->clazz, get_ai) : nullptr;
        if (app_info) {
            ::jclass   ai_cls  = env->GetObjectClass(app_info);
            ::jfieldID dir_fid = ai_cls ? env->GetFieldID(ai_cls, "nativeLibraryDir", "Ljava/lang/String;") : nullptr;
            if (dir_fid) {
                if (auto jdir = static_cast<::jstring>(env->GetObjectField(app_info, dir_fid))) {
                    if (const char* utf = env->GetStringUTFChars(jdir, nullptr)) {
                        result = utf;
                        env->ReleaseStringUTFChars(jdir, utf);
                    }
                }
            }
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
    return result;
}

void SetAndroidNativeLibraryDir(std::string_view dir) {
    std::lock_guard<std::mutex> lock(jni_detail::g_NativeLibDirMutex);
    jni_detail::g_NativeLibDir.assign(dir);
}

auto GetCachedAndroidNativeLibraryDir() -> std::string {
    std::lock_guard<std::mutex> lock(jni_detail::g_NativeLibDirMutex);
    return jni_detail::g_NativeLibDir;
}

void SetCurrentThreadBackgroundPriority() noexcept {
    ::setpriority(PRIO_PROCESS, 0, 10);
}

}  // namespace hitagi::interop::android
#endif
