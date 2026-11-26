#include "test_macros.hpp"
import interop.gtest;
import std;
import gui;
import math;
import hid;

using namespace hitagi;

TEST(UiLayoutTest, RowGapPaddingMarginsPercentAndGrow) {
    gui::LayoutEngine layout;
    const auto        root = layout.Add(gui::no_layout, {.direction = gui::Direction::Row, .padding = gui::Insets::All(10), .gap = 5});
    const auto        a    = layout.Add(root, {.width = gui::Length::Px(50), .height = gui::Length::Px(20), .margin = {.left = 3, .right = 7}});
    const auto        b    = layout.Add(root, {.width = gui::Length::Percent(25), .height = gui::Length::Px(30)});
    const auto        c    = layout.Add(root, {.width = gui::Length::Grow(), .height = gui::Length::Grow()});
    layout.Layout({320, 100});
    EXPECT_FLOAT_EQ(layout.Node(a).rect.x, 13);
    EXPECT_FLOAT_EQ(layout.Node(b).rect.x, 75);
    EXPECT_FLOAT_EQ(layout.Node(b).rect.z, 75);
    EXPECT_NEAR(layout.Node(c).rect.z, 155, .0001f);
    EXPECT_FLOAT_EQ(layout.Node(c).rect.w, 80);
    EXPECT_FLOAT_EQ(layout.Node(c).rect.x, 155);
}

TEST(UiLayoutTest, GrowRedistributesAfterMinMaxAndWeightedAllocation) {
    gui::LayoutEngine layout;
    auto              root = layout.Add(gui::no_layout, {.direction = gui::Direction::Row});
    auto              a    = layout.Add(root, {.width = gui::Length::Grow(), .max_width = 40});
    auto              b    = layout.Add(root, {.width = gui::Length::Grow(2), .min_width = 90});
    auto              c    = layout.Add(root, {.width = gui::Length::Grow()});
    layout.Layout({400, 100});
    EXPECT_NEAR(layout.Node(a).rect.z, 40, .0001f);
    EXPECT_NEAR(layout.Node(b).rect.z, 240, .0001f);
    EXPECT_NEAR(layout.Node(c).rect.z, 120, .0001f);
}

TEST(UiLayoutTest, ColumnFitAlignJustifyAndOverlay) {
    gui::LayoutEngine layout;
    const auto        root   = layout.Add(gui::no_layout, {.align = gui::Align::Center, .justify = gui::Justify::SpaceBetween});
    const auto        column = layout.Add(root, {.padding = gui::Insets::All(5), .gap = 4});
    layout.Add(column, {.width = gui::Length::Px(20), .height = gui::Length::Px(10)});
    layout.Add(column, {.width = gui::Length::Px(30), .height = gui::Length::Px(20)});
    const auto overlay = layout.Add(root, {.direction = gui::Direction::Overlay, .width = gui::Length::Px(60), .height = gui::Length::Px(20)});
    const auto a       = layout.Add(overlay, {.width = gui::Length::Grow(), .height = gui::Length::Grow()});
    const auto b       = layout.Add(overlay, {.width = gui::Length::Px(10), .height = gui::Length::Px(10)});
    layout.Layout({200, 100});
    EXPECT_FLOAT_EQ(layout.Node(column).rect.x, 80);
    EXPECT_FLOAT_EQ(layout.Node(column).rect.z, 40);
    EXPECT_FLOAT_EQ(layout.Node(column).rect.w, 44);
    EXPECT_FLOAT_EQ(layout.Node(overlay).rect.y, 80);
    EXPECT_FLOAT_EQ(layout.Node(a).rect.x, layout.Node(b).rect.x);
    EXPECT_FLOAT_EQ(layout.Node(a).rect.y, layout.Node(b).rect.y);
    EXPECT_FLOAT_EQ(layout.Node(a).rect.z, 60);
    EXPECT_FLOAT_EQ(layout.Node(a).rect.w, 20);
}

TEST(UiLayoutTest, ScrollClampsOffsetAndPropagatesRoundedClip) {
    gui::LayoutEngine layout;
    const auto        root   = layout.Add();
    const auto        scroll = layout.Add(root, {.width = gui::Length::Px(100), .height = gui::Length::Px(50), .scroll = true, .scroll_offset = {0, 500}, .clip_radius = {8, 8, 8, 8}});
    const auto        child  = layout.Add(scroll, {.width = gui::Length::Px(200), .height = gui::Length::Px(150)});
    layout.Layout({300, 200});
    EXPECT_FLOAT_EQ(layout.Node(scroll).content_size.y, 150);
    EXPECT_FLOAT_EQ(layout.Node(scroll).style.scroll_offset.y, 100);
    EXPECT_FLOAT_EQ(layout.Node(child).rect.y, -100);
    EXPECT_FLOAT_EQ(layout.Node(child).clip_rect.z, 100);
    EXPECT_FLOAT_EQ(layout.Node(child).clip_rect.w, 50);
    EXPECT_FLOAT_EQ(layout.Node(child).clip_radius.x, 8);
}

