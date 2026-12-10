#include "test_macros.hpp"
import interop.gtest;
import interop.spdlog;
#ifdef _WIN32
import interop.win32;
#else
import interop.sdl;
#endif
import std;
import hid;
import platform;
import test_utils;

using namespace hitagi;

class PlatformHostTest : public ::testing::Test {
protected:
    PlatformHostTest()
        : app(platform::PlatformHost::Create({
              .title = ::testing::UnitTest::GetInstance()->current_test_info()->name(),

              .headless = true,
          })) {}
    std::unique_ptr<platform::PlatformHost> app;
};

TEST_F(PlatformHostTest, Create) {
    EXPECT_NE(app, nullptr);
}

TEST_F(PlatformHostTest, HiddenWindowDoesNotCaptureRelativeMouseAndModeChangesDiscardMotion) {
    EXPECT_FALSE(app->HasInputFocus());
    app->GetInputState().AddRelativeMouseDelta({10.f, 20.f});
    app->SetRelativeMouseMode(true);
    EXPECT_FALSE(app->IsRelativeMouseMode());
    const auto enabled_delta = app->GetInputState().GetRelativeMouseDelta();
    EXPECT_FLOAT_EQ(enabled_delta.x, 0.f);
    EXPECT_FLOAT_EQ(enabled_delta.y, 0.f);
    app->GetInputState().AddRelativeMouseDelta({30.f, 40.f});
    app->SetRelativeMouseMode(false);
    EXPECT_FALSE(app->IsRelativeMouseMode());
    const auto disabled_delta = app->GetInputState().GetRelativeMouseDelta();
    EXPECT_FLOAT_EQ(disabled_delta.x, 0.f);
    EXPECT_FLOAT_EQ(disabled_delta.y, 0.f);
}

TEST_F(PlatformHostTest, ResizeWindow) {
    app->ResizeWindow(800, 600);
    auto rect = app->GetWindowRect();
    EXPECT_EQ(rect.right - rect.left, 800);
    EXPECT_EQ(rect.bottom - rect.top, 600);
}

#ifdef _WIN32
TEST_F(PlatformHostTest, ImeAssociationFollowsTextSession) {
    const auto window  = static_cast<HWND>(app->GetWindow().ptr);
    const auto context = [&] {
        const auto value = ImmGetContext(window);
        if (value) ImmReleaseContext(window, value);
        return value;
    };
    EXPECT_EQ(context(), nullptr);
    app->SetTextInputSession(0);
    EXPECT_EQ(context(), nullptr);

    app->SetTextInputSession(11);
    const auto original = context();
    ASSERT_NE(original, nullptr);
    app->SetTextInputSession(12);
    EXPECT_EQ(context(), original);
    app->SetTextInputSession(0);
    EXPECT_EQ(context(), nullptr);
    app->SetTextInputSession(13);
    EXPECT_EQ(context(), original);

    SendMessageW(window, WM_CHAR, L'中', 1);
    const auto events = app->GetInputState().DrainTextInput();
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events.front().kind, hid::TextInputEvent::Kind::Commit);
    EXPECT_EQ(events.front().session, 13u);
    EXPECT_EQ(events.front().text, u"中");
    app->SetTextInputSession(0);
}

TEST_F(PlatformHostTest, ImeIsDetachedOnBlurAndGameplayKeysResume) {
    const auto window = static_cast<HWND>(app->GetWindow().ptr);
    app->SetTextInputSession(21);
    SendMessageW(window, WM_IME_STARTCOMPOSITION, 0, 0);
    SendMessageW(window, WM_KILLFOCUS, 0, 0);
    EXPECT_EQ(app->GetInputState().GetTextInputSession(), 0u);
    const auto context = ImmGetContext(window);
    if (context) ImmReleaseContext(window, context);
    EXPECT_EQ(context, nullptr);

    for (const auto key : {hid::VirtualKeyCode::KEY_R, hid::VirtualKeyCode::KEY_J}) {
        SendMessageW(window, WM_KEYDOWN, static_cast<WPARAM>(key), 1);
        EXPECT_TRUE(app->GetInputState().GetBoolNew(key));
        SendMessageW(window, WM_KEYUP, static_cast<WPARAM>(key), 1);
        EXPECT_FALSE(app->GetInputState().GetBool(key));
    }
}

TEST_F(PlatformHostTest, ImeAssociationIsLocalToEachWindow) {
    auto       other  = platform::PlatformHost::Create({.title = "Other text session", .headless = true});
    const auto first  = static_cast<HWND>(app->GetWindow().ptr);
    const auto second = static_cast<HWND>(other->GetWindow().ptr);
    app->SetTextInputSession(31);
    other->SetTextInputSession(32);
    other->SetTextInputSession(0);
    const auto first_context  = ImmGetContext(first);
    const auto second_context = ImmGetContext(second);
    if (first_context) ImmReleaseContext(first, first_context);
    if (second_context) ImmReleaseContext(second, second_context);
    EXPECT_NE(first_context, nullptr);
    EXPECT_EQ(second_context, nullptr);
    app->SetTextInputSession(0);
}

