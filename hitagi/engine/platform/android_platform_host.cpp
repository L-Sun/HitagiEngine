module platform:android;

import std;
import interop.android;
import interop.spdlog;
import utils;
import math;
import core;
import hid;
import :host;

namespace hitagi::platform {

namespace ad = hitagi::interop::android;

namespace android_detail {

void ExtractAssetDir(ad::AAssetManager* mgr, const std::string& rel_dir, const std::filesystem::path& dst_root) {
    if (!mgr) return;
    ad::AAssetDir* dir = ad::AAssetManager_openDir(mgr, rel_dir.c_str());
    if (!dir) return;
    while (const char* name = ad::AAssetDir_getNextFileName(dir)) {
        const std::string           rel_path = rel_dir.empty() ? std::string(name) : (rel_dir + "/" + name);
        const std::filesystem::path dst_path = dst_root / rel_path;
        std::error_code             ec;
        std::filesystem::create_directories(dst_path.parent_path(), ec);
        if (ad::AAsset* asset = ad::AAssetManager_open(mgr, rel_path.c_str(), ad::kAssetModeStreaming)) {
            const auto len = ad::AAsset_getLength64(asset);
            if (len >= 0 && (!std::filesystem::exists(dst_path, ec) || static_cast<std::int64_t>(std::filesystem::file_size(dst_path, ec)) != len)) {
                std::ofstream out(dst_path, std::ios::binary | std::ios::trunc);
                std::array<char, 65536> buf{};
                while (true) {
                    const int n = ad::AAsset_read(asset, buf.data(), buf.size());
                    if (n <= 0) break;
                    out.write(buf.data(), n);
                }
            }
            ad::AAsset_close(asset);
        }
    }
    ad::AAssetDir_close(dir);
}

void SyncApkAssetsToInternalStorage(ad::android_app* app) {
    if (!app || !app->activity || !app->activity->assetManager || !app->activity->internalDataPath) return;
    const std::filesystem::path root(app->activity->internalDataPath);
    std::error_code             ec;
    std::filesystem::create_directories(root, ec);

    // Check content-hashed asset_stamp.txt so APK upgrades always overwrite updated files
    // even when their byte size is unchanged (e.g. fixed-size .hrig rigs, shaders, server.txt).
    auto*       mgr = app->activity->assetManager;
    std::string apk_stamp;
    if (ad::AAsset* sf = ad::AAssetManager_open(mgr, "asset_stamp.txt", ad::kAssetModeBuffer)) {
        const auto slen = ad::AAsset_getLength64(sf);
        if (slen > 0) {
            apk_stamp.resize(static_cast<std::size_t>(slen));
            ad::AAsset_read(sf, apk_stamp.data(), apk_stamp.size());
        }
        ad::AAsset_close(sf);
    }
    const auto stamp_path = root / "asset_stamp.txt";
    bool       stamp_match = false;
    if (!apk_stamp.empty() && std::filesystem::is_regular_file(stamp_path, ec)) {
        std::ifstream existing(stamp_path, std::ios::binary);
        std::string   disk_stamp((std::istreambuf_iterator<char>(existing)), std::istreambuf_iterator<char>());
        stamp_match = (disk_stamp == apk_stamp);
    }

    // Extract standard Hitagi asset directories listed in manifest.txt (or known subdirectories).
    if (ad::AAsset* manifest = ad::AAssetManager_open(mgr, "asset_manifest.txt", ad::kAssetModeBuffer)) {
        const auto len = ad::AAsset_getLength64(manifest);
        std::string txt(static_cast<std::size_t>(std::max<std::int64_t>(0, len)), '\0');
        if (len > 0) ad::AAsset_read(manifest, txt.data(), txt.size());
        ad::AAsset_close(manifest);

        const bool force_overwrite = !stamp_match;
        if (force_overwrite) std::filesystem::remove(stamp_path, ec);

        std::istringstream iss(txt);
        std::string        line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            const std::filesystem::path dst_path = root / line;
            std::filesystem::create_directories(dst_path.parent_path(), ec);
            if (ad::AAsset* asset = ad::AAssetManager_open(mgr, line.c_str(), ad::kAssetModeStreaming)) {
                const auto flen = ad::AAsset_getLength64(asset);
                if (flen >= 0 && (force_overwrite || !std::filesystem::exists(dst_path, ec) || static_cast<std::int64_t>(std::filesystem::file_size(dst_path, ec)) != flen)) {
                    std::ofstream out(dst_path, std::ios::binary | std::ios::trunc);
                    std::array<char, 65536> buf{};
                    while (true) {
                        const int n = ad::AAsset_read(asset, buf.data(), buf.size());
                        if (n <= 0) break;
                        out.write(buf.data(), n);
                    }
                }
                ad::AAsset_close(asset);
            }
        }
        if (!apk_stamp.empty() && force_overwrite) {
            std::ofstream out(stamp_path, std::ios::binary | std::ios::trunc);
            out.write(apk_stamp.data(), static_cast<std::streamsize>(apk_stamp.size()));
        }
    } else {
        for (const char* sub : {"assets/fonts", "assets/shaders/precompiled", "assets/miku", "assets/miku/textures"})
            ExtractAssetDir(mgr, sub, root);
    }
    std::filesystem::current_path(root, ec);
}

auto Utf8ToUtf16(std::string_view utf8) -> std::u16string {
    std::u16string out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char c0 = static_cast<unsigned char>(utf8[i]);
        std::uint32_t       cp = 0xFFFDu;
        if (c0 < 0x80) {
            cp = c0;
            ++i;
        } else if ((c0 & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
            cp = ((c0 & 0x1Fu) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu);
            i += 2;
        } else if ((c0 & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
            cp = ((c0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu);
            i += 3;
        } else if ((c0 & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
            cp = ((c0 & 0x07u) << 18) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(utf8[i + 3]) & 0x3Fu);
            i += 4;
        } else {
            ++i;
        }
        if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char16_t>(cp));
        } else if (cp <= 0x10FFFFu) {
            cp -= 0x10000u;
            out.push_back(static_cast<char16_t>(0xD800u | (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00u | (cp & 0x3FFu)));
        }
    }
    return out;
}

auto Utf8ByteOffsetToUtf16(std::string_view utf8, std::size_t byte_offset) -> std::int32_t {
    const std::size_t limit = std::min(byte_offset, utf8.size());
    std::int32_t      units = 0;
    std::size_t       i     = 0;
    while (i < limit) {
        const unsigned char c0 = static_cast<unsigned char>(utf8[i]);
        if (c0 < 0x80) {
            ++i;
            units += 1;
        } else if ((c0 & 0xE0) == 0xC0) {
            i += 2;
            units += 1;
        } else if ((c0 & 0xF0) == 0xE0) {
            i += 3;
            units += 1;
        } else if ((c0 & 0xF8) == 0xF0) {
            i += 4;
            units += 2;
        } else {
            ++i;
            units += 1;
        }
    }
    return units;
}

}  // namespace android_detail

class AndroidPlatformHost final : public PlatformHost {
public:
    explicit AndroidPlatformHost(PlatformConfig config);
    ~AndroidPlatformHost() final;

