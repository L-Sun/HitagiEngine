#include "test_macros.hpp"
import interop.gtest;
import hid;

using namespace hitagi::hid;

TEST(InputRouterTest, EmptyAndSingleGameplayLayer) {
    InputState  input;
    InputRouter router;
    const auto  empty = router.Resolve(input);
    EXPECT_EQ(empty.pointer_owner, InputLayerId::None);
    EXPECT_EQ(empty.keyboard_owner, InputLayerId::None);
    EXPECT_EQ(empty.text_input_owner, InputLayerId::None);
    EXPECT_FALSE(empty.relative_mouse);
    const auto gameplay = router.Push({.pointer = true, .keyboard = true, .relative_mouse = true});
    const auto state    = router.Resolve(input);
    EXPECT_EQ(state.pointer_owner, gameplay);
    EXPECT_EQ(state.keyboard_owner, gameplay);
    EXPECT_EQ(state.text_input_owner, InputLayerId::None);
    EXPECT_TRUE(state.relative_mouse);
}

TEST(InputRouterTest, HudHitTestingPassesKeyboardAndSuspendsRelativeCapture) {
    InputState  input;
    InputRouter router;
    const auto  gameplay = router.Push({.pointer = true, .keyboard = true, .relative_mouse = true});
    const auto  hud      = router.Push({.text_input = true});
    EXPECT_EQ(router.Resolve(input).pointer_owner, gameplay);
    EXPECT_TRUE(router.Resolve(input).relative_mouse);
    ASSERT_TRUE(router.Update(hud, {.pointer = true, .text_input = true}));
    const auto hit = router.Resolve(input);
    EXPECT_EQ(hit.pointer_owner, hud);
    EXPECT_EQ(hit.keyboard_owner, gameplay);
    EXPECT_EQ(hit.text_input_owner, hud);
    EXPECT_FALSE(hit.relative_mouse);
    ASSERT_TRUE(router.Update(hud, {.text_input = true}));
    EXPECT_TRUE(router.Resolve(input).relative_mouse);
}

TEST(InputRouterTest, ModalPauseAndDebugOverlayRestoreLowerOwnersAfterPop) {
    InputState  input;
    InputRouter router;
    const auto  gameplay = router.Push({.pointer = true, .keyboard = true, .relative_mouse = true});
    const auto  hud      = router.Push({.text_input = true});
    const auto  pause    = router.Push({.pointer = true, .keyboard = true, .text_input = true, .modal = true});
    const auto  debug    = router.Push({.keyboard = true});
    auto        state    = router.Resolve(input);
    EXPECT_EQ(state.pointer_owner, pause);
    EXPECT_EQ(state.keyboard_owner, debug);
    EXPECT_EQ(state.text_input_owner, pause);
    EXPECT_FALSE(state.relative_mouse);
    ASSERT_TRUE(router.Pop(debug));
    EXPECT_EQ(router.Resolve(input).keyboard_owner, pause);
    ASSERT_TRUE(router.Pop(pause));
    state = router.Resolve(input);
    EXPECT_EQ(state.pointer_owner, gameplay);
    EXPECT_EQ(state.keyboard_owner, gameplay);
    EXPECT_EQ(state.text_input_owner, hud);
    EXPECT_TRUE(state.relative_mouse);
}

TEST(InputRouterTest, ModalWithoutClaimsBlocksAllLowerChannels) {
    InputState  input;
    InputRouter router;
    router.Push({.pointer = true, .keyboard = true, .text_input = true, .relative_mouse = true});
    const auto modal   = router.Push({.modal = true});
    const auto overlay = router.Push({.pointer = true});
    const auto state   = router.Resolve(input);
    EXPECT_EQ(state.pointer_owner, overlay);
    EXPECT_EQ(state.keyboard_owner, InputLayerId::None);
    EXPECT_EQ(state.text_input_owner, InputLayerId::None);
    EXPECT_FALSE(state.relative_mouse);
    ASSERT_TRUE(router.Pop(modal));
    EXPECT_NE(router.Resolve(input).keyboard_owner, InputLayerId::None);
    EXPECT_FALSE(router.Resolve(input).relative_mouse);
}

TEST(InputRouterTest, TextSessionAndEndingFrameSuppressGameplayEvenWithoutTextOwner) {
    InputState  input;
    InputRouter router;
    const auto  gameplay = router.Push({.pointer = true, .keyboard = true, .relative_mouse = true});
    const auto  text     = router.Push({.text_input = true});
    input.SetTextInputSession(42);
    auto state = router.Resolve(input);
    EXPECT_EQ(state.pointer_owner, gameplay);
    EXPECT_EQ(state.text_input_owner, text);
    EXPECT_EQ(state.keyboard_owner, InputLayerId::None);
    EXPECT_FALSE(state.relative_mouse);
    ASSERT_TRUE(router.Pop(text));
    state = router.Resolve(input);
    EXPECT_EQ(state.text_input_owner, InputLayerId::None);
    EXPECT_EQ(state.keyboard_owner, InputLayerId::None);
    EXPECT_FALSE(state.relative_mouse);
    input.SetTextInputSession(0);
    EXPECT_FALSE(router.Resolve(input, true).relative_mouse);
    EXPECT_EQ(router.Resolve(input, true).keyboard_owner, InputLayerId::None);
    EXPECT_TRUE(router.Resolve(input).relative_mouse);
    EXPECT_EQ(router.Resolve(input).keyboard_owner, gameplay);
}

TEST(InputRouterTest, InvalidAndStaleHandlesDoNotChangeStackOrReuseIds) {
    InputState  input;
    InputRouter router;
    EXPECT_FALSE(router.Pop(InputLayerId::None));
    EXPECT_FALSE(router.Update(InputLayerId::None, {.modal = true}));
    EXPECT_FALSE(router.Pop(static_cast<InputLayerId>(999)));
    EXPECT_FALSE(router.Update(static_cast<InputLayerId>(999), {.modal = true}));
    const auto first  = router.Push({.pointer = true});
    const auto second = router.Push({.keyboard = true});
    ASSERT_TRUE(router.Update(first, {.pointer = true, .keyboard = true}));
    EXPECT_EQ(router.Resolve(input).keyboard_owner, second);
    ASSERT_TRUE(router.Pop(first));
    EXPECT_FALSE(router.Pop(first));
    EXPECT_FALSE(router.Update(first, {.modal = true}));
    const auto third = router.Push({.pointer = true});
    EXPECT_NE(third, first);
    EXPECT_NE(third, second);
    EXPECT_EQ(router.Resolve(input).pointer_owner, third);
    EXPECT_EQ(router.Resolve(input).keyboard_owner, second);
}
