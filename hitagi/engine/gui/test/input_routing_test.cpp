#include "test_macros.hpp"
import interop.gtest;
import interop.pocketjs;

import std;
import platform;
import core;
import gui;
import hid;

using namespace hitagi;

class PocketGuiInputRoutingTest : public ::testing::Test {
protected:
    core::IOService                         file_io;
    std::unique_ptr<platform::PlatformHost> app = platform::PlatformHost::Create({
        .title    = "Input routing test",
        .width    = 800,
        .height   = 800,
        .headless = true,
    });
    gui::GuiContext                         manager{*app, file_io};
    hid::InputRouter                        router;
    hid::InputLayerId                       gameplay = router.Push({.pointer = true, .keyboard = true, .relative_mouse = true});
    hid::InputLayerId                       ui       = router.Push({.pointer = true, .keyboard = true, .text_input = true});
    std::filesystem::path                   directory;

    void SetUp() override {
        directory = std::filesystem::path("temp/gui_input_routing") /
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        std::filesystem::create_directories(directory);
        // Empty DCPK v1 pack: no UI assets needed to observe the native adapter.
        constexpr std::array<std::uint8_t, 32> pak = {
            'D',
            'C',
            'P',
            'K',
            1,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            32,
            0,
            0,
            0,
            32,
            0,
            0,
            0,
            32,
            0,
            0,
            0,
            32,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
        };
        file_io.SaveBuffer(directory / "input.pak", std::as_bytes(std::span(pak)));
        file_io.SaveString(directory / "input.js", R"JS(
            if (!ui.svcOpen("pocket.overlay")) throw new Error("overlay unavailable");
            globalThis.frame = function(buttons) {
                ui.svcSend("buttons " + buttons);
                const batch = ui.svcPoll();
                if (!batch) return;
                for (const line of batch.split("\n")) {
                    if (!line) continue;
                    const message = JSON.parse(line);
                    if (message.type === "focus")
                        ui.svcSend("hitagi.text " + message.session + " 0 0 100 100 10 10");
                    else ui.svcSend(line);
                }
            };
        )JS");
        manager.LoadApp(directory / "input.js", directory / "input.pak", {.desktop = true, .single_step = true});
        app->GetInputState().UpdatePointerState(40.f, 40.f);
        Apply();
        Frame();
    }

    auto Apply() -> hid::InputRoutingState {
        const auto state = router.Resolve(app->GetInputState(), manager.WantsTextInput());
        manager.ApplyInputRouting(state, ui);
        return state;
    }

    auto Frame() -> std::pmr::vector<std::pmr::string> {
        app->GetInputState().AdvanceFrame();
        manager.Compose();
        return manager.DrainEffects();
    }

    void Key(bool down) { app->GetInputState().UpdateKeyState(hid::VirtualKeyCode::KEY_SPACE, down); }
    void Pointer(bool down) { app->GetInputState().UpdateKeyState(hid::VirtualKeyCode::MOUSE_L_BUTTON, down); }

    static auto Contains(const std::pmr::vector<std::pmr::string>& effects, std::string_view text) -> bool {
        return std::ranges::any_of(effects, [text](const auto& effect) { return effect.find(text) != effect.npos; });
    }

    static auto Buttons(const std::pmr::vector<std::pmr::string>& effects, unsigned mask) -> bool {
        const auto expected = std::format("buttons {}", mask);
        return std::ranges::any_of(effects, [&](const auto& effect) { return std::string_view(effect) == expected; });
    }
    static constexpr unsigned circle = std::to_underlying(interop::pocketjs::Button::Circle);
};

TEST_F(PocketGuiInputRoutingTest, HeldGameplayKeyCannotActivateUiUntilRelease) {
    ASSERT_TRUE(router.Update(ui, {.text_input = true}));
    Apply();
    Key(true);
    EXPECT_TRUE(Buttons(Frame(), 0));
    ASSERT_TRUE(router.Update(ui, {.pointer = true, .keyboard = true, .text_input = true}));
    Apply();
    EXPECT_TRUE(Buttons(Frame(), 0));
    Apply();  // Reapplying the same route must not reset the release guard.
    EXPECT_TRUE(Buttons(Frame(), 0));
    Key(false);
    EXPECT_TRUE(Buttons(Frame(), 0));
    Key(true);
    Apply();  // An unchanged route must not suppress a fresh press.
    EXPECT_TRUE(Buttons(Frame(), circle));
}

TEST_F(PocketGuiInputRoutingTest, QuickTapDuringKeyboardTransferIsDiscarded) {
    ASSERT_TRUE(router.Update(ui, {}));
    Apply();
    Key(true);
    Key(false);
    ASSERT_TRUE(router.Update(ui, {.keyboard = true}));
    Apply();
    EXPECT_TRUE(Buttons(Frame(), 0));
    EXPECT_TRUE(Buttons(Frame(), 0));
    Key(true);
    EXPECT_TRUE(Buttons(Frame(), circle));
}

