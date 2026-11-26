#include "test_macros.hpp"
import interop.gtest;

import std;
import platform;
import core;
import gui;
import hid;

using namespace hitagi;

class PocketGuiManagerTest : public ::testing::Test {
protected:
    core::IOService                         file_io;
    std::unique_ptr<platform::PlatformHost> app = platform::PlatformHost::Create({
        .title    = "PocketJS test",
        .width    = 800,
        .height   = 800,
        .headless = true,
    });
    gui::GuiContext                         manager{*app, file_io};
};

TEST_F(PocketGuiManagerTest, EmptyUntilExplicitLoad) {
    manager.Compose();
    EXPECT_TRUE(manager.GetDrawData().Empty());
}

TEST_F(PocketGuiManagerTest, PostEventRequiresLoadedApp) {
    EXPECT_THROW(manager.PostEvent("{}"), std::logic_error);
}

TEST_F(PocketGuiManagerTest, GameplayPointerOwnershipExcludesGuiHitTesting) {
    app->GetInputState().UpdatePointerState(400.f, 400.f);
    EXPECT_TRUE(manager.PointerIn({0, 0, 960, 540}));
    manager.SetPointerInputEnabled(false);
    EXPECT_FALSE(manager.PointerIn({0, 0, 960, 540}));
    manager.SetPointerInputEnabled(true);
    EXPECT_TRUE(manager.PointerIn({0, 0, 960, 540}));
    app->GetInputState().UpdateKeyState(hid::VirtualKeyCode::MOUSE_L_BUTTON, true);
    manager.SetPointerInputEnabled(false);
    manager.SetPointerInputEnabled(true);
    EXPECT_FALSE(manager.PointerIn({0, 0, 960, 540}));
}
