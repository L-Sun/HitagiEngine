module;
#if defined(_WIN32)
#include "interop/win32_macros.hpp"
#endif
#include "interop/tracy_macros.hpp"

module platform:win32;
#ifdef _WIN32
import interop.win32;
#endif
import interop.spdlog;
import interop.tracy;

import std;
import utils;
import math;
import core;
import hid;
import :host;

#if defined(_WIN32)
namespace hitagi::platform {
class Win32PlatformHost : public PlatformHost {
public:
    Win32PlatformHost(PlatformConfig config);
    ~Win32PlatformHost() final;

    void PollEvents() final;

    void SetInputScreenPosition(const math::vec2u& position) final;
    void SetTextInputSession(std::uint64_t session) final;
    void SetWindowTitle(std::string_view name) final;
    void SetCursor(Cursor cursor) final;
    void SetMousePosition(const math::vec2u& position) final;
    void SetRelativeMouseMode(bool enabled) final;
    bool IsRelativeMouseMode() const final { return m_RelativeActive; }
    bool HasInputFocus() const final { return m_Window && GetFocus() == m_Window && GetForegroundWindow() == m_Window; }
    void ResizeWindow(std::uint32_t width, std::uint32_t height) final;

    auto        GetWindow() const -> utils::Window final;
    inline auto GetWindowRect() const -> Rect final { return m_Rect; }
    inline bool WindowSizeChanged() const final { return m_SizeChanged; }
    inline bool WindowsMinimized() const final { return m_Minimized; };
    bool        WindowMaximized() const final;
    inline bool IsQuit() const final { return m_Quit; }
    inline void Quit() final { m_Quit = true; }

    auto GetDpiRatio() const -> float final;
    auto GetMemoryUsage() const -> std::size_t final;

private:
    void InitializeWindows();

    static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);

    auto HitTestResizeBorder(LPARAM l_param) const -> LRESULT;

    void UpdateRect();
    void MapCursor();
    void UpdateRelativeMouseMode();

    bool                       m_RelativeRequested = false;
    bool                       m_RelativeActive    = false;
    bool                       m_FocusLost         = false;
    Cursor                     m_Cursor            = Cursor::Arrow;
    std::optional<math::vec2f> m_AbsoluteRawPosition;
    HANDLE                     m_AbsoluteRawDevice = nullptr;
    bool                       m_SizeChanged       = false;
    bool                       m_Minimized         = false;
    bool                       m_Quit              = false;
    bool                       m_InSizeMove        = false;
    bool                       m_Composing         = false;
    std::array<bool, 256>      m_ImeKeys{};
    char16_t                   m_HighSurrogate = 0;

    Rect m_Rect;

    mutable HWND m_Window{};
};

Win32PlatformHost::Win32PlatformHost(PlatformConfig config) : PlatformHost(std::move(config)) {
    InitializeWindows();
}

Win32PlatformHost::~Win32PlatformHost() {
    SetRelativeMouseMode(false);
    if (IsWindow(m_Window)) {
        // No callback may access this object after its lifetime ends.
        SetWindowLongPtrW(m_Window, GWLP_USERDATA, 0);
        DestroyWindow(m_Window);
    }
}

void Win32PlatformHost::PollEvents() {
    m_SizeChanged = false;

    MSG msg;
    // we use PeekMessageW instead of GetMessage here
    // because we should not block the thread at anywhere
    // except the engine execution driver module
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        // translate keystroke messages into the right format
        TranslateMessage(&msg);

        // send the message to the WindowProc function
        DispatchMessageW(&msg);
    }
    UpdateRelativeMouseMode();
    PlatformHost::PollEvents();
}

