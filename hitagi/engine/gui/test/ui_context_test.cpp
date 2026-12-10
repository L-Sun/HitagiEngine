#include "test_macros.hpp"
import interop.gtest;
import std;
import core;
import gui;
import platform;
import hid;
import math;
import gfx;
import utils;

using namespace hitagi;

// Real InputState/PlatformHost session behavior, deterministic DPI, no OS window.
class UiTestHost final : public platform::PlatformHost {
public:
    UiTestHost() : PlatformHost({.title = "UI core test", .width = 800, .height = 600, .headless = true}) {}
    float       dpi = 1;
    math::vec2u caret{};
    void        SetInputScreenPosition(const math::vec2u& value) final { caret = value; }
    void        SetWindowTitle(std::string_view) final {}
    void        SetCursor(platform::Cursor) final {}
    void        SetMousePosition(const math::vec2u& value) final { GetInputState().UpdatePointerState(static_cast<float>(value.x), static_cast<float>(value.y)); }
    void        SetRelativeMouseMode(bool) final {}
    bool        IsRelativeMouseMode() const final { return false; }
    bool        HasInputFocus() const final { return true; }
    void        ResizeWindow(std::uint32_t width, std::uint32_t height) final {
        m_Config.width  = width;
        m_Config.height = height;
    }
    auto GetWindow() const -> utils::Window final { return {}; }
    auto GetDpiRatio() const -> float final { return dpi; }
    auto GetMemoryUsage() const -> std::size_t final { return 0; }
    auto GetWindowRect() const -> Rect final { return {.right = m_Config.width, .bottom = m_Config.height}; }
    bool WindowSizeChanged() const final { return false; }
    bool WindowsMinimized() const final { return false; }
    bool WindowMaximized() const final { return false; }
    bool IsQuit() const final { return false; }
    void Quit() final {}
};

class UiContextTest : public ::testing::Test {
protected:
    UiTestHost     host;
    gui::UiContext ui{host, {.single_step = true}};
    gui::UiOptions button{.layout = {.width = gui::Length::Px(100), .height = gui::Length::Px(30)}};
    using Key = hid::VirtualKeyCode;
    void Begin() {
        host.GetInputState().AdvanceFrame();
        ui.BeginFrame();
    }
    void Pointer(float x, float y, bool down) {
        host.GetInputState().UpdatePointerState(x, y);
        host.GetInputState().UpdateKeyState(Key::MOUSE_L_BUTTON, down);
    }
    auto ButtonFrame(bool enabled = true) -> bool {
        Begin();
        auto options       = button;
        options.enabled    = enabled;
        const bool clicked = ui.Button("button", "Click", options);
        ui.EndFrame();
        return clicked;
    }
};

TEST(UiAtlasIntegration, DpiTwoRasterizesAtDisplaySizeWithLogicalLayout) {
    UiTestHost                host;
    gui::GlyphAtlas           atlas;
    gui::GlyphAtlasTextShaper shaper(atlas);
    gui::UiContext            ui(host, &shaper, {.single_step = true});
    const auto                frame = [&] {
        host.GetInputState().AdvanceFrame();
        ui.BeginFrame();
        ui.Button("text", "Ab", {.layout = {.width = gui::Length::Px(100), .height = gui::Length::Px(40)}, .text = {.font_size = 16}});
        ui.EndFrame();
        const auto& primitives = ui.GetDrawData().primitives;
        return *std::ranges::find_if(primitives, [](const auto& p) { return p.kind == std::to_underlying(gui::UiPrimitiveKind::Glyph); });
    };
    const auto first   = frame();
    const auto logical = ui.Controls().at("text").rect;
    const auto count   = atlas.GlyphCount();
    host.dpi           = 2;
    host.ResizeWindow(1600, 1200);
    const auto second = frame();
    for (unsigned i = 0; i < 4; ++i) {
        EXPECT_FLOAT_EQ(ui.Controls().at("text").rect[i], logical[i]);
        EXPECT_FLOAT_EQ(second.bounds[i], first.bounds[i] * 2);
        EXPECT_FLOAT_EQ(second.clip_rect[i], first.clip_rect[i] * 2);
    }
    EXPECT_EQ(atlas.GlyphCount(), count * 2);
    EXPECT_EQ(atlas.GetGlyph(U'A', 32).width, atlas.GetGlyph(U'A', 16).width * 2);
}

