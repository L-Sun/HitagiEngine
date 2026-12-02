# Scene instances

`InstantiateScene(const Scene& source, ecs::World& target_world, ecs::Entity parent = {})`
is exported by `asset.base`. It copies the source World's entities without parsing
cooked data again. `Scene` retains its existing `Load`, `Unload`, and `GetWorld`
interface. No implicit root or prefab resource is introduced.

```cpp
asset::Scene source("character"); // Or an imported scene.
asset::Scene destination("game"); // Installs ScenePlugin in its World.
ecs::Entity actor = destination.GetWorld().GetEntityManager().Create(
    asset::Transform(math::vec3f(10, 0, 0)), asset::RelationShip{});
asset::SceneInstance instance = asset::InstantiateScene(source, destination.GetWorld(), actor);
// instance.entities.at(source_entity) finds that entity's clone.
// instance.roots contains all cloned top-level nodes; an empty scene has none.
destination.GetWorld().Update(jobs, 0.0);
```

The parent must be a live entity in the target World with `Transform` and
`RelationShip`. Every source root is attached to it, preserving local TRS.
Use a parent entity's transform to position the whole instance. Without a parent,
the original top-level nodes remain top-level. Entities without `RelationShip`
are also roots; attachment adds that component. Source and target may be the same
World: only entities present at the start of the call are cloned.

`SceneInstance::entities` is a source-to-target entity map and `roots` is the
cloned root list. Handles borrow their Worlds; keep those Worlds alive. Host code
must serialize instantiation with structural mutation and World updates. For a
bare target World, install `ScenePlugin` explicitly before updating it. Optional
motion and rig scheduling remains a host responsibility.

## Copied state and shared resources

The function copies the base scene components `MetaInfo`, `Transform`,
`RelationShip`, `MeshComponent`, `CameraComponent`, `LightComponent`,
`SkinnedMesh`, `AnimationPlayer`, `AnimationTarget`, `AnimationPose`, and
`MotionPlayer`. It is a base scene operation, not an arbitrary ECS component
serializer: application components, optional plugin components, World resources,
systems and schedules are not copied. Compose those explicitly using the returned
entity map.

Entity references in parents, animation players, skin joints and pose bindings
(including the binding frame) are mapped to their clones. A pose binding with no
frame uses the supplied attachment parent as its new frame. `JointBinding` exposes
`GetFrame()` and `GetLayoutPtr()` as read-only accessors; the original layout's
shared ownership is preserved.

Mesh geometry, indices, materials/overrides, textures, skins, clips, joint layouts
and motion definitions retain shared resource ownership. Per-instance arrays,
names, playback clocks, pose values, root-motion output and motion transition
state are copied by value. Resource GPU residency remains shared as before;
instantiation performs no Load/Unload calls.

Derived hierarchy children/previous-parent, transform matrices and skin caches
are rebuilt. `SkinnedMesh::pose` and `deformed_vertices` start empty, with the CPU
deformation/GPU palette settings preserved. Update the target World before render
extraction. Existing render frames keep their immutable snapshots; each instance
publishes fresh snapshots after evaluation. The call does not run systems or
advance clocks. Source local TRS and current playback/pose state are the initial
state, even when the source's derived caches are stale.

## Failures

External references, stale or null required entity references, hierarchy cycles,
missing parent/player/joint components, mismatched skin joint counts, and invalid
pose bindings/values throw `std::invalid_argument`. Default null parents and
binding frames are valid. Internal hierarchy children caches are not treated as
authored references.

Allocation or component-construction exceptions propagate to the caller. Any
failure removes all entities created by that call; existing entities, parent
children caches and source components remain untouched. ECS may retain component
registrations/archetypes and consume entity IDs after a failed attempt. This
guarantee concerns live scene contents, not storage capacity or ID allocation.

`SceneInstantiateTest` covers multi-root hierarchy independence, same-World
instantiation, empty scenes, parent transforms, shared resources, independent
animation/pose/render snapshots, motion state and invalid-reference rollback.