void Win32PlatformHost::InitializeWindows() {
    std::wstring title{m_Config.title.begin(), m_Config.title.end()};

    // Set time period on windows
    timeBeginPeriod(1);

    SetProcessDPIAware();

    RECT window_rect{
        .left   = CW_USEDEFAULT,
        .top    = CW_USEDEFAULT,
        .right  = CW_USEDEFAULT + static_cast<LONG>(m_Config.width),
        .bottom = CW_USEDEFAULT + static_cast<LONG>(m_Config.height),
    };
    AdjustWindowRect(&window_rect, WS_OVERLAPPEDWINDOW, false);

    // get the HINSTANCE of the Console Program
    HINSTANCE h_instance = GetModuleHandleW(nullptr);

    // this struct holds information for the window class
    WNDCLASSEXW wc;

    // clear out the window class for use
    interop::zero_memory(&wc, sizeof(WNDCLASSEXW));

    // fill in the struct with the needed information
    wc.cbSize        = sizeof(WNDCLASSEXW);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = WindowProc;
    wc.hInstance     = h_instance;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;  // The GPU presents the complete client area.
    wc.lpszClassName = title.c_str();

    // register the window class
    RegisterClassExW(&wc);
    m_Window = CreateWindowExW(
        0,
        title.c_str(),
        title.c_str(),
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT,
        window_rect.right - window_rect.left,
        window_rect.bottom - window_rect.top,
        nullptr,
        nullptr,
        h_instance,
        this);

    if (m_Window == nullptr) {
        m_Logger->error("Create window failed.");
        return;
    }
    // Windows associates an IME context with new windows by default. Gameplay
    // starts without a text session, so detach it before the window gets focus.
    if (!ImmAssociateContextEx(m_Window, nullptr, 0))
        m_Logger->warn("Could not disable IME for the non-text window.");
    ShowWindow(m_Window, m_Config.headless ? SW_HIDE : (m_Config.maximized ? SW_MAXIMIZE : SW_SHOW));

    UpdateRect();
    MapCursor();
}

