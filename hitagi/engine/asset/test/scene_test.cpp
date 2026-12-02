#include "test_macros.hpp"
import interop.gtest;

import std;
import asset;
import core;
import ecs;
import math;
import render;

using namespace hitagi;
using namespace hitagi::asset;

namespace scene_test {
// Fail a large component string copy, then allow rollback to proceed normally.
// MSVC debug container proxies allocate even in noexcept default constructors;
// they are not recoverable component-construction failure points.
class FailingResource final : public std::pmr::memory_resource {
public:
    bool fail_component_copy = false;

private:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override {
        if (fail_component_copy && bytes >= 1024) {
            fail_component_copy = false;
            throw std::bad_alloc();
        }
        return upstream->allocate(bytes, alignment);
    }
    void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) override {
        upstream->deallocate(pointer, bytes, alignment);
    }
    bool                       do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }
    std::pmr::memory_resource* upstream = std::pmr::get_default_resource();
};

struct DefaultResourceScope {
    explicit DefaultResourceScope(std::pmr::memory_resource& resource)
        : previous(std::pmr::set_default_resource(&resource)) {}
    ~DefaultResourceScope() { std::pmr::set_default_resource(previous); }
    std::pmr::memory_resource* previous;
};

auto Node(Scene& scene, ecs::Entity parent = {}, std::string_view name = "node") -> ecs::Entity {
    return scene.GetWorld().GetEntityManager().Create(Transform{}, RelationShip(parent), MetaInfo(name));
}

auto MeshResource() -> std::shared_ptr<Mesh> {
    VertexArray::Data                  data;
    const std::array                   positions{math::vec3f(0, 0, 0), math::vec3f(1, 0, 0), math::vec3f(0, 1, 0)};
    const std::array                   joints{math::vec4u(0), math::vec4u(0), math::vec4u(0)};
    const std::array                   weights{math::vec4f(1, 0, 0, 0), math::vec4f(1, 0, 0, 0), math::vec4f(1, 0, 0, 0)};
    const std::array<std::uint16_t, 3> indices{0, 1, 2};
    data[VertexAttribute::Position]    = core::Buffer(std::as_bytes(std::span(positions)));
    data[VertexAttribute::BlendIndex]  = core::Buffer(std::as_bytes(std::span(joints)));
    data[VertexAttribute::BlendWeight] = core::Buffer(std::as_bytes(std::span(weights)));
    return std::make_shared<Mesh>(std::make_shared<VertexArray>(3, std::move(data)),
                                  std::make_shared<IndexArray>(IndexType::UINT16, core::Buffer(std::as_bytes(std::span(indices)))),
                                  std::pmr::vector<Mesh::SubMesh>{{.index_count = 3}});
}
}  // namespace scene_test

