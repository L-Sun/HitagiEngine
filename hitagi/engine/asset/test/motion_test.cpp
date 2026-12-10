#include "test_macros.hpp"
import interop.gtest;
import std;
import asset;
import math;
import core;
import ecs;
using namespace hitagi;
using namespace hitagi::asset;
namespace motion_test {
auto Layout() -> std::shared_ptr<const JointLayout> {
    const std::array slots{JointSlot{.target = 0}, JointSlot{.target = 1, .parent = 0}};
    return std::make_shared<JointLayout>(slots);
}
auto Clip(float distance, float hand) -> std::shared_ptr<AnimationClip> {
    AnimationTrack root{.target = 0}, arm{.target = 1};
    root.positions.keys = {{0, {0, 0, 0}}, {1, {0, 0, distance}}};
    arm.positions.keys  = {{0, {hand, 0, 0}}, {1, {hand + 1, 0, 0}}};
    return std::make_shared<AnimationClip>(1, std::vector{root, arm});
}
auto Definition() -> std::shared_ptr<MotionDefinition> {
    std::pmr::vector<MotionState> states{
        {.name = "walk", .clip = Clip(2, 0), .looping = true, .root_target = 0, .events = {{.name = "start", .time = 0}, {.name = "foot", .time = .25, .duration = .5}}},
        {.name = "hit", .clip = Clip(0, 3), .next = "idle", .blend = .2},
        {.name = "idle", .clip = Clip(0, 0), .looping = true}};
    std::pmr::vector<MotionTransition> edges{{.to = "hit", .blend = .2}, {.to = "walk", .blend = .1}};
    return std::make_shared<MotionDefinition>(std::move(states), std::move(edges), "walk");
}
auto Advance(MotionPlayer& p, double seconds) -> math::mat4f {
    auto root = math::mat4f::identity();
    for (unsigned guard = 0; seconds > 1e-10 && guard < 10000; ++guard) {
        const auto step = p.Advance(seconds);
        root            = root * step.root_motion;
        seconds -= step.elapsed;
    }
    EXPECT_LT(seconds, 1e-9);
    return root;
}
}  // namespace motion_test
TEST(MotionTest, BoundariesEntryIntervalsAndLoops) {
    MotionPlayer p(motion_test::Definition(), motion_test::Layout());
    auto         step = p.Advance(5);
    ASSERT_EQ(step.events.size(), 1);
    EXPECT_EQ(step.elapsed, 0);
    EXPECT_EQ(step.events[0].name, "start");
    step = p.Advance(5);
    EXPECT_DOUBLE_EQ(step.elapsed, .25);
    ASSERT_EQ(step.events.size(), 1);
    EXPECT_EQ(step.events[0].phase, MotionEventPhase::Begin);
    step = p.Advance(5);
    EXPECT_DOUBLE_EQ(step.elapsed, .5);
    EXPECT_EQ(step.events[0].phase, MotionEventPhase::End);
    step = p.Advance(5);
    EXPECT_DOUBLE_EQ(step.elapsed, .25);
    step = p.Advance(5);
    ASSERT_EQ(step.events.size(), 1);
    EXPECT_EQ(step.events[0].cycle, 1);
}
TEST(MotionTest, InterruptedBlendStartsAtCurrentPoseAndCancelsWindow) {
    MotionPlayer p(motion_test::Definition(), motion_test::Layout());
    motion_test::Advance(p, .4);
    auto before = p.Sample();
    ASSERT_TRUE(p.Request("hit"));
    EXPECT_LT((before[1].position - p.Sample()[1].position).norm(), 1e-6);
    auto step = p.Advance(.1);
    ASSERT_EQ(step.events.size(), 1);
    EXPECT_EQ(step.events[0].phase, MotionEventPhase::Cancel);
    motion_test::Advance(p, .1);
    before = p.Sample();
    ASSERT_TRUE(p.Request("walk"));
    EXPECT_LT((before[1].position - p.Sample()[1].position).norm(), 1e-6);
}
TEST(MotionTest, RootMotionIsAppliedOnceAndFrameRatesAgree) {
    const auto   definition = motion_test::Definition();
    const auto   layout     = motion_test::Layout();
    MotionPlayer a(definition, layout), b(definition, layout);
    const auto   root  = motion_test::Advance(a, 2.3);
    auto         small = math::mat4f::identity();
    for (int i = 0; i < 230; ++i) small = small * motion_test::Advance(b, .01);
    EXPECT_NEAR((root * math::vec4f(0, 0, 0, 1)).z, 4.6, 1e-5);
    EXPECT_NEAR((small * math::vec4f(0, 0, 0, 1)).z, 4.6, 1e-4);
    EXPECT_EQ(a.Sample()[0].position, math::vec3f(0));
}
TEST(MotionTest, PreviewPauseAndInstancesHaveNoSideEffects) {
    const auto   definition = motion_test::Definition();
    const auto   layout     = motion_test::Layout();
    MotionPlayer a(definition, layout), b(definition, layout);
    motion_test::Advance(a, .4);
    const auto ghost = SampleMotionPose(definition->State("walk"), .8, *layout);
    EXPECT_EQ(a.Time(), .4);
    EXPECT_EQ(b.Time(), 0);
    a.playing = false;
    EXPECT_TRUE(a.Advance(3).events.empty());
    EXPECT_EQ(a.Time(), .4);
    a.playing = true;
    ASSERT_TRUE(a.Request("hit"));
    motion_test::Advance(a, 1.5);
    EXPECT_EQ(a.State().name, "idle");
    a.Reset();
    EXPECT_EQ(a.Time(), 0);
    EXPECT_EQ(a.State().name, "walk");
}
TEST(MotionTest, RejectsInvalidDefinitionsAndUnboundClips) {
    EXPECT_THROW(MotionDefinition({}, {}, "idle"), std::invalid_argument);
    auto states = std::pmr::vector<MotionState>{{.name = "a", .clip = motion_test::Clip(0, 0), .next = "missing"}};
    EXPECT_THROW(MotionDefinition(states, {}, "a"), std::invalid_argument);
    states[0].next.clear();
    states[0].events = {{.name = "outside", .time = .9, .duration = .2}};
    EXPECT_THROW(MotionDefinition(states, {}, "a"), std::invalid_argument);
    const std::array slots{JointSlot{.target = 5}};
    EXPECT_THROW(MotionPlayer(motion_test::Definition(), std::make_shared<JointLayout>(slots)), std::invalid_argument);
}
TEST(MotionTest, BoundaryQueriesAndPausedHostClock) {
    MotionPlayer p(motion_test::Definition(), motion_test::Layout());
    EXPECT_EQ(p.TimeToBoundary(), 0);
    p.Advance(0);
    EXPECT_EQ(p.TimeToBoundary(), .25);
    p.Advance(.25);
    EXPECT_EQ(p.TimeToBoundary(), .5);
    p.Request("hit");
    EXPECT_EQ(p.TimeToBoundary(), 0);
    p.playing = false;
    EXPECT_TRUE(std::isinf(p.TimeToBoundary()));
    EXPECT_EQ(p.Advance(.1).elapsed, .1);
    p.playing = true;
    auto step = p.Advance(0);
    ASSERT_EQ(step.events.size(), 1);
    EXPECT_EQ(step.events[0].phase, MotionEventPhase::Cancel);
    EXPECT_EQ(p.TimeToBoundary(), 1);
    EXPECT_THROW(p.Advance(-1), std::invalid_argument);
    EXPECT_THROW(p.Advance(std::numeric_limits<double>::infinity()), std::invalid_argument);
}
TEST(MotionTest, CrossfadeAdvancesOutgoingClip) {
    MotionPlayer p(motion_test::Definition(), motion_test::Layout());
    motion_test::Advance(p, .1);
    ASSERT_TRUE(p.Request("hit"));
    motion_test::Advance(p, .1);
    // Halfway through a .2 second fade: outgoing hand .2, incoming 3.1.
    EXPECT_NEAR(p.Sample()[1].position.x, 1.65f, 1e-5);
}
TEST(MotionTest, RepeatedEventNamesHaveIndependentMarkerIdentity) {
    std::pmr::vector<MotionState> states{{.name = "a", .clip = motion_test::Clip(0, 0), .looping = true, .events = {{.name = "foot", .time = 0, .duration = .6}, {.name = "foot", .time = .2, .duration = .6}}}};
    auto                          definition = std::make_shared<MotionDefinition>(std::move(states), std::pmr::vector<MotionTransition>{{.to = "a", .blend = 0}}, "a");
    MotionPlayer                  p(definition, motion_test::Layout());
    auto                          first  = p.Advance(1);
    auto                          second = p.Advance(1);
    ASSERT_EQ(first.events.size(), 1);
    ASSERT_EQ(second.events.size(), 1);
    EXPECT_NE(first.events[0].marker, second.events[0].marker);
    p.Request("a", true);
    auto interrupted = p.Advance(0);
    ASSERT_EQ(interrupted.events.size(), 3);
    EXPECT_EQ(interrupted.events[0].phase, MotionEventPhase::Cancel);
    EXPECT_EQ(interrupted.events[1].phase, MotionEventPhase::Cancel);
    EXPECT_EQ(interrupted.events[2].phase, MotionEventPhase::Begin);
    EXPECT_NE(interrupted.events[0].playback, interrupted.events[2].playback);
}
TEST(MotionTest, ECSPublishesPoseWithoutAdvancingHostClock) {
    core::Runtime               runtime({.worker_count = 2, .log_level = "warn"});
    Scene                       scene;
    auto&                       world = scene.GetWorld();
    core::PluginSet<ecs::World> plugins;
    plugins.Add(world, MotionPlugin{});
    const auto       layout   = motion_test::Layout();
    auto&            entities = world.GetEntityManager();
    auto             actor    = entities.Create(Transform{}, RelationShip{});
    auto             root     = entities.Create(Transform{}, RelationShip(actor));
    auto             hand     = entities.Create(Transform{}, RelationShip(root));
    const std::array joints{root, hand};
    actor.Emplace<AnimationPose>(JointBinding(layout, joints, actor));
    actor.Emplace<MotionPlayer>(motion_test::Definition(), layout);
    motion_test::Advance(actor.Get<MotionPlayer>(), .4);
    world.Update(runtime.Jobs(), 1);
    EXPECT_DOUBLE_EQ(actor.Get<MotionPlayer>().Time(), .4);
    EXPECT_NEAR(hand.Get<Transform>().position.x, .4, 1e-5);
    EXPECT_EQ(root.Get<Transform>().position, math::vec3f(0));
    actor.Get<AnimationPose>().binding = JointBinding(motion_test::Layout(), joints, actor);
    EXPECT_THROW(world.Update(runtime.Jobs(), 1), std::invalid_argument);
}
TEST(MotionTest, HostOrdersRigAfterMotionBeforeTransformPublication) {
    core::Runtime               runtime({.worker_count = 2, .log_level = "warn"});
    ecs::World                  world("motion-and-rig", [](ecs::Schedule& schedule) { schedule.SetOrder("sample_motion_poses", "solve_rigs"); });
    core::PluginSet<ecs::World> plugins;
    plugins.Add(world, ScenePlugin{});
    plugins.Add(world, MotionPlugin{});
    plugins.Add(world, RigPlugin{});
    auto             layout   = motion_test::Layout();
    auto&            entities = world.GetEntityManager();
    auto             actor    = entities.Create(Transform{}, RelationShip{});
    auto             root     = entities.Create(Transform{}, RelationShip(actor));
    auto             hand     = entities.Create(Transform{}, RelationShip(root));
    const std::array joints{root, hand};
    actor.Emplace<AnimationPose>(JointBinding(layout, joints, actor));
    actor.Emplace<MotionPlayer>(motion_test::Definition(), layout);
    RigDesc desc;
    desc.controls    = {{.id = {1}}};
    desc.constraints = {{.id = {1}, .operation = AimConstraint{.joint = {0}, .local_aim_axis = {1, 0, 0}, .target = RigControlId{1}}}};
    actor.Emplace<RigInstance>(std::make_shared<RigDefinition>(layout, desc));
    actor.Get<RigInstance>().SetControl({1}, {.model_transform = {.position = {0, 1, 0}}, .valid = true});
    motion_test::Advance(actor.Get<MotionPlayer>(), .4);
    world.Update(runtime.Jobs(), 1);
    math::vec3f position = (hand.Get<Transform>().world_matrix * math::vec4f(0, 0, 0, 1)).xyz;
    EXPECT_LT((position - math::vec3f(0, .4f, 0)).norm(), 1e-5);
    actor.Get<RigInstance>().enabled = false;
    world.Update(runtime.Jobs(), 1);
    position = (hand.Get<Transform>().world_matrix * math::vec4f(0, 0, 0, 1)).xyz;
    EXPECT_LT((position - math::vec3f(.4f, 0, 0)).norm(), 1e-5);
}
TEST(MotionTest, RotatingRootLoopsComposeInAuthoredLocalBasis) {
    const auto       rotation = [](float angle) { return math::axis_angle_to_quaternion(math::vec3f(0, 1, 0), angle); };
    const std::array slots{JointSlot{.target = 9, .rest = {.position = {3, 0, 1}, .rotation = rotation(.7f)}}};
    auto             layout = std::make_shared<JointLayout>(slots);
    AnimationTrack   root{.target = 9};
    root.positions.keys     = {{0, {4, 0, 2}}, {1, {5, 0, 4}}};
    root.rotations.keys     = {{0, rotation(.3f)}, {1, rotation(1.2f)}};
    auto         clip       = std::make_shared<AnimationClip>(1, std::vector{root});
    auto         definition = std::make_shared<MotionDefinition>(std::pmr::vector<MotionState>{{.name = "turn", .clip = clip, .looping = true, .root_target = 9}}, std::pmr::vector<MotionTransition>{}, "turn");
    MotionPlayer player(definition, layout);
    auto         accumulated = math::mat4f::identity();
    for (unsigned i = 0; i < 225; ++i) accumulated = accumulated * motion_test::Advance(player, .01);
    const auto start    = math::translate(math::vec3f(4, 0, 2)) * math::rotate(rotation(.3f));
    const auto end      = math::translate(math::vec3f(5, 0, 4)) * math::rotate(rotation(1.2f));
    const auto quarter  = math::translate(math::vec3f(4.25f, 0, 2.5f)) * math::rotate(rotation(.525f));
    const auto cycle    = math::inverse(start) * end;
    const auto expected = cycle * cycle * math::inverse(start) * quarter;
    const auto seek     = SampleMotionRoot(definition->State("turn"), 2.25, *layout);
    for (unsigned r = 0; r < 4; ++r)
        for (unsigned c = 0; c < 4; ++c) {
            EXPECT_NEAR(accumulated[r][c], expected[r][c], 2e-4);
            EXPECT_NEAR(seek[r][c], expected[r][c], 1e-5);
        }
    EXPECT_EQ(player.Sample()[0].position, slots[0].rest.position);
    EXPECT_EQ(player.Sample()[0].rotation, slots[0].rest.rotation);
}

