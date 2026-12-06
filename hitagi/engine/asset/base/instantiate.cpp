export module asset.base:instantiate;
import std;
import ecs;
import :scene;
import :transform;
import :mesh;
import :camera;
import :light;
import :skin;
import :animation;
import :pose;
import :motion;
import :extension;

export namespace hitagi::asset {

struct SceneInstance {
    std::pmr::unordered_map<ecs::Entity, ecs::Entity> entities;
    std::pmr::vector<ecs::Entity>                     roots;
};

// Copies asset.base scene components and playback state, sharing resources.
// Rebuilds derived hierarchy/transform/skin state on the next World update.
// When `extensions` is provided, registered extension instantiate hooks run for
// every entity pair with a remapping function for internal Entity references.
// The host installs ScenePlugin in target_world and serializes structural edits.
// Invalid bindings throw invalid_argument; any failure removes all new entities.
auto InstantiateScene(const Scene& source, ecs::World& target_world, ecs::Entity parent = {},
                      const CookedExtensionRegistry* extensions = nullptr) -> SceneInstance;

}  // namespace hitagi::asset

namespace hitagi::asset {

auto InstantiateScene(const Scene& source, ecs::World& target_world, ecs::Entity parent,
                      const CookedExtensionRegistry* extensions) -> SceneInstance {
    const auto& source_manager = source.GetWorld().GetEntityManager();
    auto&       target_manager = target_world.GetEntityManager();
    if (parent != ecs::Entity{} &&
        (!target_manager.Has(parent) || !parent.Has<Transform>() || !parent.Has<RelationShip>()))
        throw std::invalid_argument("Scene instance parent requires a live target-world Transform and RelationShip");

    // Snapshot first: source and target may be the same World.
    const auto    sources = source_manager.GetEntities();
    SceneInstance result;
    result.entities.reserve(sources.size());
    result.roots.reserve(sources.size());
    std::pmr::vector<ecs::Entity> created;
    created.reserve(sources.size());

    const auto require_source = [&](ecs::Entity entity) {
        // Has checks storage identity before dereferencing a foreign handle.
        if (!source_manager.Has(entity))
            throw std::invalid_argument("Scene instance contains an external or stale entity reference");
    };
    // Parent is authoritative; children/previous-parent are derived caches.
    std::pmr::unordered_map<ecs::Entity, unsigned> visited;
    std::pmr::vector<ecs::Entity>                  path;
    for (const auto source_entity : sources) {
        auto node = source_entity;
        path.clear();
        while (node != ecs::Entity{} && visited[node] != 2) {
            require_source(node);
            if (visited[node] == 1) throw std::invalid_argument("Scene instance hierarchy contains a cycle");
            visited[node] = 1;
            path.push_back(node);
            node = node.Has<RelationShip>() ? node.Get<RelationShip>().parent : ecs::Entity{};
            if (node != ecs::Entity{}) {
                require_source(node);
                if (!node.Has<RelationShip>())
                    throw std::invalid_argument("Scene instance parent has no RelationShip");
            }
        }
        for (const auto entity : path) visited[entity] = 2;
    }

    try {
        for (const auto entity : sources) {
            auto clone = target_manager.Create();
            created.push_back(clone);
            result.entities.emplace(entity, clone);
        }
        const auto remap = [&](ecs::Entity entity) -> ecs::Entity {
            const auto found = result.entities.find(entity);
            if (found == result.entities.end())
                throw std::invalid_argument("Scene instance contains an external or stale entity reference");
            return found->second;
        };
        for (const auto entity : sources) {
            auto clone = result.entities.at(entity);
            // Own the copy before migration, including same-World instantiation.
            const auto copy = [&]<typename T>() {
                if (entity.Has<T>()) {
                    T value = entity.Get<T>();
                    clone.Emplace<T>(std::move(value));
                }
            };
            copy.template operator()<MetaInfo>();
            copy.template operator()<MeshComponent>();
            copy.template operator()<CameraComponent>();
            copy.template operator()<LightComponent>();
            copy.template operator()<AnimationPlayer>();
            copy.template operator()<MotionPlayer>();
            if (entity.Has<Transform>()) {
                const auto value = entity.Get<Transform>();
                clone.Emplace<Transform>(value.position, value.rotation, value.scaling);
            }
            const auto source_parent = entity.Has<RelationShip>() ? entity.Get<RelationShip>().parent : ecs::Entity{};
            if (source_parent == ecs::Entity{}) result.roots.push_back(clone);
            if (entity.Has<RelationShip>() || parent != ecs::Entity{})
                clone.Emplace<RelationShip>(source_parent == ecs::Entity{} ? parent : remap(source_parent));
            if (entity.Has<AnimationTarget>()) {
                auto target = entity.Get<AnimationTarget>();
                require_source(target.player);
                if (!target.player.Has<AnimationPlayer>())
                    throw std::invalid_argument("Scene animation target references a missing player");
                target.player = remap(target.player);
                clone.Emplace<AnimationTarget>(std::move(target));
            }
            if (entity.Has<SkinnedMesh>()) {
                const auto& source_skin = entity.Get<SkinnedMesh>();
                SkinnedMesh skin{.skin            = source_skin.skin,
                                 .cpu_deformation = source_skin.cpu_deformation,
                                 .gpu_palette     = source_skin.gpu_palette};
                if (!skin.skin || source_skin.joints.size() != skin.skin->GetInverseBindMatrices().size())
                    throw std::invalid_argument("Scene skin binding has invalid joint count");
                for (const auto joint : source_skin.joints) {
                    const auto mapped = remap(joint);
                    if (!joint.Has<Transform>()) throw std::invalid_argument("Scene skin joint has no Transform");
                    skin.joints.push_back(mapped);
                }
                clone.Emplace<SkinnedMesh>(std::move(skin));
            }
        }
        // Clone registered extension components after all core components exist so hooks
        // can inspect them and remap arbitrary Entity references across the instance.
        if (extensions && !extensions->Empty()) {
            const EntityRemapFn remap_fn = [&](ecs::Entity source_entity) -> ecs::Entity {
                if (source_entity == ecs::Entity{}) return {};
                return remap(source_entity);
            };
            for (const auto entity : sources) {
                extensions->CloneEntityExtensions(entity, result.entities.at(entity), remap_fn);
            }
        }
        // Bind only after every target hierarchy and Transform exists.
        for (const auto entity : sources) {
            if (!entity.Has<AnimationPose>()) continue;
            const auto&                   source_pose = entity.Get<AnimationPose>();
            std::pmr::vector<ecs::Entity> joints;
            for (const auto joint : source_pose.binding.GetEntities()) joints.push_back(remap(joint));
            const auto frame = source_pose.binding.GetFrame();
            if (frame != ecs::Entity{}) remap(frame);
            source_pose.binding.Validate();
            ValidatePose(source_pose.pose, source_pose.binding.GetEntities().size());
            AnimationPose pose(JointBinding(source_pose.binding.GetLayoutPtr(), joints,
                                            frame == ecs::Entity{} ? parent : remap(frame)));
            pose.pose        = source_pose.pose;
            pose.root_motion = source_pose.root_motion;
            result.entities.at(entity).Emplace<AnimationPose>(std::move(pose));
        }
    } catch (...) {
        for (auto entity : created) target_manager.Destroy(entity);
        throw;
    }
    return result;
}

}  // namespace hitagi::asset