TEST(SceneInstantiateTest, HierarchyMultiRootParentAndIndependentChanges) {
    Scene           source, target;
    core::JobSystem jobs{1};
    auto            root              = scene_test::Node(source, {}, "root");
    auto            child             = scene_test::Node(source, root, "child");
    auto            other             = scene_test::Node(source, {}, "other");
    root.Get<Transform>().position.x  = 2;
    child.Get<Transform>().position.x = 3;
    other.Emplace<CameraComponent>(CameraComponent{.aspect = 2});
    other.Emplace<LightComponent>(LightComponent{.intensity = 5});
    source.GetWorld().Update(jobs);
    // Clone current TRS, even if the last source matrix cache is stale.
    root.Get<Transform>().position.x   = 4;
    auto parent                        = scene_test::Node(target);
    parent.Get<Transform>().position.x = 10;
    auto a                             = InstantiateScene(source, target.GetWorld(), parent);
    auto b                             = InstantiateScene(source, target.GetWorld());
    ASSERT_EQ(a.entities.size(), 3u);
    ASSERT_EQ(a.roots.size(), 2u);
    EXPECT_TRUE(std::ranges::contains(a.roots, a.entities.at(root)));
    EXPECT_TRUE(std::ranges::contains(a.roots, a.entities.at(other)));
    auto a_root = a.entities.at(root), a_child = a.entities.at(child);
    EXPECT_EQ(a_root.Get<RelationShip>().parent, parent);
    EXPECT_EQ(a_child.Get<RelationShip>().parent, a_root);
    EXPECT_TRUE(a_root.Get<RelationShip>().GetChildren().empty());
    EXPECT_EQ(a_child.Get<MetaInfo>().name, "child");
    EXPECT_EQ(a.entities.at(other).Get<CameraComponent>().aspect, 2);
    EXPECT_EQ(a.entities.at(other).Get<LightComponent>().intensity, 5);
    target.GetWorld().Update(jobs);
    EXPECT_FLOAT_EQ(a_child.Get<Transform>().world_matrix[0][3], 17);
    EXPECT_FLOAT_EQ(b.entities.at(child).Get<Transform>().world_matrix[0][3], 7);
    EXPECT_TRUE(a_root.Get<RelationShip>().GetChildren().contains(a_child));
    EXPECT_FALSE(a_root.Get<RelationShip>().GetChildren().contains(child));
    a_root.Get<Transform>().position.x = 20;
    a_child.Get<MetaInfo>().name       = "changed";
    a_child.Get<RelationShip>().parent = a.entities.at(other);
    target.GetWorld().Update(jobs);
    EXPECT_FALSE(a_root.Get<RelationShip>().GetChildren().contains(a_child));
    EXPECT_FLOAT_EQ(b.entities.at(root).Get<Transform>().position.x, 4);
    EXPECT_EQ(child.Get<MetaInfo>().name, "child");
    EXPECT_EQ(child.Get<RelationShip>().parent, root);
    EXPECT_TRUE(root.Get<RelationShip>().GetChildren().contains(child));
}

TEST(SceneInstantiateTest, EmptyBareEntitiesAndSameWorld) {
    Scene source, target;
    EXPECT_TRUE(InstantiateScene(source, target.GetWorld()).entities.empty());
    EXPECT_EQ(target.GetWorld().GetEntityManager().NumEntities(), 0u);
    auto bare     = source.GetWorld().GetEntityManager().Create();
    auto root     = scene_test::Node(source);
    auto child    = scene_test::Node(source, root);
    auto instance = InstantiateScene(source, source.GetWorld(), root);
    EXPECT_EQ(source.GetWorld().GetEntityManager().NumEntities(), 6u);
    EXPECT_EQ(instance.entities.size(), 3u);
    EXPECT_EQ(instance.roots.size(), 2u);
    EXPECT_EQ(instance.entities.at(bare).Get<RelationShip>().parent, root);
    EXPECT_EQ(instance.entities.at(child).Get<RelationShip>().parent, instance.entities.at(root));
}

