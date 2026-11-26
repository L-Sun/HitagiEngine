#include "test_macros.hpp"
import interop.gtest;
import std;
import platform;
import gui;
import hid;

using namespace hitagi;

class UiInputRoutingTest : public ::testing::Test {
protected:
    std::unique_ptr<platform::PlatformHost> app = platform::PlatformHost::Create({.title = "Input routing test", .width = 800, .height = 800, .headless = true});
    gui::UiContext                          manager{*app, {.single_step = true}};
    hid::InputRouter                        router;
    hid::InputLayerId                       gameplay = router.Push({.pointer = true, .keyboard = true, .relative_mouse = true});
    hid::InputLayerId                       ui       = router.Push({.pointer = true, .keyboard = true, .text_input = true});
    std::string                             value;
    using Key = hid::VirtualKeyCode;
    void SetUp() override {
        Apply();
        Frame();
        app->GetInputState().UpdateKeyState(Key::KEY_TAB, true);
        Frame();
        app->GetInputState().UpdateKeyState(Key::KEY_TAB, false);
        Frame();
        Move(20, 15);
    }
    void Move(float x, float y) {
        const auto dpi = app->GetDpiRatio();
        app->GetInputState().UpdatePointerState(x * dpi, y * dpi);
    }
    auto Apply() -> hid::InputRoutingState {
        const auto state = router.Resolve(app->GetInputState(), manager.WantsTextInput());
        manager.ApplyInputRouting(state, ui);
        return state;
    }
    auto Frame() -> bool {
        app->GetInputState().AdvanceFrame();
        manager.BeginFrame();
        const gui::UiOptions options{.layout = {.width = gui::Length::Px(150), .height = gui::Length::Px(40)}};
        const bool           clicked = manager.Button("button", "Activate", options);
        manager.TextField("field", value, options);
        manager.EndFrame();
        return clicked;
    }
    void KeyDown(bool down) { app->GetInputState().UpdateKeyState(Key::KEY_SPACE, down); }
    void Pointer(bool down) { app->GetInputState().UpdateKeyState(Key::MOUSE_L_BUTTON, down); }
    void FocusText() {
        Move(20, 55);
        Pointer(true);
        Frame();
        Pointer(false);
        Frame();
        ASSERT_TRUE(manager.WantsTextInput());
        ASSERT_NE(app->GetInputState().GetTextInputSession(), 0u);
    }
};

TEST_F(UiInputRoutingTest, HeldGameplayKeyCannotActivateUiUntilRelease) {
    ASSERT_TRUE(router.Update(ui, {.text_input = true}));
    Apply();
    KeyDown(true);
    EXPECT_FALSE(Frame());
    ASSERT_TRUE(router.Update(ui, {.pointer = true, .keyboard = true, .text_input = true}));
    Apply();
    EXPECT_FALSE(Frame());
    Apply();
    EXPECT_FALSE(Frame());
    KeyDown(false);
    EXPECT_FALSE(Frame());
    KeyDown(true);
    Apply();
    EXPECT_TRUE(Frame());
}
TEST_F(UiInputRoutingTest, QuickTapDuringKeyboardTransferIsDiscarded) {
    ASSERT_TRUE(router.Update(ui, {}));
    Apply();
    KeyDown(true);
    KeyDown(false);
    ASSERT_TRUE(router.Update(ui, {.keyboard = true}));
    Apply();
    EXPECT_FALSE(Frame());
    EXPECT_FALSE(Frame());
    KeyDown(true);
    EXPECT_TRUE(Frame());
}
TEST_F(UiInputRoutingTest, ModalPointerTransferCancelsAndWaitsForRelease) {
    Pointer(true);
    EXPECT_FALSE(Frame());
    EXPECT_TRUE(manager.ConsumedPointer());
    const auto modal = router.Push({.modal = true});
    Apply();
    EXPECT_FALSE(manager.PointerIn({0, 0, 800, 800}));
    EXPECT_FALSE(Frame());
    ASSERT_TRUE(router.Pop(modal));
    Apply();
    EXPECT_FALSE(manager.PointerIn({0, 0, 800, 800}));
    EXPECT_FALSE(Frame());
    Pointer(false);
    Pointer(true);
    EXPECT_FALSE(Frame());
    EXPECT_FALSE(manager.PointerIn({0, 0, 800, 800}));
    Pointer(false);
    EXPECT_FALSE(Frame());
    EXPECT_TRUE(manager.PointerIn({0, 0, 800, 800}));
    Pointer(true);
    EXPECT_FALSE(Frame());
    Pointer(false);
    EXPECT_TRUE(Frame());
}
TEST_F(UiInputRoutingTest, CompletedPointerTapAtTransferDoesNotClickUi) {
    ASSERT_TRUE(router.Update(ui, {}));
    Apply();
    Frame();
    Pointer(true);
    Pointer(false);
    ASSERT_TRUE(router.Update(ui, {.pointer = true}));
    Apply();
    EXPECT_FALSE(manager.PointerIn({0, 0, 800, 800}));
    EXPECT_FALSE(Frame());
    Pointer(true);
    EXPECT_FALSE(Frame());
    Pointer(false);
    EXPECT_TRUE(Frame());
}
TEST_F(UiInputRoutingTest, TextSessionEndingFrameAndHeldConfirmationRemainProtected) {
    FocusText();
    EXPECT_EQ(Apply().keyboard_owner, hid::InputLayerId::None);
    KeyDown(true);
    EXPECT_FALSE(Frame());
    app->GetInputState().PushTextInput({.kind = hid::TextInputEvent::Kind::Key, .key = 13});
    EXPECT_FALSE(Frame());
    EXPECT_TRUE(manager.WantsTextInput());
    EXPECT_EQ(app->GetInputState().GetTextInputSession(), 0u);
    EXPECT_EQ(Apply().keyboard_owner, hid::InputLayerId::None);
    Frame();
    EXPECT_FALSE(manager.WantsTextInput());
    EXPECT_EQ(Apply().keyboard_owner, ui);
    EXPECT_FALSE(Frame());
    // Move keyboard focus back to the button while confirmation stays held.
    app->GetInputState().UpdateKeyState(Key::KEY_TAB, true);
    EXPECT_FALSE(Frame());
    app->GetInputState().UpdateKeyState(Key::KEY_TAB, false);
    EXPECT_FALSE(Frame());
    KeyDown(false);
    EXPECT_FALSE(Frame());
    KeyDown(true);
    EXPECT_TRUE(Frame());
}
TEST_F(UiInputRoutingTest, LosingTextOwnershipBlursAndDoesNotDrainAnotherOwnersEvents) {
    FocusText();
    router.Push({.modal = true});
    Apply();
    EXPECT_EQ(app->GetInputState().GetTextInputSession(), 0u);
    EXPECT_FALSE(Frame());
    EXPECT_TRUE(manager.WantsTextInput());
    Pointer(true);
    Frame();
    Pointer(false);
    Frame();
    EXPECT_EQ(app->GetInputState().GetTextInputSession(), 0u);
    app->GetInputState().SetTextInputSession(99);
    app->GetInputState().PushTextInput({.text = u"other owner"});
    Frame();
    const auto events = app->GetInputState().DrainTextInput();
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events.front().session, 99u);
}
TEST_F(UiInputRoutingTest, NoneLayerNeverReceivesUnownedChannels) {
    manager.ApplyInputRouting({}, hid::InputLayerId::None);
    EXPECT_FALSE(manager.PointerIn({0, 0, 800, 800}));
    KeyDown(true);
    EXPECT_FALSE(Frame());
}