TEST(UiAtlasIntegration, FreeTypeFractionalDpiKeepsLabelsInsideTheirClip) {
    UiTestHost      host;
    core::IOService files;
    auto            font = std::make_shared<gui::FreeTypeFontRasterizer>();
    ASSERT_TRUE(font->AddFont(files.SyncOpenAndReadBinary("engine://fonts/NotoSansSC-Regular.otf")));
    gui::GlyphAtlas           atlas(512, 512, font);
    gui::GlyphAtlasTextShaper shaper(atlas);
    gui::UiContext            ui(host, &shaper);
    for (float dpi : {1.f, 1.25f, 1.5f, 2.f}) {
        host.dpi = dpi;
        host.GetInputState().AdvanceFrame();
        ui.BeginFrame();
        ui.Label("/Studio/Coral", {.font_size = 11});
        ui.Button("button", "USD Viewer 场景", {.layout = {.height = gui::Length::Px(32)}, .text = {.font_size = 13}});
        ui.EndFrame();
        unsigned glyphs = 0;
        for (const auto& primitive : ui.GetDrawData().primitives) {
            if (primitive.kind != std::to_underlying(gui::UiPrimitiveKind::Glyph)) continue;
            ++glyphs;
            EXPECT_GE(primitive.bounds.x, primitive.clip_rect.x - 1);
            EXPECT_GE(primitive.bounds.y, primitive.clip_rect.y - 1);
            EXPECT_LE(primitive.bounds.x + primitive.bounds.z, primitive.clip_rect.z + 1);
            EXPECT_LE(primitive.bounds.y + primitive.bounds.w, primitive.clip_rect.w + 1);
        }
        EXPECT_GT(glyphs, 20u);
    }
}

TEST(UiAtlasIntegration, TextOutsideScrollClipDoesNotBecomeUnclipped) {
    UiTestHost                host;
    gui::GlyphAtlas           atlas;
    gui::GlyphAtlasTextShaper shaper(atlas);
    gui::UiContext            ui(host, &shaper);
    host.GetInputState().AdvanceFrame();
    ui.BeginFrame();
    ui.BeginScrollArea("properties", {.layout = {.width = gui::Length::Px(200), .height = gui::Length::Px(20)}, .box = {}});
    ui.Label("AAA", {.font_size = 16});
    ui.Label("BBB", {.font_size = 16});
    ui.End();
    ui.EndFrame();
    EXPECT_EQ(std::ranges::count_if(ui.GetDrawData().primitives, [](const auto& primitive) {
                  return primitive.kind == std::to_underlying(gui::UiPrimitiveKind::Glyph);
              }),
              3);
}

TEST_F(UiContextTest, PressReleaseAndQuickTapReturnOnReleaseFrame) {
    EXPECT_FALSE(ButtonFrame());
    Pointer(20, 15, true);
    EXPECT_FALSE(ButtonFrame());
    EXPECT_TRUE(ui.ConsumedPointer());
    Pointer(20, 15, false);
    EXPECT_TRUE(ButtonFrame());
    EXPECT_FALSE(ButtonFrame());
    Pointer(20, 15, true);
    Pointer(20, 15, false);
    EXPECT_TRUE(ButtonFrame());
    EXPECT_EQ(ui.Controls().at("button").rect.z, 100);
}

