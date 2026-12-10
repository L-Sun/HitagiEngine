module;
#include "interop/tracy_macros.hpp"

export module physics:character;
import interop.tracy;
import std;
import math;
import ecs;
import core;
import asset;
import :types;
import :world;

namespace hitagi::physics {
using asset::AnimationPlayer;
using asset::RelationShip;
using asset::Transform;
}  // namespace hitagi::physics

export namespace hitagi::physics {
// The owner and joints are Scene entities with Transform/RelationShip.
// Skeleton topology stays fixed for this component's lifetime; reset rebuilds
// the physics world and binding caches after parameter changes.
struct CharacterPhysics {
    struct LocalTrs {
        math::vec3f position{};
        math::quatf rotation = math::quatf::identity();
        math::vec3f scaling{1.0f, 1.0f, 1.0f};
    };
    std::vector<ecs::Entity>  joints;
    std::vector<RigBody>      bodies;
    std::vector<RigJoint>     constraints;
    math::vec3f               gravity{0.0f, -98.0f, 0.0f};  // MMD decimetre-space convention
    bool                      enabled = true, reset = true, reset_on_loop = true;
    double                    last_time = -1.0, remainder = 0.0;
    double                    update_ms   = 0.0;
    float                     penetration = 0.0f;
    std::shared_ptr<RigWorld> world;
    std::vector<LocalTrs>     input_trs;
    std::vector<math::mat4f>  input_pose, previous_anchors;
    std::vector<math::mat4f>  joint_world, root_parent, anchors, interpolated;
    std::vector<int>          parent_indices, joint_bodies;
    std::vector<unsigned>     sim_joints;
    std::vector<math::mat4f>  inverse_offsets;
};
struct CharacterPhysicsSystem {
    static void ConfigureSchedule(ecs::Schedule& schedule);
};

// Binary sidecar serialization for CharacterPhysics rigs (preserves all Jolt bodies & constraints
// alongside HTGC scenes without introducing a physics dependency into hitagi::asset).
auto SaveCharacterRigs(const asset::Scene& scene) -> core::Buffer;
void LoadCharacterRigs(asset::Scene& scene, std::span<const std::byte> data);
}  // namespace hitagi::physics

