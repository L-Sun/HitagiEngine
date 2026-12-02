#include "interop/gtest_macros.hpp"
import std;
import interop.gtest;
import engine;
import editor;
using namespace hitagi;
using namespace hitagi::asset;
TEST(CookedMotionTest, RoundTripPreservesSharedClipsEdgesAndMarkers) {
    core::Runtime  runtime;
    AssetService   assets(runtime.IO(), runtime.Jobs());
    AnimationTrack track{.target = 7};
    track.positions.keys  = {{0, {0, 0, 0}}, {2, {0, 0, 4}}};
    auto             clip = std::make_shared<AnimationClip>(2, std::vector{track}, "stride");
    MotionDefinition definition({{.name = "walk", .clip = clip, .looping = true, .root_target = 7, .events = {{.name = "foot", .time = .2, .duration = .4}}},
                                 {.name = "end", .clip = clip, .next = "walk"}},
                                {{.from = "walk", .to = "end", .blend = .3}}, "walk", "duelist");
    auto             bytes    = CookEditorMotion(definition);
    auto             restored = assets.LoadCookedMotion(bytes.Span<const std::byte>());
    EXPECT_EQ(restored->States().size(), 2);
    EXPECT_EQ(restored->State("walk").clip, restored->State("end").clip);
    EXPECT_EQ(restored->State("end").next, "walk");
    EXPECT_DOUBLE_EQ(restored->Transitions()[0].blend, .3);
    EXPECT_DOUBLE_EQ(restored->State("walk").events[0].duration, .4);
    EXPECT_EQ(restored->State("walk").root_target, 7);
    for (std::size_t size : {std::size_t(0), sizeof(CookedFileHeader) - 1, bytes.GetDataSize() - 1})
        EXPECT_THROW(assets.LoadCookedMotion(bytes.Span<const std::byte>().first(size)), std::exception);
    auto header = reinterpret_cast<CookedFileHeader*>(bytes.GetData());
    --header->version;
    EXPECT_THROW(assets.LoadCookedMotion(bytes.Span<const std::byte>()), std::runtime_error);
}
TEST(CookedMotionTest, ClipSlicingPreservesSparseChannelsAndBoundaryInterpolation) {
    AnimationTrack track{.target = 2};
    track.positions.keys = {{0, {0, 0, 0}}, {2, {0, 0, 4}}};
    AnimationClip source(2, {track});
    auto          clip = SliceAnimationClip(source, .25, 1.75, "slice");
    EXPECT_DOUBLE_EQ(clip->GetDuration(), 1.5);
    EXPECT_FLOAT_EQ(clip->GetTracks()[0].positions.keys.front().value.z, .5);
    EXPECT_FLOAT_EQ(clip->GetTracks()[0].positions.keys.back().value.z, 3.5);
    EXPECT_TRUE(clip->GetTracks()[0].rotations.keys.empty());
    EXPECT_THROW(SliceAnimationClip(source, 1, 3, "bad"), std::invalid_argument);
    track.positions.interpolation = AnimationInterpolation::Step;
    track.positions.keys.insert(track.positions.keys.begin() + 1, {1, {2, 0, 0}});
    AnimationClip stepped(2, {track});
    const auto    step_slice = SliceAnimationClip(stepped, .25, 1.75, "step");
    EXPECT_EQ(step_slice->GetTracks()[0].positions.interpolation, AnimationInterpolation::Step);
    EXPECT_EQ(SampleAnimationTrack(step_slice->GetTracks()[0], .74, {}).position, math::vec3f(0));
    EXPECT_EQ(SampleAnimationTrack(step_slice->GetTracks()[0], .75, {}).position, math::vec3f(2, 0, 0));
    MotionDefinition invalid({{.name = "root", .clip = step_slice, .root_target = kCookedInvalidIndex}}, {}, "root");
    EXPECT_THROW(CookEditorMotion(invalid), std::invalid_argument);
}
TEST(CookedMotionTest, RejectsCorruptReferencesAndSemanticRecords) {
    core::Runtime    runtime;
    AssetService     assets(runtime.IO(), runtime.Jobs());
    auto             clip = std::make_shared<AnimationClip>(1, std::vector<AnimationTrack>{});
    MotionDefinition definition({{.name = "idle", .clip = clip, .events = {{.name = "mark", .time = .5}}}}, {}, "idle");
    const auto       corrupt = [&](auto change) {
        auto             bytes = CookEditorMotion(definition);
        CookedFileHeader header;
        std::memcpy(&header, bytes.GetData(), sizeof(header));
        MotionRecord root;
        std::memcpy(&root, bytes.GetData() + header.meta.offset + header.root_offset, sizeof(root));
        MotionStateRecord state;
        std::memcpy(&state, bytes.GetData() + header.meta.offset + root.states.offset, sizeof(state));
        change(state);
        std::memcpy(bytes.GetData() + header.meta.offset + root.states.offset, &state, sizeof(state));
        EXPECT_THROW(assets.LoadCookedMotion(bytes.Span<const std::byte>()), std::exception);
    };
    corrupt([](auto& state) { state.clip = 100; });
    corrupt([](auto& state) { state.looping = 2; });
    corrupt([](auto& state) { state.reserved = 1; });
    corrupt([](auto& state) { state.blend = -1; });
    corrupt([](auto& state) { state.events.count = std::numeric_limits<std::uint64_t>::max(); });
    corrupt([](auto& state) { state.name.offset = std::numeric_limits<std::uint32_t>::max(); });
}