    void PollEvents() final;

    void SetInputScreenPosition(const math::vec2u&) final {}
    void SetTextInputSession(std::uint64_t session) final {
        const auto prev = m_Input->GetTextInputSession();
        PlatformHost::SetTextInputSession(session);
        m_HasImeSyncSnapshot = false;
        if ((prev != 0) != (session != 0) || session != 0) {
            ad::SetAndroidImeActive(m_App ? m_App->activity : nullptr, session != 0);
        }
    }
    void SyncTextInputState(std::string_view text, std::size_t cursor_utf8, std::size_t anchor_utf8,
                            bool composing, std::size_t composing_start_utf8, std::size_t composing_end_utf8) final {
        if (!m_App || !m_App->activity || m_Input->GetTextInputSession() == 0) return;
        const auto sel_start  = android_detail::Utf8ByteOffsetToUtf16(text, anchor_utf8);
        const auto sel_end    = android_detail::Utf8ByteOffsetToUtf16(text, cursor_utf8);
        const auto comp_start = composing ? android_detail::Utf8ByteOffsetToUtf16(text, composing_start_utf8) : -1;
        const auto comp_end   = composing ? android_detail::Utf8ByteOffsetToUtf16(text, composing_end_utf8) : -1;
        if (m_HasImeSyncSnapshot && m_LastImeText == text && m_LastImeSelStart == sel_start &&
            m_LastImeSelEnd == sel_end && m_LastImeCompStart == comp_start && m_LastImeCompEnd == comp_end) {
            return;
        }
        m_HasImeSyncSnapshot = true;
        m_LastImeText.assign(text);
        m_LastImeSelStart  = sel_start;
        m_LastImeSelEnd    = sel_end;
        m_LastImeCompStart = comp_start;
        m_LastImeCompEnd   = comp_end;
        ad::SyncAndroidImeState(m_App->activity, text, sel_start, sel_end, comp_start, comp_end);
    }
    auto GetSoftKeyboardHeightPx() const noexcept -> std::uint32_t final {
        return ad::GetAndroidImeHeightPx();
    }
    void SetWindowTitle(std::string_view) final {}
    void SetCursor(Cursor) final {}
    void SetMousePosition(const math::vec2u&) final {}
    void SetRelativeMouseMode(bool) final {}
    bool IsRelativeMouseMode() const final { return false; }
    bool HasInputFocus() const final { return m_Focused && m_Window != nullptr; }
    void ResizeWindow(std::uint32_t, std::uint32_t) final {}