namespace hitagi::physics {
auto CharacterJointWorld(ecs::Entity entity) -> math::mat4f {
    auto pose = entity.Get<Transform>().ToMatrix();
    if (const auto parent = entity.Get<RelationShip>().parent)
        pose = CharacterJointWorld(parent) * pose;
    return pose;
}

auto InterpolateRigPose(const math::mat4f& a, const math::mat4f& b, float t) -> math::mat4f {
    const auto [ap, aq, as] = math::decompose(a);
    const auto [bp, bq, bs] = math::decompose(b);
    auto q                  = bq;
    if (math::dot(aq, q) < 0)
        for (auto& value : q.data) value = -value;
    float cosine = std::clamp(math::dot(aq, q), 0.0f, 1.0f);
    float wa = 1.0f - t, wb = t;
    if (cosine < 0.9995f) {
        const float angle = std::acos(cosine);
        wa                = std::sin((1 - t) * angle) / std::sin(angle);
        wb                = std::sin(t * angle) / std::sin(angle);
    }
    for (unsigned k = 0; k < 4; ++k) q[k] = aq[k] * wa + q[k] * wb;
    const float length = q.norm();
    for (auto& value : q.data) value /= length;
    return math::translate(ap * (1 - t) + bp * t) * math::rotate(q);
}

void CharacterPhysicsSystem::ConfigureSchedule(ecs::Schedule& schedule) {
    schedule.Request("restore_character_physics", [](ecs::Query<CharacterPhysics&> query) {
        query.Each([&](CharacterPhysics& rig) {
            // No saved pose on the first tick. Subsequent poses match the fixed skeleton.
            for (unsigned i = 0; i < rig.input_trs.size(); ++i) {
                auto&       transform = rig.joints[i].Get<Transform>();
                const auto& trs       = rig.input_trs[i];
                transform.position    = trs.position;
                transform.rotation    = trs.rotation;
                transform.scaling     = trs.scaling;
            }
        });
    });
    schedule.Request("solve_character_physics", [&schedule](ecs::Query<ecs::Entity, CharacterPhysics&> query) {
        query.Each([&](ecs::Entity owner, CharacterPhysics& rig) {
            const auto begin = std::chrono::steady_clock::now();
            if (!rig.enabled) {
                rig.reset = true;
                return;
            }
            double delta = schedule.GetDeltaSeconds();
            if (owner.Has<AnimationPlayer>()) {
                const auto& player = owner.Get<AnimationPlayer>();
                double expected = rig.last_time + (player.playing ? delta * player.speed : 0.0);
                // Reaching the end of a non-looping clip (or wrapping a seamless loop
                // when reset_on_loop is false) is normal playback, not a seek.
                if (player.clip && (!player.looping || !rig.reset_on_loop))
                    expected = asset::ResolveAnimationTime(expected, player.clip->GetDuration(), player.looping);
                if (rig.last_time >= 0.0 && std::abs(player.time - expected) > 1e-5) {
                    rig.reset = true;
                }
                rig.last_time = player.time;
                if (!player.playing) delta = 0;
            }
            if (!std::isfinite(delta) || delta < 0.0)
                throw std::invalid_argument("Invalid character physics delta");
            // A slow render frame must not recreate and warm up the physics world.
            // Explicit resets and animation discontinuities are handled separately.
            const auto owner_world   = CharacterJointWorld(owner);
            const auto owner_inverse = math::inverse(owner_world);
            rig.input_trs.resize(rig.joints.size());
            rig.input_pose.resize(rig.joints.size());
            for (unsigned i = 0; i < rig.joints.size(); ++i) {
                const auto& tr   = rig.joints[i].Get<Transform>();
                rig.input_trs[i] = {.position = tr.position, .rotation = tr.rotation, .scaling = tr.scaling};
                rig.input_pose[i] = tr.ToMatrix();
            }
            if (rig.reset) {
                rig.parent_indices.assign(rig.joints.size(), -1);
                rig.joint_bodies.assign(rig.joints.size(), -1);
                rig.inverse_offsets.clear();
                for (unsigned i = 0; i < rig.joints.size(); ++i) {
                    const auto parent = rig.joints[i].Get<RelationShip>().parent;
                    const auto it     = std::ranges::find(rig.joints, parent);
                    if (it != rig.joints.end()) {
                        const int index = static_cast<int>(it - rig.joints.begin());
                        if (index >= static_cast<int>(i)) throw std::invalid_argument("Physics skeleton must be topologically ordered");
                        rig.parent_indices[i] = index;
                    }
                }
                for (unsigned i = 0; i < rig.bodies.size(); ++i) {
                    const auto& body = rig.bodies[i];
                    if (body.joint >= static_cast<int>(rig.joints.size()))
                        throw std::invalid_argument("Character body joint outside skeleton");
                    rig.inverse_offsets.emplace_back(math::inverse(body.bone_offset));
                    if (body.mode && body.joint >= 0) {
                        if (rig.joint_bodies[body.joint] >= 0)
                            throw std::invalid_argument("Multiple dynamic bodies drive the same joint");
                        rig.joint_bodies[body.joint] = static_cast<int>(i);
                    }
                }
                // Only joints driven by a dynamic body or descending from one change during apply().
                std::vector<std::uint8_t> sim_mask(rig.joints.size(), 0);
                rig.sim_joints.clear();
                for (unsigned j = 0; j < rig.joints.size(); ++j) {
                    const int parent = rig.parent_indices[j];
                    if (rig.joint_bodies[j] >= 0 || (parent >= 0 && sim_mask[parent])) {
                        sim_mask[j] = 1;
                        rig.sim_joints.push_back(j);
                    }
                }
            }
            // Evaluate the hierarchy once per pass, instead of walking every
            // ancestor again for every body and every physics substep.
            auto& joint_world = rig.joint_world;
            auto& root_parent = rig.root_parent;
            joint_world.resize(rig.joints.size());
            root_parent.resize(rig.joints.size());
            for (unsigned i = 0; i < rig.joints.size(); ++i) {
                const int parent = rig.parent_indices[i];
                if (parent < 0) {
                    const auto entity = rig.joints[i].Get<RelationShip>().parent;
                    root_parent[i]    = entity ? owner_inverse * CharacterJointWorld(entity) : owner_inverse;
                }
                joint_world[i] = (parent < 0 ? root_parent[i] : joint_world[parent]) * rig.input_pose[i];
            }
            auto& anchors = rig.anchors;
            anchors.resize(rig.bodies.size());
            for (unsigned i = 0; i < rig.bodies.size(); ++i) {
                const auto& body = rig.bodies[i];
                anchors[i]       = body.joint < 0 ? body.bind : (joint_world[body.joint] * body.bone_offset);
            }
            const auto apply = [&] {
                ZoneScopedNS("CharacterPhysics.ApplyPose", 0);
                // Skeleton order allows child local transforms to see the solved parent.
                for (const unsigned j : rig.sim_joints) {
                    const int   parent       = rig.parent_indices[j];
                    const auto& parent_world = parent < 0 ? root_parent[j] : joint_world[parent];
                    auto&       transform    = rig.joints[j].Get<Transform>();
                    const int   i            = rig.joint_bodies[j];
                    if (i < 0) {
                        joint_world[j] = parent_world * rig.input_pose[j];
                        continue;
                    }
                    const auto& body       = rig.bodies[i];
                    const auto  world_pose = rig.world->Pose(i) * rig.inverse_offsets[i];
                    const auto  local      = math::inverse(parent_world) * world_pose;
                    const auto [p, q, s]   = math::decompose(local);
                    transform.rotation     = q;
                    if (body.mode == 1) transform.position = p;
                    joint_world[j] = parent_world * transform.ToMatrix();
                    if (body.mode == 2) {
                        const auto        corrected = joint_world[j] * body.bone_offset;
                        const math::vec3f centre    = (corrected * math::vec4f(0, 0, 0, 1)).xyz;
                        rig.world->SetPosition(i, centre);
                    }
                }
            };
#if defined(__ANDROID__)
            constexpr float    dt            = 1.0f / 60.0f;
            constexpr unsigned warmup_steps  = 60;
            constexpr double   step_hz       = 60.0;
#else
            constexpr float    dt            = 1.0f / 120.0f;
            constexpr unsigned warmup_steps  = 120;
            constexpr unsigned max_steps     = 8;
            constexpr double   step_hz       = 120.0;
#endif
            if (rig.reset) {
                ZoneScopedNS("CharacterPhysics.ResetAndWarmup", 0);
                // Recreate to clear constraint warm starts and contact manifolds, too.
                rig.world = std::make_shared<RigWorld>(rig.bodies, rig.constraints, rig.gravity);
                rig.world->Reset(anchors);
                rig.previous_anchors = anchors;
                rig.remainder        = 0;
                for (unsigned i = 0; i < warmup_steps; ++i) {
                    rig.world->Step(anchors, dt);
                    apply();
                }
                rig.reset = false;
            }
            // Drop excess wall time instead of carrying an ever-growing backlog;
            // kinematic anchors still interpolate all the way to the current pose.
            unsigned steps = 0;
#if defined(__ANDROID__)
            // Snap 60 Hz display cadence cleanly to 1 step/frame to prevent 0/2-step vsync aliasing spikes.
            if (delta > 0.0) {
                rig.remainder += std::min(delta, 1.5 / step_hz);
                if (rig.remainder >= 0.5 / step_hz) {
                    steps         = 1;
                    rig.remainder = 0.0;
                }
            }
#else
            rig.remainder += std::min(delta, max_steps / step_hz);
            steps         = std::min(max_steps, static_cast<unsigned>((rig.remainder + 1e-8) * step_hz));
            rig.remainder = std::max(0.0, rig.remainder - steps / step_hz);
#endif
            TracyPlot("CharacterPhysics.Substeps", static_cast<std::int64_t>(steps));
            auto& interpolated = rig.interpolated;
            interpolated.resize(anchors.size());
            for (unsigned step = 0; step < steps; ++step) {
                ZoneScopedNS("CharacterPhysics.Substep", 0);
                if (step + 1 == steps) {
                    rig.world->Step(anchors, dt);
                } else {
                    const float t = static_cast<float>(step + 1) / steps;
                    for (unsigned i = 0; i < anchors.size(); ++i)
                        if (rig.bodies[i].mode == 0)
                            interpolated[i] = InterpolateRigPose(rig.previous_anchors[i], anchors[i], t);
                    rig.world->Step(interpolated, dt);
                }
                apply();
            }
            if (!steps) apply();
            rig.previous_anchors = anchors;
#if !defined(__ANDROID__)
            rig.penetration      = rig.world->MaxPenetration();
#endif
            rig.update_ms        = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        });
    });
    schedule.SetOrder("restore_character_physics", "advance_animations");
    schedule.SetOrder("apply_animation_poses", "solve_character_physics");
    schedule.SetOrder("solve_character_physics", "update_local_matrix");
}

namespace rig_io {

inline constexpr std::array<char, 4> kRigMagic{'H', 'R', 'I', 'G'};
inline constexpr std::uint32_t       kRigVersion = 1;

static_assert(std::is_trivially_copyable_v<RigBody>);
static_assert(std::is_trivially_copyable_v<RigJoint>);

template <typename T>
void AppendPod(std::vector<std::byte>& out, const T& value) {
    const auto off = out.size();
    out.resize(off + sizeof(T));
    std::memcpy(out.data() + off, &value, sizeof(T));
}

template <typename T>
void AppendSpan(std::vector<std::byte>& out, std::span<const T> values) {
    if (values.empty()) return;
    const auto off = out.size();
    out.resize(off + values.size_bytes());
    std::memcpy(out.data() + off, values.data(), values.size_bytes());
}

template <typename T>
auto ReadPod(std::span<const std::byte> data, std::size_t& pos) -> T {
    if (pos + sizeof(T) > data.size()) throw std::runtime_error("Truncated HRIG binary");
    T v{};
    std::memcpy(&v, data.data() + pos, sizeof(T));
    pos += sizeof(T);
    return v;
}

}  // namespace rig_io

auto SaveCharacterRigs(const asset::Scene& scene) -> core::Buffer {
    const auto entities = scene.GetWorld().GetEntityManager().GetEntities();
    std::unordered_map<ecs::Entity, std::uint32_t> index_of;
    for (std::uint32_t i = 0; i < entities.size(); ++i) index_of.emplace(entities[i], i);

    std::vector<ecs::Entity> rig_owners;
    for (auto e : entities) {
        if (e.Has<CharacterPhysics>()) rig_owners.push_back(e);
    }

    std::vector<std::byte> bytes;
    rig_io::AppendPod(bytes, rig_io::kRigMagic);
    rig_io::AppendPod(bytes, rig_io::kRigVersion);
    rig_io::AppendPod(bytes, static_cast<std::uint32_t>(rig_owners.size()));

    for (auto owner : rig_owners) {
        const auto& rig = owner.Get<CharacterPhysics>();
        rig_io::AppendPod(bytes, index_of.at(owner));
        rig_io::AppendPod(bytes, rig.gravity);
        rig_io::AppendPod(bytes, static_cast<std::uint32_t>(rig.enabled ? 1u : 0u));
        rig_io::AppendPod(bytes, static_cast<std::uint32_t>(rig.joints.size()));
        rig_io::AppendPod(bytes, static_cast<std::uint32_t>(rig.bodies.size()));
        rig_io::AppendPod(bytes, static_cast<std::uint32_t>(rig.constraints.size()));
        for (auto joint : rig.joints) rig_io::AppendPod(bytes, index_of.at(joint));
        rig_io::AppendSpan<RigBody>(bytes, rig.bodies);
        rig_io::AppendSpan<RigJoint>(bytes, rig.constraints);
    }
    return core::Buffer(bytes);
}

void LoadCharacterRigs(asset::Scene& scene, std::span<const std::byte> data) {
    if (data.empty()) return;
    std::size_t pos = 0;
    const auto  magic   = rig_io::ReadPod<std::array<char, 4>>(data, pos);
    const auto  version = rig_io::ReadPod<std::uint32_t>(data, pos);
    if (magic != rig_io::kRigMagic || version != rig_io::kRigVersion)
        throw std::runtime_error("Invalid HRIG header or version");

    const auto entities  = scene.GetWorld().GetEntityManager().GetEntities();
    const auto rig_count = rig_io::ReadPod<std::uint32_t>(data, pos);
    for (std::uint32_t r = 0; r < rig_count; ++r) {
        const auto owner_idx   = rig_io::ReadPod<std::uint32_t>(data, pos);
        const auto gravity     = rig_io::ReadPod<math::vec3f>(data, pos);
        const auto enabled     = rig_io::ReadPod<std::uint32_t>(data, pos) != 0;
        const auto joint_count = rig_io::ReadPod<std::uint32_t>(data, pos);
        const auto body_count  = rig_io::ReadPod<std::uint32_t>(data, pos);
        const auto cons_count  = rig_io::ReadPod<std::uint32_t>(data, pos);
        if (owner_idx >= entities.size()) throw std::runtime_error("HRIG owner index out of range");

        CharacterPhysics rig;
        rig.gravity = gravity;
        rig.enabled = enabled;
        rig.reset   = true;
        rig.joints.reserve(joint_count);
        for (std::uint32_t j = 0; j < joint_count; ++j) {
            const auto jidx = rig_io::ReadPod<std::uint32_t>(data, pos);
            if (jidx >= entities.size()) throw std::runtime_error("HRIG joint index out of range");
            rig.joints.push_back(entities[jidx]);
        }
        rig.bodies.resize(body_count);
        if (body_count > 0) {
            const std::size_t nbytes = static_cast<std::size_t>(body_count) * sizeof(RigBody);
            if (pos + nbytes > data.size()) throw std::runtime_error("Truncated HRIG bodies");
            std::memcpy(rig.bodies.data(), data.data() + pos, nbytes);
            pos += nbytes;
        }
        rig.constraints.resize(cons_count);
        if (cons_count > 0) {
            const std::size_t nbytes = static_cast<std::size_t>(cons_count) * sizeof(RigJoint);
            if (pos + nbytes > data.size()) throw std::runtime_error("Truncated HRIG constraints");
            std::memcpy(rig.constraints.data(), data.data() + pos, nbytes);
            pos += nbytes;
        }
        auto owner = entities[owner_idx];
        if (owner.Has<CharacterPhysics>())
            owner.Get<CharacterPhysics>() = std::move(rig);
        else
            owner.Emplace<CharacterPhysics>(std::move(rig));
    }
    if (rig_count > 0) {
        scene.GetWorld().RegisterSystem<CharacterPhysicsSystem>();
    }
}
}  // namespace hitagi::physics