TEST(SceneInstantiateTest, SharedResourcesIndependentPlaybackPoseAndRenderSnapshots) {
    Scene            source, target;
    core::JobSystem  jobs{1};
    auto             actor        = scene_test::Node(source);
    auto             joint        = scene_test::Node(source, actor);
    auto             legacy_joint = scene_test::Node(source, actor);
    auto             body         = scene_test::Node(source, actor);
    const auto       mesh         = scene_test::MeshResource();
    const auto       material     = std::make_shared<Material>();
    const auto       skin         = std::make_shared<Skin>(std::vector{math::mat4f::identity()});
    const std::array slots{JointSlot{.target = 7}};
    const auto       layout = std::make_shared<JointLayout>(slots);
    AnimationTrack   track{.target = 7};
    track.positions.keys = {{.time = 0, .value = math::vec3f(0)}, {.time = 1, .value = math::vec3f(4, 0, 0)}};
    const auto clip      = std::make_shared<AnimationClip>(1, std::vector{track});
    actor.Emplace<AnimationPlayer>(AnimationPlayer{.clip = clip, .playing = false});
    legacy_joint.Emplace<AnimationTarget>(AnimationTarget{.player = actor, .target = 7});
    actor.Emplace<AnimationPose>(JointBinding(layout, std::array{joint}, actor));
    body.Emplace<MeshComponent>(MeshComponent{.mesh = mesh, .material_overrides = {material}});
    body.Emplace<SkinnedMesh>(SkinnedMesh{.skin = skin, .joints = {joint}, .cpu_deformation = true});
    source.GetWorld().Update(jobs);
    ASSERT_TRUE(body.Get<SkinnedMesh>().pose);
    auto a       = InstantiateScene(source, target.GetWorld());
    auto b       = InstantiateScene(source, target.GetWorld());
    auto actor_a = a.entities.at(actor), actor_b = b.entities.at(actor);
    auto body_a = a.entities.at(body), body_b = b.entities.at(body);
    EXPECT_EQ(body_a.Get<MeshComponent>().mesh, mesh);
    EXPECT_EQ(body_b.Get<MeshComponent>().mesh, mesh);
    EXPECT_EQ(body_a.Get<MeshComponent>().material_overrides[0], material);
    EXPECT_EQ(body_b.Get<MeshComponent>().material_overrides[0], material);
    body_a.Get<MeshComponent>().material_overrides.clear();
    EXPECT_EQ(body.Get<MeshComponent>().material_overrides[0], material);
    EXPECT_EQ(body_b.Get<MeshComponent>().material_overrides[0], material);
    EXPECT_EQ(body_a.Get<SkinnedMesh>().skin, skin);
    EXPECT_EQ(body_b.Get<SkinnedMesh>().skin, skin);
    EXPECT_EQ(actor_a.Get<AnimationPlayer>().clip, clip);
    EXPECT_EQ(actor_a.Get<AnimationPose>().binding.GetLayoutPtr(), layout);
    EXPECT_EQ(actor_b.Get<AnimationPose>().binding.GetLayoutPtr(), layout);
    EXPECT_EQ(actor_a.Get<AnimationPose>().binding.GetFrame(), actor_a);
    EXPECT_EQ(actor_a.Get<AnimationPose>().binding.GetEntities()[0], a.entities.at(joint));
    EXPECT_EQ(body_a.Get<SkinnedMesh>().joints[0], a.entities.at(joint));
    EXPECT_EQ(a.entities.at(legacy_joint).Get<AnimationTarget>().player, actor_a);
    EXPECT_FALSE(body_a.Get<SkinnedMesh>().pose);
    EXPECT_FALSE(body_a.Get<SkinnedMesh>().deformed_vertices);
    EXPECT_THROW(render::pbr::RenderDrawItem::FromEntity(body_a), std::logic_error);
    actor_a.Get<AnimationPlayer>().time = .25;
    actor_b.Get<AnimationPlayer>().time = .75;
    actor_a.Get<AnimationPose>().pose   = SamplePose(*clip, .25, *layout, layout->RestPose());
    actor_b.Get<AnimationPose>().pose   = SamplePose(*clip, .75, *layout, layout->RestPose());
    target.GetWorld().Update(jobs);
    const auto draw_a = render::pbr::RenderDrawItem::FromEntity(body_a);
    const auto draw_b = render::pbr::RenderDrawItem::FromEntity(body_b);
    EXPECT_EQ(draw_a.mesh, draw_b.mesh);
    EXPECT_NE(draw_a.skin_pose, draw_b.skin_pose);
    EXPECT_NE(draw_a.deformed_vertices, draw_b.deformed_vertices);
    EXPECT_FLOAT_EQ(draw_a.skin_pose->matrices[0][0][3], 1);
    EXPECT_FLOAT_EQ(draw_b.skin_pose->matrices[0][0][3], 3);
    EXPECT_FLOAT_EQ(draw_a.deformed_vertices->Span<VertexAttribute::Position>()[0].x, 1);
    EXPECT_FLOAT_EQ(draw_b.deformed_vertices->Span<VertexAttribute::Position>()[0].x, 3);
    EXPECT_FLOAT_EQ(a.entities.at(legacy_joint).Get<Transform>().position.x, 1);
    EXPECT_FLOAT_EQ(b.entities.at(legacy_joint).Get<Transform>().position.x, 3);
    actor_a.Get<AnimationPose>().pose[0].position.x = 2;
    target.GetWorld().Update(jobs);
    EXPECT_FLOAT_EQ(body_a.Get<SkinnedMesh>().pose->matrices[0][0][3], 2);
    EXPECT_FLOAT_EQ(body_b.Get<SkinnedMesh>().pose->matrices[0][0][3], 3);
    EXPECT_FLOAT_EQ(draw_a.skin_pose->matrices[0][0][3], 1);
    EXPECT_FLOAT_EQ(draw_a.deformed_vertices->Span<VertexAttribute::Position>()[0].x, 1);
    EXPECT_FLOAT_EQ(actor.Get<AnimationPose>().pose[0].position.x, 0);
    EXPECT_DOUBLE_EQ(actor.Get<AnimationPlayer>().time, 0);
}