    auto GetWindow() const -> utils::Window final {
        return {.type = utils::Window::Type::Android, .ptr = m_Window};
    }
    auto GetDpiRatio() const -> float final { return m_DpiRatio; }
    auto GetMemoryUsage() const -> std::size_t final { return 0; }
    auto GetWindowRect() const -> Rect final {
        return {.left = 0, .top = 0, .right = m_Width, .bottom = m_Height};
    }
    bool WindowSizeChanged() const final { return m_SizeChanged; }
    bool WindowsMinimized() const final { return m_Window == nullptr || !m_Resumed || m_Width == 0 || m_Height == 0; }
    bool WindowMaximized() const final { return true; }
    bool IsQuit() const final { return m_Quit; }
    void Quit() final {
        m_Quit = true;
        if (m_App && m_App->activity) ad::ANativeActivity_finish(m_App->activity);
    }

private:
    static void         HandleAppCmd(ad::android_app* app, std::int32_t cmd);
    static std::int32_t HandleInputEvent(ad::android_app* app, ad::AInputEvent* event);
    void                OnAppCmd(std::int32_t cmd);
    auto                OnInputEvent(ad::AInputEvent* event) -> std::int32_t;
    void                RefreshWindowMetrics();

    ad::android_app*   m_App         = nullptr;
    ad::ANativeWindow* m_Window      = nullptr;
    std::uint32_t      m_Width       = 0;
    std::uint32_t      m_Height      = 0;
    float              m_DpiRatio    = 1.0f;
    bool               m_SizeChanged = false;
    bool               m_Focused     = true;
    bool               m_Resumed     = true;
    bool               m_Quit            = false;
    bool               m_Pinching        = false;
    float              m_LastPinch       = 0.0f;
    int                m_ActivePointerId = -1;
    ad::APerformanceHintSession*            m_PerfHintSession    = nullptr;
    std::chrono::steady_clock::time_point   m_LastPollTime{};
    bool                                    m_HasImeSyncSnapshot = false;
    std::string                             m_LastImeText;
    std::int32_t                            m_LastImeSelStart    = -1;
    std::int32_t                            m_LastImeSelEnd      = -1;
    std::int32_t                            m_LastImeCompStart   = -1;
    std::int32_t                            m_LastImeCompEnd     = -1;
};

AndroidPlatformHost::AndroidPlatformHost(PlatformConfig config)
    : PlatformHost(std::move(config)),
      m_App(static_cast<ad::android_app*>(PlatformHost::GetAndroidApp())) {
    if (!m_App) throw std::runtime_error("AndroidPlatformHost requires PlatformHost::SetAndroidApp(app) before Create");

    android_detail::SyncApkAssetsToInternalStorage(m_App);
    if (m_App->activity) ad::InitAndroidIme(m_App->activity);

    m_App->userData     = this;
    m_App->onAppCmd     = &AndroidPlatformHost::HandleAppCmd;
    m_App->onInputEvent = &AndroidPlatformHost::HandleInputEvent;

    if (m_App->config) {
        const int density = ad::AConfiguration_getDensity(m_App->config);
        if (density > 0 && density != ad::kDensityNone && density != ad::kDensityAny) {
            // Android baseline 1.0x density (mdpi) is 160 dpi; ACONFIGURATION_DENSITY_DEFAULT is 0.
            m_DpiRatio = std::clamp(static_cast<float>(density) / 160.0f, 1.0f, 4.0f);
        }
    }

    // Pump initial NativeActivity events until ANativeWindow is created (or app exits).
    while (!m_Window && !m_Quit) {
        int                      events = 0;
        ad::android_poll_source* source = nullptr;
        const int                ident  = ad::ALooper_pollOnce(16, nullptr, &events, reinterpret_cast<void**>(&source));
        if (ident >= 0 && source) source->process(m_App, source);
        if (m_App->destroyRequested) m_Quit = true;
    }
    RefreshWindowMetrics();

    if (auto* mgr = ad::APerformanceHint_getManager()) {
        std::int32_t tid = ad::current_tid();
        // Target 60 FPS frame budget (16.67 ms) so Android EAS/PowerHAL holds steady clocks without dropping frames.
        m_PerfHintSession = ad::APerformanceHint_createSession(mgr, &tid, 1, 16'666'666);
        m_LastPollTime    = std::chrono::steady_clock::now();
    }
}

AndroidPlatformHost::~AndroidPlatformHost() {
    if (m_PerfHintSession) {
        ad::APerformanceHint_closeSession(m_PerfHintSession);
        m_PerfHintSession = nullptr;
    }
    if (m_App && m_App->userData == this) {
        m_App->userData     = nullptr;
        m_App->onAppCmd     = nullptr;
        m_App->onInputEvent = nullptr;
    }
}

void AndroidPlatformHost::HandleAppCmd(ad::android_app* app, std::int32_t cmd) {
    if (app && app->userData) static_cast<AndroidPlatformHost*>(app->userData)->OnAppCmd(cmd);
}

auto AndroidPlatformHost::HandleInputEvent(ad::android_app* app, ad::AInputEvent* event) -> std::int32_t {
    if (app && app->userData) return static_cast<AndroidPlatformHost*>(app->userData)->OnInputEvent(event);
    return 0;
}

void AndroidPlatformHost::RefreshWindowMetrics() {
    if (!m_Window) {
        m_Width  = 0;
        m_Height = 0;
        return;
    }
    const auto w = static_cast<std::uint32_t>(std::max(0, ad::ANativeWindow_getWidth(m_Window)));
    const auto h = static_cast<std::uint32_t>(std::max(0, ad::ANativeWindow_getHeight(m_Window)));
    if (w != m_Width || h != m_Height) {
        m_Width       = w;
        m_Height      = h;
        m_SizeChanged = true;
    }
}

void AndroidPlatformHost::OnAppCmd(std::int32_t cmd) {
    switch (cmd) {
        case ad::kAppCmdInitWindow:
            m_Window      = m_App->window;
            m_SizeChanged = true;
            RefreshWindowMetrics();
            break;
        case ad::kAppCmdTermWindow:
            m_Window      = nullptr;
            m_SizeChanged = true;
            break;
        case ad::kAppCmdWindowResized:
        case ad::kAppCmdConfigChanged:
        case ad::kAppCmdContentRectChanged:
            RefreshWindowMetrics();
            break;
        case ad::kAppCmdGainedFocus:
            m_Focused = true;
            break;
        case ad::kAppCmdLostFocus:
            m_Focused         = false;
            m_Pinching        = false;
            m_ActivePointerId = -1;
            if (m_Input->GetTextInputSession() != 0) {
                m_Input->PushTextInput({.kind = hid::TextInputEvent::Kind::Blur});
                SetTextInputSession(0);
            }
            m_Input->ResetInputState();
            break;
        case ad::kAppCmdResume:
        case ad::kAppCmdStart:
            m_Resumed = true;
            break;
        case ad::kAppCmdPause:
        case ad::kAppCmdStop:
            m_Resumed         = false;
            m_Pinching        = false;
            m_ActivePointerId = -1;
            if (m_Input->GetTextInputSession() != 0) {
                m_Input->PushTextInput({.kind = hid::TextInputEvent::Kind::Blur});
                SetTextInputSession(0);
            }
            break;
        case ad::kAppCmdDestroy:
            m_Window = nullptr;
            m_Quit   = true;
            break;
        default:
            break;
    }
}

auto AndroidPlatformHost::OnInputEvent(ad::AInputEvent* event) -> std::int32_t {
    if (!event) return 0;
    const int type = ad::AInputEvent_getType(event);
    if (type == ad::kInputEventTypeKey) {
        const int key_code = ad::AKeyEvent_getKeyCode(event);
        const int action   = ad::AKeyEvent_getAction(event);
        if (key_code == ad::kKeyCodeBack && action == ad::kKeyActionDown) {
            if (m_Input->GetTextInputSession() != 0 || ad::GetAndroidImeHeightPx() > 0) {
                m_Input->PushTextInput({.kind = hid::TextInputEvent::Kind::Blur});
                SetTextInputSession(0);
                return 1;
            }
            Quit();
            return 1;
        }
        if (action == ad::kKeyActionDown && m_Input->GetTextInputSession() != 0) {
            hid::VirtualKeyCode vk = hid::VirtualKeyCode::NONE;
            switch (key_code) {
                case ad::kKeyCodeDpadLeft:    vk = hid::VirtualKeyCode::KEY_LEFT; break;
                case ad::kKeyCodeDpadRight:   vk = hid::VirtualKeyCode::KEY_RIGHT; break;
                case ad::kKeyCodeMoveHome:    vk = hid::VirtualKeyCode::KEY_HOME; break;
                case ad::kKeyCodeMoveEnd:     vk = hid::VirtualKeyCode::KEY_END; break;
                case ad::kKeyCodeDel:         vk = hid::VirtualKeyCode::KEY_BACKSPACE; break;
                case ad::kKeyCodeForwardDel:  vk = hid::VirtualKeyCode::KEY_DELETE; break;
                case ad::kKeyCodeEnter:
                case ad::kKeyCodeNumpadEnter: vk = hid::VirtualKeyCode::KEY_ENTER; break;
                case ad::kKeyCodeEscape:      vk = hid::VirtualKeyCode::KEY_ESCAPE; break;
                default: break;
            }
            if (vk != hid::VirtualKeyCode::NONE) {
                m_Input->PushTextInput({.kind = hid::TextInputEvent::Kind::Key, .key = static_cast<std::uint32_t>(vk)});
                return 1;
            }
        }
        return 0;
    }
    if (type != ad::kInputEventTypeMotion) return 0;

    const int         action = ad::AMotionEvent_getAction(event) & ad::kMotionActionMask;
    const std::size_t count  = ad::AMotionEvent_getPointerCount(event);
    if (count >= 2) {
        if (action == ad::kMotionActionPointerUp) {
            m_Pinching        = false;
            m_ActivePointerId = -1;
            m_Input->UpdateKeyState(hid::VirtualKeyCode::MOUSE_L_BUTTON, false);
            return 1;
        }
        const float x0   = ad::AMotionEvent_getX(event, 0);
        const float y0   = ad::AMotionEvent_getY(event, 0);
        const float x1   = ad::AMotionEvent_getX(event, 1);
        const float y1   = ad::AMotionEvent_getY(event, 1);
        const float mx   = 0.5f * (x0 + x1);
        const float my   = 0.5f * (y0 + y1);
        const float dx   = x0 - x1;
        const float dy   = y0 - y1;
        const float dist = std::sqrt(dx * dx + dy * dy);
        m_Input->UpdatePointerState(mx, my);
        if (action == ad::kMotionActionPointerDown || !m_Pinching) {
            m_Pinching        = true;
            m_ActivePointerId = -1;
            m_LastPinch       = dist;
            m_Input->UpdateKeyState(hid::VirtualKeyCode::MOUSE_L_BUTTON, false);
        } else if (action == ad::kMotionActionMove) {
            const float delta = (dist - m_LastPinch) / std::max(1.0f, 64.0f * m_DpiRatio);
            m_LastPinch       = dist;
            if (std::abs(delta) > 1e-4f) m_Input->UpdateWheelState(delta, 0.0f);
        } else if (action == ad::kMotionActionUp || action == ad::kMotionActionCancel) {
            m_Pinching        = false;
            m_ActivePointerId = -1;
            m_Input->UpdateKeyState(hid::VirtualKeyCode::MOUSE_L_BUTTON, false);
        }
        return 1;
    }

    m_Pinching = false;
    if (count == 1) {
        const int   pointer_id = ad::AMotionEvent_getPointerId(event, 0);
        const float x          = ad::AMotionEvent_getX(event, 0);
        const float y          = ad::AMotionEvent_getY(event, 0);
        if (action == ad::kMotionActionDown) {
            m_ActivePointerId = pointer_id;
            m_Input->UpdatePointerState(x, y);
            m_Input->UpdateKeyState(hid::VirtualKeyCode::MOUSE_L_BUTTON, true);
        } else if (action == ad::kMotionActionMove) {
            if (m_ActivePointerId == pointer_id) {
                m_Input->UpdatePointerState(x, y);
            }
        } else if (action == ad::kMotionActionUp || action == ad::kMotionActionCancel) {
            if (m_ActivePointerId == pointer_id) {
                m_Input->UpdatePointerState(x, y);
            }
            m_ActivePointerId = -1;
            m_Input->UpdateKeyState(hid::VirtualKeyCode::MOUSE_L_BUTTON, false);
        }
        return 1;
    }
    return 0;
}

void AndroidPlatformHost::PollEvents() {
    if (m_PerfHintSession && !WindowsMinimized()) {
        const auto now     = std::chrono::steady_clock::now();
        const auto work_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - m_LastPollTime).count();
        if (work_ns > 0 && work_ns < 200'000'000) {
            ad::APerformanceHint_reportActualWorkDuration(m_PerfHintSession, work_ns);
        }
        m_LastPollTime = now;
    }
    m_SizeChanged = false;
    // Block politely when backgrounded/no window to save battery until resumed or destroyed.
    const int timeout_ms = WindowsMinimized() ? 50 : 0;
    int       events     = 0;
    ad::android_poll_source* source = nullptr;
    while (true) {
        const int ident = ad::ALooper_pollOnce(source == nullptr ? timeout_ms : 0, nullptr, &events, reinterpret_cast<void**>(&source));
        if (ident < 0) break;
        if (source) source->process(m_App, source);
        if (m_App->destroyRequested) {
            m_Quit = true;
            break;
        }
    }
    // Drain Android soft-keyboard / IME events pushed from the Activity UI thread.
    for (const auto& ev : ad::DrainAndroidImeEvents()) {
        hid::TextInputEvent te;
        switch (ev.kind) {
            case ad::AndroidImeEvent::Kind::Start:
                te.kind = hid::TextInputEvent::Kind::Start;
                m_Input->PushTextInput(std::move(te));
                break;
            case ad::AndroidImeEvent::Kind::Update:
                te.kind  = hid::TextInputEvent::Kind::Update;
                te.text  = android_detail::Utf8ToUtf16(ev.utf8);
                te.caret = std::min<std::uint32_t>(ev.caret, static_cast<std::uint32_t>(te.text.size()));
                m_Input->PushTextInput(std::move(te));
                break;
            case ad::AndroidImeEvent::Kind::Commit:
                te.kind = hid::TextInputEvent::Kind::Commit;
                te.text = android_detail::Utf8ToUtf16(ev.utf8);
                m_Input->PushTextInput(std::move(te));
                break;
            case ad::AndroidImeEvent::Kind::End:
                te.kind = hid::TextInputEvent::Kind::End;
                m_Input->PushTextInput(std::move(te));
                break;
            case ad::AndroidImeEvent::Kind::Key: {
                hid::VirtualKeyCode vk = hid::VirtualKeyCode::NONE;
                switch (ev.key_code) {
                    case ad::kImeKeyBackspace: vk = hid::VirtualKeyCode::KEY_BACKSPACE; break;
                    case ad::kImeKeyDelete:    vk = hid::VirtualKeyCode::KEY_DELETE; break;
                    case ad::kImeKeyEnter:     vk = hid::VirtualKeyCode::KEY_ENTER; break;
                    case ad::kImeKeyLeft:      vk = hid::VirtualKeyCode::KEY_LEFT; break;
                    case ad::kImeKeyRight:     vk = hid::VirtualKeyCode::KEY_RIGHT; break;
                    case ad::kImeKeyEscape:    vk = hid::VirtualKeyCode::KEY_ESCAPE; break;
                    case ad::kImeKeyHome:      vk = hid::VirtualKeyCode::KEY_HOME; break;
                    case ad::kImeKeyEnd:       vk = hid::VirtualKeyCode::KEY_END; break;
                    default: break;
                }
                if (vk != hid::VirtualKeyCode::NONE) {
                    te.kind = hid::TextInputEvent::Kind::Key;
                    te.key  = static_cast<std::uint32_t>(vk);
                    m_Input->PushTextInput(std::move(te));
                }
                break;
            }
            case ad::AndroidImeEvent::Kind::Blur:
                te.kind = hid::TextInputEvent::Kind::Blur;
                m_Input->PushTextInput(std::move(te));
                break;
            case ad::AndroidImeEvent::Kind::Select:
                te.kind   = hid::TextInputEvent::Kind::Select;
                te.caret  = ev.caret;
                te.anchor = ev.key_code > 0 ? static_cast<std::uint32_t>(ev.key_code) : 0u;
                m_Input->PushTextInput(std::move(te));
                break;
        }
    }
    RefreshWindowMetrics();
    PlatformHost::PollEvents();
}

}  // namespace hitagi::platform