TEST_F(PlatformHostTest, BackgroundErasePreservesRenderedPixels) {
    const auto window    = static_cast<HWND>(app->GetWindow().ptr);
    const auto window_dc = GetDC(window);
    const auto dc        = CreateCompatibleDC(window_dc);
    const auto bitmap    = CreateCompatibleBitmap(window_dc, 16, 16);
    ASSERT_NE(dc, nullptr);
    ASSERT_NE(bitmap, nullptr);
    const auto         previous = SelectObject(dc, bitmap);
    constexpr unsigned color    = 0x00332211;
    SetPixel(dc, 8, 8, color);

    // The native erase runs between GPU presents during move/resize. Read back
    // its supplied DC, not the render target (which cannot see a GDI overwrite).
    const auto handled = SendMessageW(window, WM_ERASEBKGND, reinterpret_cast<WPARAM>(dc), 0);
    const auto pixel   = GetPixel(dc, 8, 8);
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(window, window_dc);

    EXPECT_NE(handled, 0);
    EXPECT_EQ(pixel, color);
}

TEST_F(PlatformHostTest, MoveLoopWithoutResizeDoesNotInvalidateWindowSize) {
    app->PollEvents();
    ASSERT_FALSE(app->WindowSizeChanged());
    const auto window = static_cast<HWND>(app->GetWindow().ptr);
    SendMessageW(window, WM_ENTERSIZEMOVE, 0, 0);
    SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
    EXPECT_FALSE(app->WindowSizeChanged());
}

TEST_F(PlatformHostTest, ModalSizingFramesAreNonReentrantAndStopOnExit) {
    const auto window = static_cast<HWND>(app->GetWindow().ptr);
    int        frames = 0;
    app->SetModalFrameCallback([&] {
        ++frames;
        EXPECT_EQ(app->GetWindowWidth(), 900u);
        const bool resized = app->WindowSizeChanged();
        SendMessageW(window, WM_TIMER, 1, 0);  // Must not re-enter or consume the resize.
        EXPECT_EQ(app->WindowSizeChanged(), resized);
    });
    SendMessageW(window, WM_ENTERSIZEMOVE, 0, 0);
    app->ResizeWindow(900, 600);
    SendMessageW(window, WM_TIMER, 1, 0);
    EXPECT_EQ(frames, 1);
    SendMessageW(window, WM_TIMER, 1, 0);
    EXPECT_EQ(frames, 2);
    SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
    SendMessageW(window, WM_TIMER, 1, 0);
    EXPECT_EQ(frames, 2);
    app->SetModalFrameCallback({});
}

TEST_F(PlatformHostTest, ModalFrameErrorsReturnThroughTickNotWindowProc) {
    const auto window = static_cast<HWND>(app->GetWindow().ptr);
    app->SetModalFrameCallback([] { throw std::runtime_error("modal frame failure"); });
    SendMessageW(window, WM_ENTERSIZEMOVE, 0, 0);
    EXPECT_NO_THROW(SendMessageW(window, WM_TIMER, 1, 0));
    SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
    EXPECT_THROW(app->PollEvents(), std::runtime_error);
    app->SetModalFrameCallback({});
}
#endif

#ifndef _WIN32
TEST_F(PlatformHostTest, LiveResizeFramesAreImmediateAndNonReentrant) {
    app->PollEvents();
    SDL_Event event{};
    event.type            = SDL_EVENT_WINDOW_EXPOSED;
    event.window.windowID = SDL_GetWindowID(static_cast<SDL_Window*>(app->GetWindow().ptr));
    event.window.data1    = 1;
    int frames            = 0;
    app->SetModalFrameCallback([&] {
        ++frames;
        if (frames == 1) SDL_PushEvent(&event);
    });
    // No PollEvents: native live resize cannot return to the outer loop.
    EXPECT_TRUE(SDL_PushEvent(&event));
    EXPECT_EQ(frames, 1);
    event.window.data1 = 0;
    EXPECT_TRUE(SDL_PushEvent(&event));
    EXPECT_EQ(frames, 1);
    event.window.data1 = 1;
    ++event.window.windowID;
    EXPECT_TRUE(SDL_PushEvent(&event));
    EXPECT_EQ(frames, 1);
    --event.window.windowID;
    std::thread worker([&] { SDL_PushEvent(&event); });
    worker.join();
    EXPECT_EQ(frames, 1);
    EXPECT_TRUE(SDL_PushEvent(&event));
    EXPECT_EQ(frames, 2);
    app->SetModalFrameCallback({});
    EXPECT_TRUE(SDL_PushEvent(&event));
    EXPECT_EQ(frames, 2);
}

TEST_F(PlatformHostTest, LiveResizeErrorsReturnThroughTickNotSDL) {
    SDL_Event event{};
    event.type            = SDL_EVENT_WINDOW_EXPOSED;
    event.window.windowID = SDL_GetWindowID(static_cast<SDL_Window*>(app->GetWindow().ptr));
    event.window.data1    = 1;
    app->SetModalFrameCallback([] { throw std::runtime_error("modal frame failure"); });
    EXPECT_NO_THROW(SDL_PushEvent(&event));
    EXPECT_THROW(app->PollEvents(), std::runtime_error);
    app->SetModalFrameCallback({});
}
#endif