TEST(SceneInstantiateTest, RootJointBindingAttachesToParentAndMotionStateIsIndependent) {
    Scene            source, target;
    auto             joint = scene_test::Node(source);
    const std::array slots{JointSlot{.target = 1}};
    const auto       layout = std::make_shared<JointLayout>(slots);
    joint.Emplace<AnimationPose>(JointBinding(layout, std::array{joint}));
    const auto clip       = std::make_shared<AnimationClip>(1, std::vector<AnimationTrack>{});
    const auto definition = std::make_shared<MotionDefinition>(
        std::pmr::vector<MotionState>{{.name = "idle", .clip = clip}}, std::pmr::vector<MotionTransition>{}, "idle");
    joint.Emplace<MotionPlayer>(definition, layout);
    auto parent   = scene_test::Node(target);
    auto instance = InstantiateScene(source, target.GetWorld(), parent);
    auto clone    = instance.entities.at(joint);
    EXPECT_EQ(clone.Get<AnimationPose>().binding.GetFrame(), parent);
    EXPECT_NO_THROW(clone.Get<AnimationPose>().binding.Validate());
    EXPECT_EQ(&clone.Get<MotionPlayer>().Layout(), layout.get());
    clone.Get<MotionPlayer>().Advance(.5);
    EXPECT_DOUBLE_EQ(clone.Get<MotionPlayer>().Time(), .5);
    EXPECT_DOUBLE_EQ(joint.Get<MotionPlayer>().Time(), 0);
}

TEST(SceneInstantiateTest, InvalidParentsReferencesAndCyclesDoNotMutateTarget) {
    Scene      source, target, foreign;
    auto       parent   = scene_test::Node(target);
    auto       external = scene_test::Node(foreign);
    auto       root     = scene_test::Node(source);
    auto       child    = scene_test::Node(source, root);
    const auto count    = target.GetWorld().GetEntityManager().NumEntities();
    const auto reject   = [&] {
        EXPECT_THROW(InstantiateScene(source, target.GetWorld(), parent), std::invalid_argument);
        EXPECT_EQ(target.GetWorld().GetEntityManager().NumEntities(), count);
        EXPECT_TRUE(parent.Get<RelationShip>().GetChildren().empty());
    };
    EXPECT_THROW(InstantiateScene(source, target.GetWorld(), external), std::invalid_argument);
    auto bare = target.GetWorld().GetEntityManager().Create();
    EXPECT_THROW(InstantiateScene(source, target.GetWorld(), bare), std::invalid_argument);
    target.GetWorld().GetEntityManager().Destroy(bare);
    root.Get<RelationShip>().parent = external;
    reject();
    root.Get<RelationShip>().parent = child;
    reject();
    root.Get<RelationShip>().parent = {};
    auto stale                      = scene_test::Node(source);
    root.Get<RelationShip>().parent = stale;
    source.GetWorld().GetEntityManager().Destroy(stale);
    reject();
    root.Get<RelationShip>().parent = {};
    child.Emplace<AnimationTarget>(AnimationTarget{.player = external});
    reject();
    child.Get<AnimationTarget>().player = root;  // Live, but not a player.
    reject();
    child.Remove<AnimationTarget>();
    child.Emplace<SkinnedMesh>(SkinnedMesh{.skin = std::make_shared<Skin>(std::vector{math::mat4f::identity()}), .joints = {external}});
    reject();
    child.Get<SkinnedMesh>().joints = {ecs::Entity{}};
    reject();
    child.Remove<SkinnedMesh>();
    EXPECT_NO_THROW(InstantiateScene(source, target.GetWorld(), parent));
}

