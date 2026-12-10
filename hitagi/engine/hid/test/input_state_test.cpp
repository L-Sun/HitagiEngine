#include "test_macros.hpp"
import interop.gtest;
import hid;
import math;

using namespace hitagi::hid;

TEST(InputStateTest, RelativeMouseAccumulatesPerFrameAndRemainsReadableAcrossConsumers) {
    InputState input;
    input.AddRelativeMouseDelta({8.f, -3.f});
    input.AddRelativeMouseDelta({-2.f, 5.f});
    input.UpdatePointerState(700.f, 400.f);
    input.AdvanceFrame();
    const auto first_read  = input.GetRelativeMouseDelta();
    const auto second_read = input.GetRelativeMouseDelta();
    EXPECT_FLOAT_EQ(first_read.x, 6.f);
    EXPECT_FLOAT_EQ(first_read.y, 2.f);
    EXPECT_EQ(second_read, first_read);
    EXPECT_FLOAT_EQ(input.GetFloat(MouseEvent::MOVE_X), 700.f);
    input.AdvanceFrame();
    EXPECT_EQ(input.GetRelativeMouseDelta(), (hitagi::math::vec2f{}));
}

TEST(InputStateTest, FocusResetAndClearDiscardRelativeMouseMotion) {
    InputState input;
    input.AddRelativeMouseDelta({900.f, -700.f});
    input.ResetInputState();
    EXPECT_EQ(input.GetRelativeMouseDelta(), (hitagi::math::vec2f{}));
    input.AddRelativeMouseDelta({2.f, 1.f});
    input.AdvanceFrame();
    EXPECT_FLOAT_EQ(input.GetRelativeMouseDelta().x, 2.f);
    EXPECT_FLOAT_EQ(input.GetRelativeMouseDelta().y, 1.f);
    input.ClearRelativeMouseDelta();
    EXPECT_EQ(input.GetRelativeMouseDelta(), (hitagi::math::vec2f{}));
}

TEST(InputStateTest, QuickTapRetainsBothEdgesForOnePolledFrame) {
    InputState input;
    input.UpdateKeyState(VirtualKeyCode::KEY_R, true);
    input.UpdateKeyState(VirtualKeyCode::KEY_R, false);
    input.AdvanceFrame();
    EXPECT_FALSE(input.GetBool(VirtualKeyCode::KEY_R));
    EXPECT_TRUE(input.GetBoolNew(VirtualKeyCode::KEY_R));
    EXPECT_TRUE(input.GetBoolReleased(VirtualKeyCode::KEY_R));
    EXPECT_EQ(input.GetFloatDelta(VirtualKeyCode::KEY_R), 1.f);
    input.AdvanceFrame();
    EXPECT_FALSE(input.GetBoolNew(VirtualKeyCode::KEY_R));
    EXPECT_FALSE(input.GetBoolReleased(VirtualKeyCode::KEY_R));
}

TEST(InputStateTest, RepeatDoesNotCreateAnotherPressAndFocusLossCancelsEdges) {
    InputState input;
    input.UpdateKeyState(VirtualKeyCode::KEY_R, true);
    input.AdvanceFrame();
    EXPECT_TRUE(input.GetBoolNew(VirtualKeyCode::KEY_R));
    input.UpdateKeyState(VirtualKeyCode::KEY_R, true);
    input.AdvanceFrame();
    EXPECT_TRUE(input.GetBool(VirtualKeyCode::KEY_R));
    EXPECT_FALSE(input.GetBoolNew(VirtualKeyCode::KEY_R));
    input.UpdateKeyState(VirtualKeyCode::KEY_R, false);
    input.ResetInputState();
    EXPECT_FALSE(input.GetBool(VirtualKeyCode::KEY_R));
    EXPECT_FALSE(input.GetBoolNew(VirtualKeyCode::KEY_R));
    EXPECT_FALSE(input.GetBoolReleased(VirtualKeyCode::KEY_R));
}

TEST(InputStateTest, ReleaseAndRepressRetainsBothEdges) {
    InputState input;
    input.UpdateKeyState(VirtualKeyCode::MOUSE_L_BUTTON, true);
    input.AdvanceFrame();
    input.UpdateKeyState(VirtualKeyCode::MOUSE_L_BUTTON, false);
    input.UpdateKeyState(VirtualKeyCode::MOUSE_L_BUTTON, true);
    input.AdvanceFrame();
    EXPECT_TRUE(input.GetBool(VirtualKeyCode::MOUSE_L_BUTTON));
    EXPECT_TRUE(input.GetBoolNew(VirtualKeyCode::MOUSE_L_BUTTON));
    EXPECT_TRUE(input.GetBoolReleased(VirtualKeyCode::MOUSE_L_BUTTON));
}