void Win32PlatformHost::SetTextInputSession(std::uint64_t session) {
    if (session == m_Input->GetTextInputSession()) return;
    if (m_Composing) {
        if (const auto context = ImmGetContext(m_Window)) {
            ImmNotifyIME(context, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
            ImmReleaseContext(m_Window, context);
        }
        m_Composing = false;
    }
    m_HighSurrogate = 0;
    PlatformHost::SetTextInputSession(session);
    // Canceling composition alone leaves the IME intercepting future keys.
    // Associate only this window, preserving the user's input language/mode.
    // Publish the session first: association can synchronously send IME messages.
    if (!ImmAssociateContextEx(m_Window, nullptr, session ? IACE_DEFAULT : 0))
        m_Logger->warn("Could not update IME association for text session {}.", session);
}

void Win32PlatformHost::SetInputScreenPosition(const math::vec2u& position) {
    if (HIMC himc = ::ImmGetContext(m_Window)) {
        COMPOSITIONFORM composition_form = {};
        composition_form.ptCurrentPos.x  = position.x;
        composition_form.ptCurrentPos.y  = position.y;
        composition_form.dwStyle         = CFS_FORCE_POSITION;
        ::ImmSetCompositionWindow(himc, &composition_form);
        CANDIDATEFORM candidate_form  = {};
        candidate_form.dwStyle        = CFS_CANDIDATEPOS;
        candidate_form.ptCurrentPos.x = position.x;
        candidate_form.ptCurrentPos.y = position.y;
        ::ImmSetCandidateWindow(himc, &candidate_form);
        ::ImmReleaseContext(m_Window, himc);
    }
}

void Win32PlatformHost::SetWindowTitle(std::string_view title) {
    std::pmr::wstring text{title.begin(), title.end()};
    SetWindowTextW(m_Window, text.data());
}

void Win32PlatformHost::SetCursor(Cursor cursor) {
    m_Cursor = cursor;
    if (m_RelativeActive) {
        ::SetCursor(nullptr);
        return;
    }
    LPTSTR win32_cursor = IDC_ARROW;
    switch (cursor) {
        case Cursor::None:
            win32_cursor = nullptr;
            break;
        case Cursor::Arrow:
            win32_cursor = IDC_ARROW;
            break;
        case Cursor::TextInput:
            win32_cursor = IDC_IBEAM;
            break;
        case Cursor::ResizeAll:
            win32_cursor = IDC_SIZEALL;
            break;
        case Cursor::ResizeEW:
            win32_cursor = IDC_SIZEWE;
            break;
        case Cursor::ResizeNS:
            win32_cursor = IDC_SIZENS;
            break;
        case Cursor::ResizeNESW:
            win32_cursor = IDC_SIZENESW;
            break;
        case Cursor::ResizeNWSE:
            win32_cursor = IDC_SIZENWSE;
            break;
        case Cursor::Hand:
            win32_cursor = IDC_HAND;
            break;
        case Cursor::Forbid:
            win32_cursor = IDC_NO;
            break;
    }
    if (win32_cursor == nullptr) {
        ::SetCursor(nullptr);
    } else {
        ::SetCursor(::LoadCursorW(nullptr, win32_cursor));
    }
}

void Win32PlatformHost::SetMousePosition(const math::vec2u& position) {
    ::SetCursorPos(position.x, position.y);
}

void Win32PlatformHost::SetRelativeMouseMode(bool enabled) {
    if (m_RelativeRequested != enabled) m_Input->ClearRelativeMouseDelta();
    m_RelativeRequested = enabled;
    UpdateRelativeMouseMode();
}

void Win32PlatformHost::UpdateRelativeMouseMode() {
    const bool active = m_RelativeRequested && HasInputFocus() && !m_FocusLost && !m_InSizeMove && !m_Minimized && !m_Quit;
    if (active == m_RelativeActive) return;
    // Foreground-only registration keeps normal button messages for the game.
    // Never request INPUTSINK or move the desktop cursor to synthesize deltas.
    const RAWINPUTDEVICE device{.usUsagePage = 1, .usUsage = 2, .dwFlags = active ? 0u : RIDEV_REMOVE, .hwndTarget = active ? m_Window : nullptr};
    if (!RegisterRawInputDevices(&device, 1, sizeof(device))) {
        m_Logger->warn("Could not {} relative mouse input: {}", active ? "enable" : "disable", GetLastError());
        if (active) return;
    }
    m_RelativeActive = active;
    m_AbsoluteRawPosition.reset();
    m_AbsoluteRawDevice = nullptr;
    m_Input->ClearRelativeMouseDelta();
    if (active)
        MapCursor();
    else
        ClipCursor(nullptr);
    SetCursor(m_Cursor);
}

void Win32PlatformHost::ResizeWindow(std::uint32_t width, std::uint32_t height) {
    RECT client_rect{
        .left   = static_cast<LONG>(m_Rect.left),
        .top    = static_cast<LONG>(m_Rect.top),
        .right  = static_cast<LONG>(m_Rect.left + width),
        .bottom = static_cast<LONG>(m_Rect.top + height),
    };

    // Get window position using WIN32 API
    RECT window_rect;
    ::GetWindowRect(m_Window, &window_rect);

    AdjustWindowRect(&client_rect, WS_OVERLAPPEDWINDOW, false);
    SetWindowPos(m_Window, nullptr, window_rect.left, window_rect.top,
                 client_rect.right - client_rect.left, client_rect.bottom - client_rect.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    UpdateRect();
}

auto Win32PlatformHost::GetWindow() const -> utils::Window {
    return {
        .type = utils::Window::Type::Win32,
        .ptr  = m_Window,
    };
}

float Win32PlatformHost::GetDpiRatio() const {
    unsigned dpi = GetDpiForWindow(m_Window);
    return dpi / 96.0f;
}

std::size_t Win32PlatformHost::GetMemoryUsage() const {
    PROCESS_MEMORY_COUNTERS_EX pmc;
    K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
    return pmc.WorkingSetSize;
}

bool Win32PlatformHost::WindowMaximized() const {
    return ::IsZoomed(m_Window);
}

auto Win32PlatformHost::HitTestResizeBorder(LPARAM l_param) const -> LRESULT {
    if (WindowMaximized()) return HTCLIENT;

    RECT client_rect{};
    ::GetClientRect(m_Window, &client_rect);

    POINT client_top_left{
        .x = client_rect.left,
        .y = client_rect.top,
    };
    POINT client_bottom_right{
        .x = client_rect.right,
        .y = client_rect.bottom,
    };
    ::MapWindowPoints(m_Window, nullptr, &client_top_left, 1);
    ::MapWindowPoints(m_Window, nullptr, &client_bottom_right, 1);

    RECT screen_client_rect{
        .left   = client_top_left.x,
        .top    = client_top_left.y,
        .right  = client_bottom_right.x,
        .bottom = client_bottom_right.y,
    };

    const auto dpi           = ::GetDpiForWindow(m_Window);
    const auto resize_margin = std::max<LONG>(8, ::MulDiv(8, static_cast<int>(dpi), 96));

    const auto x = interop::get_x_lparam(l_param);
    const auto y = interop::get_y_lparam(l_param);

    const bool on_left   = x >= screen_client_rect.left && x < screen_client_rect.left + resize_margin;
    const bool on_right  = x < screen_client_rect.right && x >= screen_client_rect.right - resize_margin;
    const bool on_top    = y >= screen_client_rect.top && y < screen_client_rect.top + resize_margin;
    const bool on_bottom = y < screen_client_rect.bottom && y >= screen_client_rect.bottom - resize_margin;

    if (on_top && on_left) return HTTOPLEFT;
    if (on_top && on_right) return HTTOPRIGHT;
    if (on_bottom && on_left) return HTBOTTOMLEFT;
    if (on_bottom && on_right) return HTBOTTOMRIGHT;
    if (on_left) return HTLEFT;
    if (on_right) return HTRIGHT;
    if (on_top) return HTTOP;
    if (on_bottom) return HTBOTTOM;

    return HTCLIENT;
}

void Win32PlatformHost::UpdateRect() {
    Rect rect;
    GetClientRect(m_Window, reinterpret_cast<RECT*>(&rect));
    m_SizeChanged |= rect.right - rect.left != m_Rect.right - m_Rect.left ||
                     rect.bottom - rect.top != m_Rect.bottom - m_Rect.top;
    m_Rect = rect;
}

void Win32PlatformHost::MapCursor() {
    if (m_RelativeActive) {
        POINT ul;
        ul.x = m_Rect.left;
        ul.y = m_Rect.top;

        POINT lr;
        lr.x = m_Rect.right;
        lr.y = m_Rect.bottom;

        MapWindowPoints(m_Window, nullptr, &ul, 1);
        MapWindowPoints(m_Window, nullptr, &lr, 1);

        const RECT screen_rect{.left = ul.x, .top = ul.y, .right = lr.x, .bottom = lr.y};
        ClipCursor(&screen_rect);
    }
}

LRESULT CALLBACK Win32PlatformHost::WindowProc(HWND h_wnd, UINT message, WPARAM w_param, LPARAM l_param) {
    ZoneScoped;

    Win32PlatformHost* p_this = nullptr;
    if (message == WM_NCCREATE) {
        p_this = static_cast<Win32PlatformHost*>(reinterpret_cast<CREATESTRUCTW*>(l_param)->lpCreateParams);

        SetLastError(0);
        if (!SetWindowLongPtrW(h_wnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p_this))) {
            if (GetLastError() != 0) return false;
        }
    } else {
        p_this = reinterpret_cast<Win32PlatformHost*>(GetWindowLongPtrW(h_wnd, GWLP_USERDATA));
    }
    if (!p_this) return DefWindowProcW(h_wnd, message, w_param, l_param);
    switch (message) {
        case WM_SETFOCUS:
            p_this->m_FocusLost = false;
            p_this->UpdateRelativeMouseMode();
            break;
        case WM_SETCURSOR:
            if (p_this->m_RelativeActive || interop::loword(l_param) == HTCLIENT) {
                p_this->SetCursor(p_this->m_Cursor);
                return 1;
            }
            break;
        case WM_INPUT: {
            RAWINPUT raw{};
            UINT     bytes = sizeof(raw);
            if (p_this->m_RelativeActive && p_this->HasInputFocus() &&
                GetRawInputData(reinterpret_cast<HRAWINPUT>(l_param), RID_INPUT, &raw, &bytes, sizeof(RAWINPUTHEADER)) == sizeof(raw) &&
                raw.header.dwType == RIM_TYPEMOUSE) {
                math::vec2f delta{static_cast<float>(raw.data.mouse.lLastX), static_cast<float>(raw.data.mouse.lLastY)};
                if (raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) {
                    const bool        desktop = (raw.data.mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
                    const math::vec2f position{delta.x * GetSystemMetrics(desktop ? SM_CXVIRTUALSCREEN : SM_CXSCREEN) / 65535.f,
                                               delta.y * GetSystemMetrics(desktop ? SM_CYVIRTUALSCREEN : SM_CYSCREEN) / 65535.f};
                    delta                         = p_this->m_AbsoluteRawPosition && p_this->m_AbsoluteRawDevice == raw.header.hDevice
                                                        ? position - *p_this->m_AbsoluteRawPosition
                                                        : math::vec2f{};
                    p_this->m_AbsoluteRawPosition = position;
                    p_this->m_AbsoluteRawDevice   = raw.header.hDevice;
                }
                p_this->m_Input->AddRelativeMouseDelta(delta);
            }
            // Foreground raw packets require default processing for cleanup.
            return DefWindowProcW(h_wnd, message, w_param, l_param);
        }
        case WM_ERASEBKGND:
            // Preserve the last presented frame until the next GPU present.
            // GDI background clearing between presents causes move/resize flashes.
            return 1;
        case WM_ENTERSIZEMOVE:
            p_this->m_InSizeMove = true;
            p_this->UpdateRelativeMouseMode();
            p_this->m_Input->ResetInputState();
            SetTimer(h_wnd, 1, 16, nullptr);
            return 0;
        case WM_EXITSIZEMOVE:
            p_this->m_InSizeMove = false;
            KillTimer(h_wnd, 1);
            p_this->UpdateRect();
            p_this->UpdateRelativeMouseMode();
            return 0;
        case WM_TIMER:
            if (p_this && p_this->m_InSizeMove && w_param == 1) {
                if (p_this->TickModalFrame()) p_this->m_SizeChanged = false;
                return 0;
            }
            break;
        case WM_NCHITTEST: {
            // Relative-look can leave the invisible cursor at a client edge.
            // Attacking there must not start the native window-resize loop.
            if (p_this->m_RelativeActive) return HTCLIENT;
            const LRESULT hit_test = DefWindowProcW(h_wnd, message, w_param, l_param);
            if (hit_test != HTCLIENT || p_this == nullptr) return hit_test;
            return p_this->HitTestResizeBorder(l_param);
        }
        case WM_DESTROY:
            p_this->SetRelativeMouseMode(false);
            PostQuitMessage(0);
            p_this->m_Quit        = true;
            p_this->m_SizeChanged = true;
            return 0;
        case WM_KILLFOCUS:
            p_this->m_FocusLost = true;
            p_this->UpdateRelativeMouseMode();
            p_this->m_Input->PushTextInput({.kind = hid::TextInputEvent::Kind::Blur});
            p_this->SetTextInputSession(0);
            p_this->m_ImeKeys.fill(false);
            p_this->m_Input->ResetInputState();
            ReleaseCapture();
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK:
        case WM_XBUTTONDOWN:
        case WM_XBUTTONDBLCLK: {
            SetCapture(h_wnd);
            if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK)
                p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::MOUSE_L_BUTTON, true);

            if (message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK)
                p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::MOUSE_R_BUTTON, true);

            if (message == WM_MBUTTONDOWN || message == WM_MBUTTONDBLCLK)
                p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::MOUSE_M_BUTTON, true);

            return 0;
        }
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP: {
            if (message == WM_LBUTTONUP)
                p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::MOUSE_L_BUTTON, false);

            if (message == WM_RBUTTONUP)
                p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::MOUSE_R_BUTTON, false);

            if (message == WM_MBUTTONUP)
                p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::MOUSE_M_BUTTON, false);

            if (!p_this->m_Input->GetBool(hid::VirtualKeyCode::MOUSE_L_BUTTON) &&
                !p_this->m_Input->GetBool(hid::VirtualKeyCode::MOUSE_R_BUTTON) &&
                !p_this->m_Input->GetBool(hid::VirtualKeyCode::MOUSE_M_BUTTON)) {
                ReleaseCapture();
            }
            return 0;
        }
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP: {
            bool down = (message == WM_KEYDOWN || message == WM_SYSKEYDOWN);
            if (w_param < 256) {
                if (down && p_this->m_Composing) p_this->m_ImeKeys[w_param] = true;
                const bool consumed = p_this->m_Composing || p_this->m_ImeKeys[w_param];
                if (!down) p_this->m_ImeKeys[w_param] = false;
                if (down && !consumed && p_this->m_Input->GetTextInputSession()) {
                    // Editing keys are events (including OS repeat), not sampled
                    // button state. Printable text only comes from WM_CHAR/IME.
                    if (w_param == 8 || w_param == 9 || w_param == 13 || w_param == 27 ||
                        (w_param >= 35 && w_param <= 40) || w_param == 46 || w_param == 65 || w_param == 89 || w_param == 90)
                        p_this->m_Input->PushTextInput({.kind    = hid::TextInputEvent::Kind::Key,
                                                        .key     = static_cast<std::uint32_t>(w_param),
                                                        .shift   = (GetKeyState(VK_LSHIFT) | GetKeyState(VK_RSHIFT)) < 0,
                                                        .control = (GetKeyState(VK_LCONTROL) | GetKeyState(VK_RCONTROL)) < 0});
                }
            }
            if (w_param < static_cast<int>(hid::VirtualKeyCode::NUM))
                p_this->m_Input->UpdateKeyState(static_cast<hid::VirtualKeyCode>(w_param), down);

            p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::KEY_L_CTRL, (GetKeyState(VK_LCONTROL) & 0x8000) != 0);
            p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::KEY_R_CTRL, (GetKeyState(VK_RCONTROL) & 0x8000) != 0);
            p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::KEY_L_SHIFT, (GetKeyState(VK_LSHIFT) & 0x8000) != 0);
            p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::KEY_R_SHIFT, (GetKeyState(VK_RSHIFT) & 0x8000) != 0);
            p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::KEY_L_ALT, (GetKeyState(VK_LMENU) & 0x8000) != 0);
            p_this->m_Input->UpdateKeyState(hid::VirtualKeyCode::KEY_R_ALT, (GetKeyState(VK_RMENU) & 0x8000) != 0);
            return 0;
        }
        case WM_MOUSEMOVE:
            // Keep absolute UI coordinates fresh even while gameplay owns input.
            // Camera movement comes exclusively from WM_INPUT.
            p_this->m_Input->UpdatePointerState(static_cast<float>(interop::get_x_lparam(l_param)), static_cast<float>(interop::get_y_lparam(l_param)));
            return 0;
        case WM_MOUSEWHEEL:
            p_this->m_Input->UpdateWheelState(0.0f, static_cast<float>(interop::get_wheel_delta_wparam(w_param)) / static_cast<float>(WHEEL_DELTA));
            return 0;
        case WM_MOUSEHWHEEL:
            p_this->m_Input->UpdateWheelState(static_cast<float>(interop::get_wheel_delta_wparam(w_param)) / static_cast<float>(WHEEL_DELTA), 0.0f);
            return 0;
        case WM_IME_SETCONTEXT:
            if (p_this->m_Input->GetTextInputSession()) l_param &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
            return DefWindowProcW(h_wnd, message, w_param, l_param);
        case WM_IME_STARTCOMPOSITION:
            if (!p_this->m_Input->GetTextInputSession()) break;
            p_this->m_Composing = true;
            p_this->m_Input->PushTextInput({.kind = hid::TextInputEvent::Kind::Start});
            return 0;
        case WM_IME_COMPOSITION: {
            if (!p_this->m_Input->GetTextInputSession()) break;
            const auto context = ImmGetContext(h_wnd);
            if (!context) return 0;
            const auto read_text = [&](DWORD index) {
                const auto     size = ImmGetCompositionStringW(context, index, nullptr, 0);
                std::u16string text;
                if (size > 0 && size <= 65536 && size % 2 == 0) {
                    text.resize(static_cast<std::size_t>(size) / 2);
                    if (ImmGetCompositionStringW(context, index, text.data(), size) != size) text.clear();
                }
                return text;
            };
            if (l_param & GCS_RESULTSTR)
                p_this->m_Input->PushTextInput({.kind = hid::TextInputEvent::Kind::Commit, .text = read_text(GCS_RESULTSTR)});
            if (l_param & (GCS_COMPSTR | GCS_CURSORPOS | GCS_COMPATTR | GCS_COMPCLAUSE)) {
                hid::TextInputEvent event{.kind = hid::TextInputEvent::Kind::Update, .text = read_text(GCS_COMPSTR)};
                const auto          caret = ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0);
                event.caret               = static_cast<std::uint32_t>(std::clamp<long>(caret, 0, static_cast<long>(event.text.size())));
                const auto attrs          = ImmGetCompositionStringW(context, GCS_COMPATTR, nullptr, 0);
                if (attrs > 0 && attrs <= 65536) {
                    event.attributes.resize(attrs);
                    if (ImmGetCompositionStringW(context, GCS_COMPATTR, event.attributes.data(), attrs) != attrs) event.attributes.clear();
                }
                const auto clauses = ImmGetCompositionStringW(context, GCS_COMPCLAUSE, nullptr, 0);
                if (clauses > 0 && clauses <= 65536 && clauses % sizeof(DWORD) == 0) {
                    event.clauses.resize(clauses / sizeof(DWORD));
                    if (ImmGetCompositionStringW(context, GCS_COMPCLAUSE, event.clauses.data(), clauses) != clauses) event.clauses.clear();
                }
                p_this->m_Input->PushTextInput(std::move(event));
            } else if (l_param == 0)
                p_this->m_Input->PushTextInput({.kind = hid::TextInputEvent::Kind::Update});
            ImmReleaseContext(h_wnd, context);
            // We consumed the result; default processing would emit it again.
            return 0;
        }
        case WM_IME_ENDCOMPOSITION:
            if (!p_this->m_Input->GetTextInputSession()) break;
            p_this->m_Composing = false;
            p_this->m_Input->PushTextInput({.kind = hid::TextInputEvent::Kind::End});
            return 0;
        case WM_CHAR: {
            if (p_this->m_Input->GetTextInputSession()) {
                const auto unit = static_cast<char16_t>(w_param);
                if (unit < 32 || unit == 127 || p_this->m_Composing) return 0;
                std::u16string text;
                if (p_this->m_HighSurrogate) {
                    if (unit >= 0xdc00 && unit <= 0xdfff)
                        text += p_this->m_HighSurrogate;
                    else
                        text += u'\ufffd';
                    p_this->m_HighSurrogate = 0;
                }
                if (unit >= 0xd800 && unit <= 0xdbff)
                    p_this->m_HighSurrogate = unit;
                else
                    text += unit >= 0xdc00 && unit <= 0xdfff && text.empty() ? u'\ufffd' : unit;
                if (!text.empty())
                    for (unsigned i = 0; i < std::max<unsigned>(1, interop::loword(l_param)); ++i)
                        p_this->m_Input->PushTextInput({.kind = hid::TextInputEvent::Kind::Commit, .text = text});
                return 0;
            }
            std::size_t repeat_count = (interop::hiword(l_param) & KF_REPEAT) == KF_REPEAT ? static_cast<size_t>(interop::loword(l_param)) : 1;
            p_this->m_Input->AppendInputText(std::u32string(repeat_count, static_cast<char32_t>(w_param)));
        }
            return 0;
        case WM_IME_CHAR: {
            if (p_this->m_Input->GetTextInputSession()) return 0;
            p_this->m_Input->AppendInputText(std::u32string(1, static_cast<char32_t>(w_param)));
        }
            return 0;
        case WM_SIZE:
            p_this->m_Minimized = w_param == SIZE_MINIMIZED;
            p_this->UpdateRect();
            p_this->UpdateRelativeMouseMode();
            p_this->MapCursor();
            return 0;
    }
    return DefWindowProcW(h_wnd, message, w_param, l_param);
}

}  // namespace hitagi::platform
#endif