TEST_F(UiContextTest, DisabledTopControlBlocksClickThroughAndMidPressDisable) {
    const auto frame = [&] {
        Begin();
        ui.BeginOverlay();
        const bool behind   = ui.Button("behind", "Behind", button);
        auto       disabled = button;
        disabled.enabled    = false;
        const bool top      = ui.Button("top", "Top", disabled);
        ui.End();
        ui.EndFrame();
        EXPECT_FALSE(behind);
        EXPECT_FALSE(top);
    };
    frame();
    Pointer(20, 15, true);
    frame();
    Pointer(20, 15, false);
    frame();
    EXPECT_TRUE(ui.ConsumedPointer());
    EXPECT_FALSE(ui.Controls().at("top").enabled);
    ButtonFrame();
    Pointer(20, 15, true);
    ButtonFrame();
    Pointer(20, 15, false);
    EXPECT_FALSE(ButtonFrame(false));
}

TEST_F(UiContextTest, InputRouterCancelsPressAndWaitsThroughHeldTransfer) {
    hid::InputRouter router;
    const auto       layer = router.Push({.pointer = true, .keyboard = true, .text_input = true});
    const auto       apply = [&] { ui.ApplyInputRouting(router.Resolve(host.GetInputState(), ui.WantsTextInput()), layer); };
    apply();
    ButtonFrame();
    Pointer(20, 15, true);
    ButtonFrame();
    const auto modal = router.Push({.modal = true});
    apply();
    EXPECT_FALSE(ButtonFrame());
    EXPECT_FALSE(ui.PointerIn({0, 0, 100, 30}));
    router.Pop(modal);
    apply();
    EXPECT_FALSE(ButtonFrame());
    Pointer(20, 15, false);
    Pointer(20, 15, true);
    EXPECT_FALSE(ButtonFrame());
    Pointer(20, 15, false);
    EXPECT_FALSE(ButtonFrame());
    Pointer(20, 15, true);
    EXPECT_FALSE(ButtonFrame());
    Pointer(20, 15, false);
    EXPECT_TRUE(ButtonFrame());
}

TEST_F(UiContextTest, FocusLossResetCancelsRatherThanReleases) {
    ButtonFrame();
    Pointer(20, 15, true);
    ButtonFrame();
    host.GetInputState().ResetInputState();
    EXPECT_FALSE(ButtonFrame());
}

TEST_F(UiContextTest, WheelOnlyScrollsHoveredScrollAreaAndClipsChildren) {
    const auto frame = [&] {
        Begin();
        ui.BeginScrollArea("scroll", {.layout = {.width = gui::Length::Px(120), .height = gui::Length::Px(60)}});
        for (unsigned i = 0; i < 5; ++i) ui.Button(std::string_view(std::to_string(i)), "Row", button);
        ui.End();
        ui.EndFrame();
    };
    frame();
    host.GetInputState().UpdatePointerState(20, 20);
    host.GetInputState().UpdateWheelState(0, -1);  // Same x/y order as Win32 WM_MOUSEWHEEL.
    frame();
    EXPECT_TRUE(ui.ConsumedWheel());
    EXPECT_FLOAT_EQ(ui.Controls().at("0").rect.y, -32);
    EXPECT_FLOAT_EQ(ui.GetDrawData().primitives.back().clip_rect.w, 60);
    host.GetInputState().UpdatePointerState(200, 200);
    host.GetInputState().UpdateWheelState(0, -1);
    frame();
    EXPECT_FALSE(ui.ConsumedWheel());
    EXPECT_FLOAT_EQ(ui.Controls().at("0").rect.y, -32);
}