TEST(UiLayoutTest, HudAnchorsUseParentOrViewportWithoutConsumingFlow) {
    gui::LayoutEngine layout;
    const auto        root  = layout.Add(gui::no_layout, {.padding = gui::Insets::All(10)});
    const auto        panel = layout.Add(root, {.width = gui::Length::Px(100), .height = gui::Length::Px(80)});
    const auto        a     = layout.Add(panel, {.width = gui::Length::Px(20), .height = gui::Length::Px(10), .anchor = gui::HudAnchor::BottomRight, .anchor_offset = {-3, -4}});
    const auto        b     = layout.Add(panel, {.width = gui::Length::Px(20), .height = gui::Length::Px(10), .anchor = gui::HudAnchor::Center, .anchor_viewport = true});
    const auto        flow  = layout.Add(panel, {.width = gui::Length::Px(10), .height = gui::Length::Px(10)});
    layout.Layout({400, 200});
    EXPECT_FLOAT_EQ(layout.Node(a).rect.x, 87);
    EXPECT_FLOAT_EQ(layout.Node(a).rect.y, 76);
    EXPECT_FLOAT_EQ(layout.Node(b).rect.x, 190);
    EXPECT_FLOAT_EQ(layout.Node(b).rect.y, 95);
    EXPECT_FLOAT_EQ(layout.Node(flow).rect.y, 10);
}

TEST(UiLayoutTest, ArenaReusesStorageAndHasNoHeapFallback) {
    gui::LayoutEngine layout(2);
    const auto        root    = layout.Add();
    const auto*       address = &layout.Node(root);
    layout.Add(root);
    EXPECT_THROW(layout.Add(root), std::bad_alloc);
    for (int i = 0; i < 10; ++i) {
        layout.BeginFrame();
        EXPECT_EQ(&layout.Node(layout.Add()), address);
        layout.Add(0);
        layout.Layout({100, 100});
    }
}

TEST(UiMotionTest, DeterministicFloatVectorColorAndPruning) {
    gui::MotionBank a, b;
    const auto      step = [](gui::MotionBank& bank, float target, float dt) {
        bank.Animate<float>("float", target);
        bank.Animate<math::vec2f>("vector", {target, -target});
        bank.Animate<math::Color>("color", {target, .5f, 1, 1});
        bank.Step(dt);
    };
    step(a, 0, 0);
    step(b, 0, 0);
    for (const float dt : {.016f, .02f, .001f, .1f, .033f}) {
        step(a, 1, dt);
        step(b, 1, dt);
        EXPECT_EQ(a.Value<float>("float"), b.Value<float>("float"));
        EXPECT_EQ(a.Value<math::vec2f>("vector").y, b.Value<math::vec2f>("vector").y);
        EXPECT_EQ(a.Value<math::Color>("color").r, b.Value<math::Color>("color").r);
    }
    EXPECT_GT(a.Value<float>("float"), 0);
    EXPECT_LT(a.Value<float>("float"), 1);
    a.Animate<float>("float", 1);
    a.Step(.1f);
    EXPECT_EQ(a.Size(), 1u);
    a.Step(.1f);
    EXPECT_EQ(a.Size(), 0u);
}

TEST(UiMotionTest, AnalyticSpringsAndEasingReachExpectedValues) {
    gui::Motion linear{.options = {.kind = gui::MotionKind::Linear, .duration = 1}};
    linear.Retarget(4, {.kind = gui::MotionKind::Linear, .duration = 1});
    linear.Step(.25f);
    EXPECT_FLOAT_EQ(linear.value, 1);
    gui::Motion cubic;
    cubic.Retarget(8, {.kind = gui::MotionKind::EaseOutCubic, .duration = 1});
    cubic.Step(.5f);
    EXPECT_FLOAT_EQ(cubic.value, 7);
    for (const float damping : {4.f, 20.f, 30.f}) {
        gui::Motion whole, split;
        whole.Retarget(1, {.stiffness = 100, .damping = damping});
        split.Retarget(1, {.stiffness = 100, .damping = damping});
        whole.Step(.5f);
        split.Step(.25f);
        split.Step(.25f);
        EXPECT_NEAR(whole.value, split.value, .000001f);
        whole.Step(100);
        EXPECT_NEAR(whole.value, 1, .00001f);
    }
    EXPECT_THROW(linear.Step(-1), std::invalid_argument);
}