TEST_F(PocketGuiInputRoutingTest, ModalPointerTransferCancelsAndWaitsForRelease) {
    Pointer(true);
    EXPECT_TRUE(Contains(Frame(), R"("down":true)"));
    const auto modal = router.Push({.modal = true});
    Apply();
    EXPECT_FALSE(manager.PointerIn({0, 0, 800, 800}));
    EXPECT_TRUE(Contains(Frame(), R"("kind":"cancel")"));
    ASSERT_TRUE(router.Pop(modal));
    Apply();
    EXPECT_FALSE(manager.PointerIn({0, 0, 800, 800}));
    EXPECT_FALSE(Contains(Frame(), R"("kind":"button")"));
    Pointer(false);
    Pointer(true);  // Release/repress in one poll is still a held transfer.
    EXPECT_FALSE(Contains(Frame(), R"("kind":"button")"));
    EXPECT_FALSE(manager.PointerIn({0, 0, 800, 800}));
    Pointer(false);
    EXPECT_FALSE(Contains(Frame(), R"("kind":"button")"));
    EXPECT_TRUE(manager.PointerIn({0, 0, 800, 800}));
    Pointer(true);
    EXPECT_TRUE(Contains(Frame(), R"("down":true)"));
}

TEST_F(PocketGuiInputRoutingTest, CompletedPointerTapAtTransferDoesNotClickUi) {
    ASSERT_TRUE(router.Update(ui, {}));
    Apply();
    Frame();
    Pointer(true);
    Pointer(false);
    ASSERT_TRUE(router.Update(ui, {.pointer = true}));
    Apply();
    EXPECT_FALSE(manager.PointerIn({0, 0, 800, 800}));
    EXPECT_FALSE(Contains(Frame(), R"("kind":"button")"));
    Pointer(true);
    EXPECT_TRUE(Contains(Frame(), R"("down":true)"));
}

TEST_F(PocketGuiInputRoutingTest, TextSessionEndingFrameAndHeldConfirmationRemainProtected) {
    manager.PostEvent(R"({"type":"focus","session":7})");
    Frame();
    ASSERT_TRUE(manager.WantsTextInput());
    EXPECT_EQ(app->GetInputState().GetTextInputSession(), 7u);
    EXPECT_EQ(Apply().keyboard_owner, hid::InputLayerId::None);
    Key(true);
    EXPECT_TRUE(Buttons(Frame(), 0));
    manager.PostEvent(R"({"type":"focus","session":0})");
    EXPECT_TRUE(Buttons(Frame(), 0));
    EXPECT_TRUE(manager.WantsTextInput());
    EXPECT_EQ(app->GetInputState().GetTextInputSession(), 0u);
    EXPECT_EQ(Apply().keyboard_owner, hid::InputLayerId::None);
    Frame();
    EXPECT_FALSE(manager.WantsTextInput());
    EXPECT_EQ(Apply().keyboard_owner, ui);
    EXPECT_TRUE(Buttons(Frame(), 0));
    Key(false);
    EXPECT_TRUE(Buttons(Frame(), 0));
    Key(true);
    EXPECT_TRUE(Buttons(Frame(), circle));
}

TEST_F(PocketGuiInputRoutingTest, LosingTextOwnershipBlursAndDoesNotDrainAnotherOwnersEvents) {
    manager.PostEvent(R"({"type":"focus","session":7})");
    Frame();
    router.Push({.modal = true});
    Apply();
    EXPECT_EQ(app->GetInputState().GetTextInputSession(), 0u);
    EXPECT_TRUE(Contains(Frame(), R"("event":"blur")"));
    EXPECT_TRUE(manager.WantsTextInput());  // Routing blur must protect the prepared frame too.
    manager.PostEvent(R"({"type":"focus","session":8})");
    Frame();
    EXPECT_EQ(app->GetInputState().GetTextInputSession(), 0u);
    app->GetInputState().SetTextInputSession(99);
    app->GetInputState().PushTextInput({.text = u"other owner"});
    Frame();
    const auto events = app->GetInputState().DrainTextInput();
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events.front().session, 99u);
}

TEST_F(PocketGuiInputRoutingTest, NoneLayerNeverReceivesUnownedChannels) {
    manager.ApplyInputRouting({}, hid::InputLayerId::None);
    EXPECT_FALSE(manager.PointerIn({0, 0, 800, 800}));
    Key(true);
    EXPECT_TRUE(Buttons(Frame(), 0));
}