TEST_F(UiContextTest, TextFieldImeCommitSubmitAndRoutingBlurSynchronizeSession) {
    std::string value          = "old";
    bool        button_clicked = false;
    const auto  frame          = [&] {
        Begin();
        const auto result = ui.TextField("field", value, button);
        button_clicked    = ui.Button("button", "Button", button);
        ui.EndFrame();
        return result;
    };
    frame();
    Pointer(20, 15, true);
    EXPECT_TRUE(frame().focused);
    const auto session = host.GetInputState().GetTextInputSession();
    EXPECT_NE(session, 0u);
    Pointer(20, 15, false);
    frame();
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Key, .key = static_cast<unsigned>(Key::KEY_A), .control = true});
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Start});
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Update, .text = u"你好", .caret = 2});
    EXPECT_FALSE(frame().changed);
    EXPECT_EQ(value, "old");
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Commit, .text = u"你好"});
    EXPECT_TRUE(frame().changed);
    EXPECT_EQ(value, "你好");
    host.GetInputState().UpdateKeyState(Key::KEY_ENTER, true);
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Key, .key = static_cast<unsigned>(Key::KEY_ENTER)});
    EXPECT_TRUE(frame().submitted);
    EXPECT_FALSE(button_clicked);
    EXPECT_EQ(host.GetInputState().GetTextInputSession(), 0u);
    EXPECT_TRUE(ui.WantsTextInput());
    frame();
    EXPECT_FALSE(ui.WantsTextInput());
    EXPECT_FALSE(button_clicked);
    Pointer(20, 15, true);
    frame();
    EXPECT_NE(host.GetInputState().GetTextInputSession(), session);
    ui.ApplyInputRouting({}, hid::InputLayerId::None);
    EXPECT_EQ(host.GetInputState().GetTextInputSession(), 0u);
    EXPECT_FALSE(frame().focused);
}

TEST_F(UiContextTest, TextFieldPointerClickRepositionsCaretForUtf8DeletionAndInsert) {
    std::string          value = "你好初音";
    const gui::UiOptions field_opts{
        .layout       = {.width = gui::Length::Px(200), .height = gui::Length::Px(32)},
        .text         = {.font_size = 14.f},
        .text_padding = {10.f, 6.f},
    };
    const auto frame = [&] {
        Begin();
        const auto result = ui.TextField("field", value, field_opts);
        ui.EndFrame();
        return result;
    };
    frame();
    // MonospaceTextShaper measures each UTF-8 byte/glyph deterministically; tap right after the 1st CJK char.
    gui::MonospaceTextShaper shaper;
    const float              first_char_w = shaper.MeasureText("你", 14.f).x;
    Pointer(10.f + first_char_w * 0.85f, 16.f, true);
    ASSERT_TRUE(frame().focused);
    Pointer(10.f + first_char_w * 0.85f, 16.f, false);
    frame();
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Key, .key = static_cast<unsigned>(Key::KEY_BACKSPACE)});
    EXPECT_TRUE(frame().changed);
    EXPECT_EQ(value, "好初音");

    // Tap past the end to move caret to the end and append a character.
    Pointer(180.f, 16.f, true);
    frame();
    Pointer(180.f, 16.f, false);
    frame();
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Commit, .text = u"!"});
    EXPECT_TRUE(frame().changed);
    EXPECT_EQ(value, "好初音!");

    // Tap at left edge (before first char) and insert at index 0.
    Pointer(10.f, 16.f, true);
    frame();
    Pointer(10.f, 16.f, false);
    frame();
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Commit, .text = u"呀"});
    EXPECT_TRUE(frame().changed);
    EXPECT_EQ(value, "呀好初音!");

    // Mobile IME spacebar-swipe setSelection(1, 1) (UTF-16 index 1 = after '呀') + Backspace deletes '呀'.
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Select, .caret = 1, .anchor = 1});
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Key, .key = static_cast<unsigned>(Key::KEY_BACKSPACE)});
    EXPECT_TRUE(frame().changed);
    EXPECT_EQ(value, "好初音!");

    // IME arrow navigation (KEY_RIGHT x 2) + Backspace deletes '初'.
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Key, .key = static_cast<unsigned>(Key::KEY_RIGHT)});
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Key, .key = static_cast<unsigned>(Key::KEY_RIGHT)});
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Key, .key = static_cast<unsigned>(Key::KEY_BACKSPACE)});
    EXPECT_TRUE(frame().changed);
    EXPECT_EQ(value, "好音!");
}