TEST(UiTextEditTest, UnicodeCursorSelectionDeletionAndCancellation) {
    gui::TextEditState edit;
    edit.Begin("A中😀B");
    edit.Key(hid::VirtualKeyCode::KEY_LEFT);
    EXPECT_EQ(edit.cursor, 8u);
    edit.Key(hid::VirtualKeyCode::KEY_BACKSPACE);
    EXPECT_EQ(edit.text, "A中B");
    EXPECT_EQ(edit.cursor, 4u);
    edit.Key(hid::VirtualKeyCode::KEY_HOME);
    edit.Key(hid::VirtualKeyCode::KEY_RIGHT, true);
    EXPECT_TRUE(edit.Replace("你"));
    EXPECT_EQ(edit.text, "你中B");
    edit.Key(hid::VirtualKeyCode::KEY_DELETE);
    EXPECT_EQ(edit.text, "你B");
    const auto cancel = edit.Key(hid::VirtualKeyCode::KEY_ESCAPE);
    EXPECT_TRUE(cancel.cancelled);
    EXPECT_EQ(edit.text, "A中😀B");
    edit.Key(hid::VirtualKeyCode::KEY_A, false, true);
    edit.Replace("new\nline\r\t");
    EXPECT_EQ(edit.text, "newline");
    EXPECT_TRUE(edit.Key(hid::VirtualKeyCode::KEY_ENTER).submitted);
}

TEST(UiTextEditTest, NativeImePreeditUtf16CaretCommitEndAndBlur) {
    gui::TextEditState edit;
    edit.Begin("before");
    edit.SelectAll();
    edit.Handle({.kind = hid::TextInputEvent::Kind::Start});
    edit.Handle({.kind = hid::TextInputEvent::Kind::Update, .text = u"😀中", .caret = 2});
    EXPECT_EQ(edit.preedit, "😀中");
    EXPECT_EQ(edit.preedit_cursor, 4u);
    EXPECT_EQ(edit.text, "before");
    edit.Key(hid::VirtualKeyCode::KEY_BACKSPACE);
    EXPECT_EQ(edit.text, "before");
    edit.Handle({.kind = hid::TextInputEvent::Kind::Update, .text = u"😀中", .caret = 1});
    EXPECT_EQ(edit.preedit_cursor, 0u);
    edit.Handle({.kind = hid::TextInputEvent::Kind::End});
    EXPECT_TRUE(edit.preedit.empty());
    EXPECT_EQ(edit.text, "before");
    EXPECT_TRUE(edit.Handle({.kind = hid::TextInputEvent::Kind::Commit, .text = u"你好"}).changed);
    EXPECT_EQ(edit.text, "你好");
    edit.Handle({.kind = hid::TextInputEvent::Kind::Start});
    EXPECT_FALSE(edit.Key(hid::VirtualKeyCode::KEY_ESCAPE).cancelled);
    EXPECT_FALSE(edit.composing);
    EXPECT_TRUE(edit.Handle({.kind = hid::TextInputEvent::Kind::Blur}).blurred);
}

TEST(UiIdTest, FnvAndScopedIntegerIdentities) {
    EXPECT_EQ(gui::UiId("hello").value, 0xa430d84680aabd0bull);
    gui::UiIdStack ids;
    const auto     top = ids.Get("button");
    ids.Push("panel");
    const auto nested = ids.Get("button");
    EXPECT_NE(top, nested);
    ids.Push(1);
    EXPECT_NE(nested, ids.Get("button"));
    ids.Pop();
    EXPECT_EQ(nested, ids.Get("button"));
    ids.Pop();
    EXPECT_EQ(top, ids.Get("button"));
    ids.Push("ab");
    const auto combined = ids.Get("c");
    ids.Pop();
    ids.Push("a");
    EXPECT_NE(combined, ids.Get("bc"));
}

TEST(UiLayoutTest, OverlayAlignmentAndMinMaxHeight) {
    gui::LayoutEngine layout;
    const auto        root = layout.Add(gui::no_layout, {.direction = gui::Direction::Overlay, .align = gui::Align::End, .justify = gui::Justify::Center});
    const auto        item = layout.Add(root, {.width = gui::Length::Px(20), .height = gui::Length::Px(150), .min_height = 10, .max_height = 40});
    layout.Layout({100, 100});
    EXPECT_FLOAT_EQ(layout.Node(item).rect.x, 80);
    EXPECT_FLOAT_EQ(layout.Node(item).rect.y, 30);
    EXPECT_FLOAT_EQ(layout.Node(item).rect.w, 40);
}

TEST(UiLayoutTest, NestedScrollKeepsInheritedRadiiAndIntersectsClips) {
    gui::LayoutEngine layout;
    const auto        root  = layout.Add();
    const auto        outer = layout.Add(root, {.width = gui::Length::Px(100), .height = gui::Length::Px(50), .scroll = true, .clip_radius = {9, 9, 9, 9}});
    const auto        inner = layout.Add(outer, {.width = gui::Length::Px(100), .height = gui::Length::Px(50), .scroll = true});
    const auto        child = layout.Add(inner, {.width = gui::Length::Px(150), .height = gui::Length::Px(150)});
    layout.Layout({200, 200});
    EXPECT_FLOAT_EQ(layout.Node(child).clip_radius.x, 9);
    EXPECT_FLOAT_EQ(layout.Node(child).clip_rect.z, 100);
    EXPECT_FLOAT_EQ(layout.Node(child).clip_rect.w, 50);
}