TEST(MotionTest, EvaluatedRigPoseCanEnterAuthoredActionWithoutPop) {
    auto         layout = motion_test::Layout();
    MotionPlayer player(motion_test::Definition(), layout);
    auto         rig = player.Sample();
    rig[1].position  = {4, 2, 1};
    ASSERT_TRUE(player.RequestFromPose("hit", rig));
    EXPECT_LT((player.Sample()[1].position - rig[1].position).norm(), 1e-6f);
    motion_test::Advance(player, .1);
    EXPECT_GT(player.Sample()[1].position.y, 0);
    motion_test::Advance(player, .2);
    EXPECT_NEAR(player.Sample()[1].position.y, 0, 1e-6f);
}

TEST(MotionTest, SpecificTransitionOverridesWildcardAndCompletionEmitsEntry) {
    std::pmr::vector<MotionState> states{
        {.name = "a", .clip = motion_test::Clip(0, 0), .next = "b", .blend = 0},
        {.name = "b", .clip = motion_test::Clip(0, 2), .next = "c", .blend = 0, .events = {{.name = "enter_b", .time = 0}}},
        {.name = "c", .clip = motion_test::Clip(0, 4), .looping = true},
    };
    std::pmr::vector<MotionTransition> edges{
        {.from = "", .to = "c", .blend = .5},
        {.from = "a", .to = "c", .blend = .1},
    };
    auto definition = std::make_shared<MotionDefinition>(std::move(states), std::move(edges), "a");
    ASSERT_TRUE(definition->FindStateIndex("a").has_value());
    EXPECT_FALSE(definition->FindStateIndex("missing").has_value());
    EXPECT_DOUBLE_EQ(definition->FindTransitionBlend(*definition->FindStateIndex("a"), *definition->FindStateIndex("c")).value(), .1);
    EXPECT_DOUBLE_EQ(definition->FindTransitionBlend(*definition->FindStateIndex("b"), *definition->FindStateIndex("c")).value(), .5);

    MotionPlayer player(definition, motion_test::Layout());
    EXPECT_FALSE(player.Request("missing"));
    auto step = player.Advance(1.0);
    EXPECT_DOUBLE_EQ(step.elapsed, 1.0);
    EXPECT_EQ(player.State().name, "a");
    step = player.Advance(.5);
    EXPECT_DOUBLE_EQ(step.elapsed, 0.0);
    EXPECT_EQ(player.State().name, "b");
    ASSERT_EQ(step.events.size(), 1u);
    EXPECT_EQ(step.events[0].name, "enter_b");
    EXPECT_EQ(step.events[0].phase, MotionEventPhase::Point);
}