TEST_F(UiContextTest, KeyboardNavigationAndHeldKeysCannotCrossRoutingBoundary) {
    ButtonFrame();
    host.GetInputState().UpdateKeyState(Key::KEY_TAB, true);
    ButtonFrame();
    host.GetInputState().UpdateKeyState(Key::KEY_TAB, false);
    host.GetInputState().UpdateKeyState(Key::KEY_SPACE, true);
    EXPECT_TRUE(ButtonFrame());
    ui.SetKeyboardNavigationEnabled(false);
    ButtonFrame();
    ui.SetKeyboardNavigationEnabled(true);
    EXPECT_FALSE(ButtonFrame());
    host.GetInputState().UpdateKeyState(Key::KEY_SPACE, false);
    EXPECT_FALSE(ButtonFrame());
    host.GetInputState().UpdateKeyState(Key::KEY_SPACE, true);
    EXPECT_TRUE(ButtonFrame());
}

TEST_F(UiContextTest, ToggleSliderAndTreeDisclosure) {
    bool               value  = false;
    float              slider = 0;
    gui::TreeRowResult tree;
    bool               toggled = false, changed = false;
    const auto         frame = [&] {
        Begin();
        toggled = ui.Toggle("toggle", "Toggle", value, button);
        changed = ui.Slider("slider", slider, 0, 10, button);
        tree    = ui.TreeRow("tree", "Tree", 1, false, true, true, button);
        ui.EndFrame();
    };
    frame();
    Pointer(20, 15, true);
    frame();
    Pointer(20, 15, false);
    frame();
    EXPECT_TRUE(toggled);
    EXPECT_TRUE(value);
    Pointer(75, 45, true);
    frame();
    EXPECT_TRUE(changed);
    EXPECT_FLOAT_EQ(slider, 7.5f);
    Pointer(90, 45, true);
    frame();
    EXPECT_FLOAT_EQ(slider, 9.f);
    Pointer(90, 45, false);
    frame();
    Pointer(25, 75, true);
    frame();
    Pointer(25, 75, false);
    frame();
    EXPECT_TRUE(tree.toggle_collapse);
    EXPECT_FALSE(tree.clicked);
}

TEST_F(UiContextTest, HudPrimitivesTextureSlotsControlsAndDpiScale) {
    host.dpi         = 2;
    const auto frame = [&](float value) {
        Begin();
        auto options       = button;
        options.box.skew_x = -.2f;
        ui.ProgressBar("health", value, options);
        ui.RadialCooldown("cooldown", .25f, button);
        ui.Viewport("viewport", {}, button);
        ui.EndFrame();
    };
    frame(1);
    frame(.25f);
    const auto& data = ui.GetDrawData();
    ASSERT_EQ(data.primitives.size(), 5u);
    EXPECT_FLOAT_EQ(data.dpi_scale, 2);
    EXPECT_FLOAT_EQ(data.primitives[0].bounds.z, 200);
    EXPECT_FLOAT_EQ(data.primitives[0].extra_params.x, -.2f);
    EXPECT_GT(data.primitives[1].bounds.z, data.primitives[2].bounds.z);
    EXPECT_FLOAT_EQ(data.primitives[2].bounds.z, 50);
    EXPECT_EQ(data.primitives[3].kind, std::to_underlying(gui::UiPrimitiveKind::RadialFill));
    EXPECT_FLOAT_EQ(data.primitives[3].extra_params.y, std::numbers::pi_v<float> * .5f);
    EXPECT_EQ(data.primitives[4].kind, std::to_underlying(gui::UiPrimitiveKind::Image));
    ASSERT_EQ(data.texture_slots.size(), 1u);
    EXPECT_EQ(data.texture_slots[0].type, gui::UiTextureSlot::Type::RenderGraph);
    EXPECT_EQ(data.primitives[4].texture_index, 2u);
    EXPECT_FLOAT_EQ(ui.Controls().at("viewport").rect.y, 60);
    EXPECT_FLOAT_EQ(ui.DisplayRect(ui.Controls().at("viewport").rect).y, 120);
    EXPECT_FLOAT_EQ(ui.Controls().at("viewport").rect.z, 100);
}