TEST(SceneInstantiateTest, InvalidPoseRollsBackAfterComponentConstruction) {
    Scene            source, target, foreign;
    auto             root  = scene_test::Node(source);
    auto             joint = scene_test::Node(source, root);
    const std::array slots{JointSlot{.target = 1}};
    const auto       layout = std::make_shared<JointLayout>(slots);
    root.Emplace<AnimationPose>(JointBinding(layout, std::array{joint}, root));
    root.Get<AnimationPose>().pose.clear();
    EXPECT_THROW(InstantiateScene(source, target.GetWorld()), std::invalid_argument);
    EXPECT_EQ(target.GetWorld().GetEntityManager().NumEntities(), 0u);
    root.Get<AnimationPose>().pose    = layout->RestPose();
    auto foreign_frame                = scene_test::Node(foreign);
    auto foreign_joint                = scene_test::Node(foreign, foreign_frame);
    root.Get<AnimationPose>().binding = JointBinding(layout, std::array{foreign_joint}, foreign_frame);
    EXPECT_THROW(InstantiateScene(source, target.GetWorld()), std::invalid_argument);
    EXPECT_EQ(target.GetWorld().GetEntityManager().NumEntities(), 0u);
    root.Get<AnimationPose>().binding = JointBinding(layout, std::array{joint}, root);
    auto stale_frame                  = root;
    source.GetWorld().GetEntityManager().Destroy(stale_frame);
    EXPECT_THROW(InstantiateScene(source, target.GetWorld()), std::invalid_argument);
    EXPECT_EQ(target.GetWorld().GetEntityManager().NumEntities(), 0u);
}

TEST(SceneInstantiateTest, AllocationFailuresRollBackAndPermitRetry) {
    // Resource outlives Worlds whose copied component allocators may borrow it.
    scene_test::FailingResource resource;
    Scene                       source, target;
    const std::pmr::string      name(1024, 'x');
    auto                        root  = scene_test::Node(source, {}, name);
    auto                        child = scene_test::Node(source, root);
    const std::array            slots{JointSlot{.target = 1}};
    root.Emplace<AnimationPose>(JointBinding(std::make_shared<JointLayout>(slots), std::array{child}, root));
    auto                             parent = scene_test::Node(target);
    scene_test::DefaultResourceScope allocator_scope(resource);
    resource.fail_component_copy = true;
    EXPECT_THROW(InstantiateScene(source, target.GetWorld(), parent), std::bad_alloc);
    EXPECT_FALSE(resource.fail_component_copy);
    resource.fail_component_copy = false;
    EXPECT_EQ(target.GetWorld().GetEntityManager().NumEntities(), 1u);
    EXPECT_TRUE(parent.Get<RelationShip>().GetChildren().empty());
    EXPECT_EQ(root.Get<MetaInfo>().name, name);
    EXPECT_EQ(child.Get<RelationShip>().parent, root);
    EXPECT_EQ(root.Get<AnimationPose>().binding.GetEntities()[0], child);
    const auto instance = InstantiateScene(source, target.GetWorld(), parent);
    EXPECT_EQ(instance.entities.size(), 2u);
}