TEST_F(UiContextTest, NativeHostHeadlessPointerAndTextSession) {
    auto           native = platform::PlatformHost::Create({.title = "Native UI core test", .width = 400, .height = 300, .headless = true});
    gui::UiContext context(*native, {.single_step = true});
    std::string    value;
    const auto     frame = [&] {
        native->GetInputState().AdvanceFrame();
        context.BeginFrame();
        const auto result = context.TextField("input", value, button);
        context.EndFrame();
        return result;
    };
    frame();
    const auto rect = context.DisplayRect(context.Controls().at("input").rect);
    native->GetInputState().UpdatePointerState(rect.x + rect.z * .5f, rect.y + rect.w * .5f);
    native->GetInputState().UpdateKeyState(Key::MOUSE_L_BUTTON, true);
    EXPECT_TRUE(frame().focused);
    native->GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Commit, .text = u"原生"});
    EXPECT_TRUE(frame().changed);
    EXPECT_EQ(value, "原生");
    context.ApplyInputRouting({}, hid::InputLayerId::None);
    EXPECT_EQ(native->GetInputState().GetTextInputSession(), 0u);
}

TEST_F(UiContextTest, MissingFocusedFieldClosesSessionAndScopeBalancesContainers) {
    std::string text;
    Begin();
    ui.TextField("input", text, button);
    ui.EndFrame();
    Pointer(20, 15, true);
    Begin();
    EXPECT_TRUE(ui.TextField("input", text, button).focused);
    ui.EndFrame();
    Begin();
    {
        auto scope = ui.ScopedRow();
        ui.Label("Empty");
    }
    ui.EndFrame();
    EXPECT_EQ(host.GetInputState().GetTextInputSession(), 0u);
    EXPECT_THROW(ui.End(), std::logic_error);
}

TEST_F(UiContextTest, ScopedNamesDpiPointerAndCapturedDrag) {
    host.dpi         = 2;
    const auto frame = [&] {
        Begin();
        ui.PushId("left");
        const bool left = ui.Button("same", "Left", button);
        ui.PopId();
        ui.PushId("right");
        const bool right = ui.Button(std::string("same"), "Right", button);
        ui.PopId();
        ui.EndFrame();
        EXPECT_FALSE(right);
        return left;
    };
    frame();
    EXPECT_EQ(ui.Controls().size(), 2u);
    EXPECT_FLOAT_EQ(ui.Controls().at("right/same").rect.y, 30);
    Pointer(150, 40, true);
    frame();
    Pointer(150, 40, false);
    EXPECT_TRUE(frame());
    Pointer(150, 40, true);
    frame();
    Pointer(700, 400, true);
    EXPECT_FALSE(frame());
    EXPECT_TRUE(ui.ConsumedPointer());
    Pointer(700, 400, false);
    EXPECT_FALSE(frame());
    EXPECT_TRUE(ui.ConsumedPointer());
    frame();
    EXPECT_FALSE(ui.ConsumedPointer());
}

TEST_F(UiContextTest, DisabledTextChannelDoesNotDrainAnotherOwnersEvents) {
    ui.ApplyInputRouting({}, hid::InputLayerId::None);
    host.SetTextInputSession(77);
    host.GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Commit, .text = u"other"});
    ButtonFrame();
    auto events = host.GetInputState().DrainTextInput();
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events.front().session, 77u);
    EXPECT_EQ(events.front().text, u"other");
}
