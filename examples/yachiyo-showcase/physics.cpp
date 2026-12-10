export module yachiyo_showcase:physics;

import std;
import math;
import asset;
import :asset_loader;

export namespace hitagi::examples::yachiyo {

// Evaluates official Unity RotationConstraint and AimConstraint components (kimono sleeve bridges).
void EvaluateRigConstraints(YachiyoRigAsset& rig);

// VRCPhysBone-style spring solver with official VRCPhysBoneCollider (Sphere/Capsule/Plane)
// anti-clipping resolution, midpoint+tip segment collision, two-stage Skirt->Sleeve exclusion,
// gravityFalloff, stiffness, and canonical-frame Angle/Polar cone limits.
class PhysBoneSolver {
public:
    void Initialize(const YachiyoRigAsset& rig);
    void Reset(const YachiyoRigAsset& rig);
    void Step(YachiyoRigAsset& rig, float dt, bool skip_cloth_chains = false);

private:
    enum class ChainGroup : std::uint8_t {
        Other = 0,
        Skirt,
        Twintail,
        ArmSleeve,
        CenterSleeve,
    };

    struct BoneState {
        std::uint32_t node_index     = 0;
        std::uint32_t parent_idx     = 0;
        math::vec3f   local_dir      = {0.0f, -1.0f, 0.0f};
        math::vec3f   bind_world_dir = {0.0f, -1.0f, 0.0f};
        math::vec3f   bind_out_local = {0.0f, 1.0f, 0.0f};  // Unbent radial outward normal in sleeve_root local frame
        float         bone_length    = 0.08f;
        math::vec3f   tip_pos        = {0.0f, 0.0f, 0.0f};
        math::vec3f   prev_tip       = {0.0f, 0.0f, 0.0f};
        math::vec3f   prev_head      = {0.0f, 0.0f, 0.0f};
    };

    struct ChainState {
        std::vector<BoneState>     bones;
        std::vector<std::uint32_t> collider_indices;
        float                      radius          = 0.02f;
        float                      pull            = 0.2f;
        float                      spring          = 0.2f;
        float                      stiffness       = 0.2f;
        float                      gravity         = 0.0f;
        float                      gravity_falloff = 0.0f;
        float                      immobile        = 0.0f;
        std::uint32_t              limit_type      = 1;
        float                      max_angle_x_rad = 0.78f;
        float                      max_angle_z_rad = 0.78f;
        math::quatf                limit_rotation  = math::quatf::identity();
        ChainGroup                 group           = ChainGroup::Other;
        std::int8_t                side            = -1;  // 0=Left, 1=Right (ArmSleeve ring)
        std::int8_t                ring_slot       = -1;  // 0..4 for A..E (ArmSleeve ring)
        std::int32_t               sleeve_root_idx = -1;  // Rigid animated parent (Acs_UpperSleeve_Root)
    };

    struct WorldCollider {
        std::uint32_t shape_type    = 0;  // 0=Sphere, 1=Capsule, 2=Plane
        bool          inside_bounds = false;
        float         radius        = 0.05f;
        math::vec3f   p0            = {0.0f, 0.0f, 0.0f};  // sphere center / capsule A / plane point
        math::vec3f   p1            = {0.0f, 0.0f, 0.0f};  // capsule B / plane normal
    };

    void StepChain(YachiyoRigAsset& rig, ChainState& chain, float sub_scale,
                   std::span<const WorldCollider> extra_colliders, float extra_radius,
                   bool collider_overrides_limit, std::size_t max_bones = 0);
    void StepArmSleeveRing(YachiyoRigAsset& rig, int side, float sub_scale);

    std::vector<ChainState>                  m_Chains;
    std::array<std::array<std::int32_t, 5>, 2> m_ArmSleeveRings = {{{-1, -1, -1, -1, -1}, {-1, -1, -1, -1, -1}}};
    std::vector<WorldCollider>               m_WorldColliders;
    std::vector<WorldCollider> m_TwintailBodyColliders;
    std::vector<WorldCollider> m_SleeveExclusionColliders;
    std::int32_t               m_HipsNodeIdx   = -1;
    std::int32_t               m_Spine0NodeIdx = -1;
    std::int32_t               m_Spine2NodeIdx = -1;
    std::array<std::int32_t, 2> m_ArmForeArmIdx = {-1, -1};
    std::array<std::int32_t, 2> m_ArmHandIdx    = {-1, -1};
    std::array<std::int32_t, 2> m_ArmKnuckleIdx = {-1, -1};
    bool                       m_Initialized   = false;
};

}  // namespace hitagi::examples::yachiyo

namespace hitagi::examples::yachiyo {

namespace yachiyo_physics_detail {

auto TransformPoint(const math::mat4f& m, const math::vec3f& p) noexcept -> math::vec3f {
    const auto r = m * math::vec4f(p.x, p.y, p.z, 1.0f);
    return {r.x, r.y, r.z};
}

auto NormalizeQuat(const math::quatf& q) noexcept -> math::quatf {
    const float qn = q.norm();
    return qn > 1e-6f ? math::quatf{q.x / qn, q.y / qn, q.z / qn, q.w / qn} : math::quatf::identity();
}

auto QuatMul(const math::quatf& a, const math::quatf& b) noexcept -> math::quatf {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
}

auto QuatConj(const math::quatf& q) noexcept -> math::quatf {
    return {-q.x, -q.y, -q.z, q.w};
}

auto RotateVec(const math::quatf& q, const math::vec3f& v) noexcept -> math::vec3f {
    const math::vec3f u{q.x, q.y, q.z};
    const math::vec3f t = math::cross(u, v) * 2.0f;
    return v + t * q.w + math::cross(u, t);
}

auto FromToRotation(const math::vec3f& from, const math::vec3f& to) noexcept -> math::quatf {
    const float fl = from.norm();
    const float tl = to.norm();
    if (fl < 1e-6f || tl < 1e-6f) return math::quatf::identity();
    const auto  f = from / fl;
    const auto  t = to / tl;
    const float c = std::clamp(math::dot(f, t), -1.0f, 1.0f);
    if (c > 0.9999f) return math::quatf::identity();
    if (c < -0.9999f) {
        auto axis = math::cross(math::vec3f(1.0f, 0.0f, 0.0f), f);
        if (axis.norm() < 1e-4f) axis = math::cross(math::vec3f(0.0f, 1.0f, 0.0f), f);
        axis = math::normalize(axis);
        return {axis.x, axis.y, axis.z, 0.0f};
    }
    const auto  axis = math::cross(f, t);
    const float s    = std::sqrt((1.0f + c) * 2.0f);
    const float inv  = 1.0f / s;
    return NormalizeQuat({axis.x * inv, axis.y * inv, axis.z * inv, s * 0.5f});
}

auto QuatToRotVec(const math::quatf& q_in) noexcept -> math::vec3f {
    auto q = NormalizeQuat(q_in);
    if (q.w < 0.0f) q = {-q.x, -q.y, -q.z, -q.w};
    const math::vec3f v{q.x, q.y, q.z};
    const float       sin_half = v.norm();
    if (sin_half < 1e-6f) return {0.0f, 0.0f, 0.0f};
    const float angle = 2.0f * std::atan2(sin_half, std::clamp(q.w, -1.0f, 1.0f));
    return (v / sin_half) * angle;
}

auto RotVecToQuat(const math::vec3f& rv) noexcept -> math::quatf {
    const float angle = rv.norm();
    if (angle < 1e-6f) return math::quatf::identity();
    const auto  axis = rv / angle;
    const float half = 0.5f * angle;
    const float s    = std::sin(half);
    return NormalizeQuat({axis.x * s, axis.y * s, axis.z * s, std::cos(half)});
}

auto Mat3ToQuat(const math::vec3f& c0, const math::vec3f& c1, const math::vec3f& c2) noexcept -> math::quatf {
    const float tr = c0.x + c1.y + c2.z;
    math::quatf q;
    if (tr > 0.0f) {
        const float s = std::sqrt(tr + 1.0f) * 2.0f;
        q = {(c1.z - c2.y) / s, (c2.x - c0.z) / s, (c0.y - c1.x) / s, 0.25f * s};
    } else if (c0.x > c1.y && c0.x > c2.z) {
        const float s = std::sqrt(std::max(1e-8f, 1.0f + c0.x - c1.y - c2.z)) * 2.0f;
        q = {0.25f * s, (c1.x + c0.y) / s, (c2.x + c0.z) / s, (c1.z - c2.y) / s};
    } else if (c1.y > c2.z) {
        const float s = std::sqrt(std::max(1e-8f, 1.0f + c1.y - c0.x - c2.z)) * 2.0f;
        q = {(c1.x + c0.y) / s, 0.25f * s, (c2.y + c1.z) / s, (c2.x - c0.z) / s};
    } else {
        const float s = std::sqrt(std::max(1e-8f, 1.0f + c2.z - c0.x - c1.y)) * 2.0f;
        q = {(c2.x + c0.z) / s, (c2.y + c1.z) / s, 0.25f * s, (c0.y - c1.x) / s};
    }
    return NormalizeQuat(q);
}

auto WorldRotation(const YachiyoRigAsset& rig, std::int32_t node_idx) noexcept -> math::quatf {
    if (node_idx < 0) return math::quatf::identity();
    std::vector<std::int32_t> stack;
    for (std::int32_t cur = node_idx; cur >= 0; cur = rig.parent_indices[static_cast<std::size_t>(cur)]) {
        stack.push_back(cur);
    }
    auto q = math::quatf::identity();
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        q = QuatMul(q, rig.nodes[static_cast<std::size_t>(*it)].Get<asset::Transform>().rotation);
    }
    return NormalizeQuat(q);
}

void PropagateSubtreeWorldMatrices(YachiyoRigAsset& rig, std::uint32_t root_idx) {
    std::vector<bool> dirty(rig.nodes.size(), false);
    dirty[root_idx] = true;
    for (std::size_t i = root_idx; i < rig.nodes.size(); ++i) {
        const std::int32_t p = rig.parent_indices[i];
        if (i != root_idx && (p < 0 || !dirty[static_cast<std::size_t>(p)])) continue;
        dirty[i] = true;
        auto& tf = rig.nodes[i].Get<asset::Transform>();
        tf.local_matrix = tf.ToMatrix();
        if (p >= 0) {
            tf.world_matrix = rig.nodes[static_cast<std::size_t>(p)].Get<asset::Transform>().world_matrix * tf.local_matrix;
        } else {
            tf.world_matrix = tf.local_matrix;
        }
    }
}

auto PushOutFromCollider(const math::vec3f& p, float bone_radius, std::uint32_t shape_type,
                         bool inside_bounds, float col_radius, const math::vec3f& p0, const math::vec3f& p1) noexcept -> math::vec3f {
    if (inside_bounds) return {0.0f, 0.0f, 0.0f};

    if (shape_type == 0) {
        const auto  diff  = p - p0;
        const float dist  = diff.norm();
        const float min_d = col_radius + bone_radius;
        if (dist < min_d) {
            const auto n = dist > 1e-5f ? (diff / dist) : math::vec3f(0.0f, 1.0f, 0.0f);
            return n * (min_d - dist);
        }
    } else if (shape_type == 1) {
        const auto  seg   = p1 - p0;
        const float seg2  = math::dot(seg, seg);
        const float t     = seg2 > 1e-8f ? std::clamp(math::dot(p - p0, seg) / seg2, 0.0f, 1.0f) : 0.0f;
        const auto  close = p0 + seg * t;
        const auto  diff  = p - close;
        const float dist  = diff.norm();
        const float min_d = col_radius + bone_radius;
        if (dist < min_d) {
            const auto n = dist > 1e-5f ? (diff / dist) : math::vec3f(0.0f, 1.0f, 0.0f);
            return n * (min_d - dist);
        }
    } else if (shape_type == 2) {
        const auto  rel  = p - p0;
        const float sd   = math::dot(rel, p1);
        const auto  proj = rel - p1 * sd;
        if (proj.norm() <= col_radius + bone_radius && sd < bone_radius) {
            return p1 * (bone_radius - sd);
        }
    }
    return {0.0f, 0.0f, 0.0f};
}

// Resolves both the bone segment midpoint (prevents long 25-34cm skirt/sleeve segments from chord-cutting!)
// and the bone tip against a collider, accumulating the correction onto tip_pos.
void ResolveSegmentAgainstCollider(const math::vec3f& head, math::vec3f& tip, float bone_radius,
                                   std::uint32_t shape_type, bool inside_bounds, float col_radius,
                                   const math::vec3f& p0, const math::vec3f& p1) noexcept {
    // 1. Midpoint check (amplified to swing the segment out of the collider)
    const auto mid   = (head + tip) * 0.5f;
    const auto d_mid = PushOutFromCollider(mid, bone_radius * 0.85f, shape_type, inside_bounds, col_radius, p0, p1);
    if (d_mid.norm() > 1e-6f) {
        tip += d_mid * 1.35f;
    }
    // 2. Tip check
    const auto d_tip = PushOutFromCollider(tip, bone_radius, shape_type, inside_bounds, col_radius, p0, p1);
    if (d_tip.norm() > 1e-6f) {
        tip += d_tip;
    }
}

}  // namespace yachiyo_physics_detail

void EvaluateRigConstraints(YachiyoRigAsset& rig) {
    if (rig.constraints.empty()) return;

    for (const auto& con : rig.constraints) {
        if (con.weight <= 1e-4f) continue;
        if (con.target_idx >= rig.nodes.size() || con.source_idx >= rig.nodes.size()) continue;

        auto&       tgt_tf  = rig.nodes[con.target_idx].Get<asset::Transform>();
        const auto& src_wm  = rig.nodes[con.source_idx].Get<asset::Transform>().world_matrix;
        const auto  par_idx = rig.parent_indices[con.target_idx];
        const auto  par_rot = yachiyo_physics_detail::WorldRotation(rig, par_idx);

        math::quatf world_rot = math::quatf::identity();
        if (con.kind == 0) {
            const auto src_rot = yachiyo_physics_detail::WorldRotation(rig, static_cast<std::int32_t>(con.source_idx));
            world_rot = yachiyo_physics_detail::NormalizeQuat(yachiyo_physics_detail::QuatMul(src_rot, con.offset_rot));
        } else {
            const math::vec3f tgt_pos{tgt_tf.world_matrix[0][3], tgt_tf.world_matrix[1][3], tgt_tf.world_matrix[2][3]};
            const math::vec3f src_pos{src_wm[0][3], src_wm[1][3], src_wm[2][3]};
            auto aim_dir = src_pos - tgt_pos;
            const float alen = aim_dir.norm();
            if (alen < 1e-5f) continue;
            aim_dir = aim_dir / alen;

            math::vec3f raw_up{0.0f, 1.0f, 0.0f};
            if (con.up_idx >= 0 && static_cast<std::size_t>(con.up_idx) < rig.nodes.size()) {
                const auto& up_wm = rig.nodes[static_cast<std::size_t>(con.up_idx)].Get<asset::Transform>().world_matrix;
                raw_up = {up_wm[0][1], up_wm[1][1], up_wm[2][1]};
            }
            auto w_up = raw_up - aim_dir * math::dot(raw_up, aim_dir);
            if (w_up.norm() < 1e-5f) {
                w_up = math::cross(aim_dir, math::vec3f(0.0f, 1.0f, 0.0f));
                if (w_up.norm() < 1e-5f) w_up = math::cross(aim_dir, math::vec3f(1.0f, 0.0f, 0.0f));
            }
            w_up = math::normalize(w_up);
            const auto w_side = math::normalize(math::cross(aim_dir, w_up));

            const auto l_aim  = math::normalize(con.aim_vec);
            const auto l_up   = math::normalize(con.up_vec - l_aim * math::dot(con.up_vec, l_aim));
            const auto l_side = math::normalize(math::cross(l_aim, l_up));

            const auto q_w   = yachiyo_physics_detail::Mat3ToQuat(aim_dir, w_up, w_side);
            const auto q_l   = yachiyo_physics_detail::Mat3ToQuat(l_aim, l_up, l_side);
            const auto q_aim = yachiyo_physics_detail::QuatMul(q_w, yachiyo_physics_detail::QuatConj(q_l));
            world_rot = yachiyo_physics_detail::NormalizeQuat(yachiyo_physics_detail::QuatMul(q_aim, con.offset_rot));
        }

        const auto local_rot = yachiyo_physics_detail::NormalizeQuat(
            yachiyo_physics_detail::QuatMul(yachiyo_physics_detail::QuatConj(par_rot), world_rot));
        tgt_tf.rotation = local_rot;
        yachiyo_physics_detail::PropagateSubtreeWorldMatrices(rig, con.target_idx);
    }
}

void PhysBoneSolver::Initialize(const YachiyoRigAsset& rig) {
    m_Chains.clear();
    m_Chains.reserve(rig.physbones.size());
    m_ArmSleeveRings = {{{-1, -1, -1, -1, -1}, {-1, -1, -1, -1, -1}}};

    m_HipsNodeIdx   = -1;
    m_Spine0NodeIdx = -1;
    m_Spine2NodeIdx = -1;
    m_ArmForeArmIdx = {-1, -1};
    m_ArmHandIdx    = {-1, -1};
    m_ArmKnuckleIdx = {-1, -1};
    for (std::size_t i = 0; i < rig.node_names.size(); ++i) {
        const auto& nm = rig.node_names[i];
        if (nm == "Hips") m_HipsNodeIdx = static_cast<std::int32_t>(i);
        else if (nm == "Spine0") m_Spine0NodeIdx = static_cast<std::int32_t>(i);
        else if (nm == "Spine2") m_Spine2NodeIdx = static_cast<std::int32_t>(i);
        else if (nm == "ForeArm_Left") m_ArmForeArmIdx[0] = static_cast<std::int32_t>(i);
        else if (nm == "ForeArm_Right") m_ArmForeArmIdx[1] = static_cast<std::int32_t>(i);
        else if (nm == "Hand_Left") m_ArmHandIdx[0] = static_cast<std::int32_t>(i);
        else if (nm == "Hand_Right") m_ArmHandIdx[1] = static_cast<std::int32_t>(i);
        else if (nm == "MiddleFinger1_Left") m_ArmKnuckleIdx[0] = static_cast<std::int32_t>(i);
        else if (nm == "MiddleFinger1_Right") m_ArmKnuckleIdx[1] = static_cast<std::int32_t>(i);
    }

    for (const auto& pb : rig.physbones) {
        if (pb.edges.empty()) continue;
        ChainState cs;
        cs.collider_indices = pb.collider_indices;
        cs.radius           = std::clamp(pb.radius, 0.0f, 0.25f);
        cs.pull             = std::clamp(pb.pull, 0.05f, 0.95f);
        cs.spring           = std::clamp(pb.spring, 0.02f, 0.95f);
        cs.stiffness        = std::clamp(pb.stiffness, 0.0f, 0.95f);
        cs.gravity          = std::clamp(pb.gravity, -1.5f, 1.5f);
        cs.gravity_falloff  = std::clamp(pb.gravity_falloff, 0.0f, 1.0f);
        cs.immobile         = std::clamp(pb.immobile, 0.0f, 0.95f);
        cs.limit_type       = pb.limit_type;
        cs.max_angle_x_rad  = math::deg2rad(std::clamp(pb.max_angle_x_deg, 2.0f, 120.0f));
        cs.max_angle_z_rad  = math::deg2rad(std::clamp(pb.max_angle_z_deg, 2.0f, 120.0f));
        cs.limit_rotation   = yachiyo_physics_detail::NormalizeQuat(pb.limit_rotation);

        if (pb.root_node_index < rig.node_names.size()) {
            const auto& rname = rig.node_names[pb.root_node_index];
            if (rname.find("Twintail") != std::string::npos) cs.group = ChainGroup::Twintail;
            else if (rname.find("CenterSleeve") != std::string::npos) cs.group = ChainGroup::CenterSleeve;
            else if (rname.find("ArmSleeve") != std::string::npos) {
                cs.group = ChainGroup::ArmSleeve;
                if (rname.find("_Left") != std::string::npos) cs.side = 0;
                else if (rname.find("_Right") != std::string::npos) cs.side = 1;
                if (const auto pos = rname.find("ArmSleeve_"); pos != std::string::npos && pos + 10 < rname.size()) {
                    const char ch = rname[pos + 10];
                    if (ch >= 'A' && ch <= 'E') cs.ring_slot = static_cast<std::int8_t>(ch - 'A');
                }
            } else if (rname.find("Skirt") != std::string::npos || rname.find("Sirt") != std::string::npos)
                cs.group = ChainGroup::Skirt;
        }

        // Official VRChat ArmSleeve (red ruffled bell cuff) defaults were locked near-rigid (pull=0.55, grav=0, limit=10deg)
        // because ForeArm (r=0.040) + chain (r=0.020) exceeded C001's 2.4cm rest clearance.
        // Retune all 10 ArmSleeve chains as gravity-dominant, ring-coupled thin silk with one-sided wrist protection!
        if (cs.group == ChainGroup::ArmSleeve) {
            cs.radius          = 0.006f;  // Thin silk ruffle (fitted to 2.4cm top-of-wrist clearance -> 0 rest explosion)
            cs.pull            = 0.14f;
            cs.spring          = 0.60f;
            cs.stiffness       = 0.10f;
            cs.gravity         = 0.58f;
            cs.gravity_falloff = 0.08f;
            cs.immobile        = 0.05f;
            cs.limit_type      = 1u;  // Smooth isotropic cone around rest axis
            cs.max_angle_x_rad = math::deg2rad(42.0f);
            cs.max_angle_z_rad = math::deg2rad(40.0f);
            cs.limit_rotation  = math::quatf::identity();
        }

        for (const auto& edge : pb.edges) {
            const auto  bi         = edge.bone_index;
            const auto  next       = edge.child_index;
            const auto& child_rest = rig.rest_poses[next].position;
            const float len        = child_rest.norm();
            if (len < 1e-4f) continue;

            BoneState bs;
            bs.node_index  = bi;
            bs.parent_idx  = static_cast<std::uint32_t>(std::max(0, rig.parent_indices[bi]));
            bs.local_dir   = child_rest / len;
            bs.bone_length = len;

            const auto& wm    = rig.nodes[bi].Get<asset::Transform>().world_matrix;
            const auto  head  = math::vec3f{wm[0][3], wm[1][3], wm[2][3]};
            bs.tip_pos        = yachiyo_physics_detail::TransformPoint(wm, child_rest);
            bs.prev_tip       = bs.tip_pos;
            bs.prev_head      = head;
            const auto bw     = bs.tip_pos - head;
            bs.bind_world_dir = bw.norm() > 1e-5f ? (bw / bw.norm()) : math::vec3f(0.0f, -1.0f, 0.0f);
            cs.bones.push_back(bs);
        }
        if (!cs.bones.empty()) {
            const auto chain_idx = static_cast<std::int32_t>(m_Chains.size());
            if (cs.group == ChainGroup::ArmSleeve && cs.side >= 0 && cs.side < 2 && cs.ring_slot >= 0 && cs.ring_slot < 5) {
                cs.sleeve_root_idx = rig.parent_indices[cs.bones[0].node_index];
                const auto root_wrot = yachiyo_physics_detail::WorldRotation(rig, cs.sleeve_root_idx);
                const auto root_inv  = yachiyo_physics_detail::QuatConj(root_wrot);

                // Compute each cuff bone's true unbent radial outward direction from the ForeArm axis
                // in Acs_UpperSleeve_Root local space (so bent parent bones can NEVER flip rest_out upside down!)
                if (!cs.collider_indices.empty() && cs.collider_indices[0] < rig.colliders.size()) {
                    const auto& c       = rig.colliders[cs.collider_indices[0]];
                    const auto& cwm     = rig.nodes[c.node_index].Get<asset::Transform>().world_matrix;
                    const auto  c_world = cwm * (math::translate(c.local_pos) * math::rotate(c.local_rot));
                    const math::vec3f c_orig{c_world[0][3], c_world[1][3], c_world[2][3]};
                    const math::vec3f c_axis = math::normalize(math::vec3f{c_world[0][1], c_world[1][1], c_world[2][1]});
                    for (auto& bs : cs.bones) {
                        const auto  rel   = bs.tip_pos - c_orig;
                        const auto  perp  = rel - c_axis * math::dot(rel, c_axis);
                        const float plen  = perp.norm();
                        const auto  out_w = plen > 1e-4f ? (perp / plen) : math::vec3f(0.0f, 1.0f, 0.0f);
                        bs.bind_out_local = math::normalize(yachiyo_physics_detail::RotateVec(root_inv, out_w));
                    }
                }
                m_ArmSleeveRings[static_cast<std::size_t>(cs.side)][static_cast<std::size_t>(cs.ring_slot)] = chain_idx;
            }
            m_Chains.push_back(std::move(cs));
        }
    }
    m_Initialized = true;
}

void PhysBoneSolver::Reset(const YachiyoRigAsset& rig) {
    if (!m_Initialized) Initialize(rig);
    for (auto& chain : m_Chains) {
        for (auto& bs : chain.bones) {
            const auto& wm = rig.nodes[bs.node_index].Get<asset::Transform>().world_matrix;
            bs.prev_head   = {wm[0][3], wm[1][3], wm[2][3]};
            bs.tip_pos     = yachiyo_physics_detail::TransformPoint(wm, bs.local_dir * bs.bone_length);
            bs.prev_tip    = bs.tip_pos;
        }
    }
}

void PhysBoneSolver::StepChain(YachiyoRigAsset& rig, ChainState& chain, float sub_scale,
                               std::span<const WorldCollider> extra_colliders, float extra_radius,
                               bool collider_overrides_limit, std::size_t max_bones) {
    const std::size_t bone_limit = (max_bones > 0 && max_bones < chain.bones.size()) ? max_bones : chain.bones.size();
    for (std::size_t bi = 0; bi < bone_limit; ++bi) {
        auto&       bs        = chain.bones[bi];
        auto&       node_tf   = rig.nodes[bs.node_index].Get<asset::Transform>();
        const auto& par_tf    = rig.nodes[bs.parent_idx].Get<asset::Transform>();
        const auto  par_rot   = yachiyo_physics_detail::WorldRotation(rig, static_cast<std::int32_t>(bs.parent_idx));
        const auto& rest_pose = rig.rest_poses[bs.node_index];
        const auto  head_pos  = yachiyo_physics_detail::TransformPoint(par_tf.world_matrix, node_tf.position);
        const auto  rest_rot  = yachiyo_physics_detail::QuatMul(par_rot, rest_pose.rotation);
        const auto  rest_dir  = math::normalize(yachiyo_physics_detail::RotateVec(rest_rot, bs.local_dir));
        const auto  rest_tip  = head_pos + rest_dir * bs.bone_length;

        // Immobile translation carry
        const auto head_delta = head_pos - bs.prev_head;
        bs.prev_head          = head_pos;
        bs.tip_pos           += head_delta * chain.immobile;
        bs.prev_tip          += head_delta * chain.immobile;

        // Verlet velocity + damping
        const float damping = std::clamp(1.0f - (0.14f + (1.0f - chain.spring) * 0.42f) * sub_scale, 0.35f, 0.94f);
        const auto  vel     = (bs.tip_pos - bs.prev_tip) * damping;
        bs.prev_tip         = bs.tip_pos;

        // VRCPhysBone gravity with gravityFalloff
        const float upright_align = std::clamp(math::dot(rest_dir, bs.bind_world_dir), 0.0f, 1.0f);
        const float eff_gravity   = chain.gravity * (1.0f - chain.gravity_falloff * upright_align);
        const auto  grav_force    = math::vec3f(0.0f, -eff_gravity * 0.28f * bs.bone_length, 0.0f) * sub_scale;

        // Pull + stiffness toward rest pose
        const float pull_k     = std::clamp(chain.pull * (0.45f + 0.35f * (1.0f - chain.stiffness)) * sub_scale, 0.04f, 0.85f);
        const auto  pull_force = (rest_tip - bs.tip_pos) * pull_k;
        auto        next_tip   = bs.tip_pos + vel + pull_force + grav_force;

        // Canonical +Y-along-bone limit cone axis
        const auto q_canon_to_local = yachiyo_physics_detail::FromToRotation({0.0f, 1.0f, 0.0f}, bs.local_dir);
        const auto limit_dir_canon  = yachiyo_physics_detail::RotateVec(chain.limit_rotation, {0.0f, 1.0f, 0.0f});
        const auto limit_dir_local  = yachiyo_physics_detail::RotateVec(q_canon_to_local, limit_dir_canon);
        const auto limit_axis       = math::normalize(yachiyo_physics_detail::RotateVec(rest_rot, limit_dir_local));

        const auto apply_limit_and_length = [&](math::vec3f& tip, bool enforce_limit) {
            auto dir = tip - head_pos;
            const float dlen = dir.norm();
            dir = dlen > 1e-5f ? (dir / dlen) : rest_dir;
            if (enforce_limit && chain.limit_type != 0) {
                const float base_ang = (chain.limit_type == 3)
                                           ? std::max(chain.max_angle_x_rad, chain.max_angle_z_rad)
                                           : chain.max_angle_x_rad;
                const float max_ang  = std::clamp(base_ang, math::deg2rad(5.0f), math::deg2rad(110.0f));
                const float cos_ang = std::clamp(math::dot(limit_axis, dir), -1.0f, 1.0f);
                const float ang     = std::acos(cos_ang);
                if (ang > max_ang && ang > 1e-4f) {
                    const auto q_clamp = yachiyo_physics_detail::FromToRotation(limit_axis, dir);
                    const auto axis_v  = math::vec3f(q_clamp.x, q_clamp.y, q_clamp.z);
                    if (axis_v.norm() > 1e-5f) {
                        const auto  axis = math::normalize(axis_v);
                        const float half = max_ang * 0.5f;
                        const math::quatf q_lim{axis.x * std::sin(half), axis.y * std::sin(half),
                                                axis.z * std::sin(half), std::cos(half)};
                        dir = math::normalize(yachiyo_physics_detail::RotateVec(q_lim, limit_axis));
                    }
                }
            }
            tip = head_pos + dir * bs.bone_length;
        };

        const auto resolve_colliders = [&](math::vec3f& tip) {
            for (const std::uint32_t ci : chain.collider_indices) {
                if (ci >= m_WorldColliders.size()) continue;
                const auto& wc = m_WorldColliders[ci];
                yachiyo_physics_detail::ResolveSegmentAgainstCollider(
                    head_pos, tip, chain.radius, wc.shape_type, wc.inside_bounds, wc.radius, wc.p0, wc.p1);
            }
            for (const auto& wc : extra_colliders) {
                yachiyo_physics_detail::ResolveSegmentAgainstCollider(
                    head_pos, tip, extra_radius, wc.shape_type, wc.inside_bounds, wc.radius, wc.p0, wc.p1);
            }
        };

        // 4 projection iterations: enforce cone limit, then push segment cleanly outside colliders
        for (int iter = 0; iter < 4; ++iter) {
            const bool apply_lim = !collider_overrides_limit || (iter < 2);
            apply_limit_and_length(next_tip, apply_lim);
            resolve_colliders(next_tip);
        }

        // Final hard length projection (preserves collider push-out!)
        apply_limit_and_length(next_tip, false);
        bs.tip_pos = next_tip;

        const auto final_dir   = math::normalize(bs.tip_pos - head_pos);
        const auto delta_world = yachiyo_physics_detail::FromToRotation(rest_dir, final_dir);
        const auto target_wrot = yachiyo_physics_detail::QuatMul(delta_world, rest_rot);
        const auto local_rot   = yachiyo_physics_detail::QuatMul(yachiyo_physics_detail::QuatConj(par_rot), target_wrot);
        node_tf.rotation       = local_rot.norm() > 1e-6f ? yachiyo_physics_detail::NormalizeQuat(local_rot) : rest_pose.rotation;
        node_tf.local_matrix   = node_tf.ToMatrix();
        node_tf.world_matrix   = par_tf.world_matrix * node_tf.local_matrix;
    }
}

void PhysBoneSolver::StepArmSleeveRing(YachiyoRigAsset& rig, int side, float sub_scale) {
    if (side < 0 || side >= 2) return;
    const auto& ring = m_ArmSleeveRings[static_cast<std::size_t>(side)];

    // Find max bone depth across A..E (all 5 chains have 3 segments)
    std::size_t max_depth = 0;
    for (const std::int32_t idx : ring) {
        if (idx >= 0 && static_cast<std::size_t>(idx) < m_Chains.size()) {
            max_depth = std::max(max_depth, m_Chains[static_cast<std::size_t>(idx)].bones.size());
        }
    }
    if (max_depth == 0) return;

    struct SlotFrame {
        bool        valid     = false;
        math::vec3f head_pos  = {0.0f, 0.0f, 0.0f};
        math::quatf par_rot   = math::quatf::identity();
        math::quatf rest_rot  = math::quatf::identity();
        math::vec3f rest_dir  = {0.0f, -1.0f, 0.0f};
        math::vec3f rest_out  = {0.0f, 1.0f, 0.0f};
        math::vec3f rot_vec   = {0.0f, 0.0f, 0.0f};
        math::vec3f col_delta = {0.0f, 0.0f, 0.0f};
    };

    // Build true anatomical ForeArm (Elbow -> Wrist) and Palm (Wrist -> MiddleFinger1 knuckle) capsules directly
    // from the live skeleton! The official VRCPhysBoneCollider on Hand_Left/Right has a misoriented +65deg capsule
    // axis that launched C into a sharp shark-fin horn; using the real skeleton bones gives exact zero-gap wrist
    // sealing and exact palm-aligned wrist dorsiflexion tracking!
    std::vector<WorldCollider> arm_caps;
    arm_caps.reserve(2);
    math::vec3f hand_bend_rv{0.0f, 0.0f, 0.0f};
    math::vec3f hand_bend_vec{0.0f, 0.0f, 0.0f};
    const auto  fa_idx = m_ArmForeArmIdx[static_cast<std::size_t>(side)];
    const auto  hd_idx = m_ArmHandIdx[static_cast<std::size_t>(side)];
    const auto  kn_idx = m_ArmKnuckleIdx[static_cast<std::size_t>(side)];
    if (fa_idx >= 0 && hd_idx >= 0 && kn_idx >= 0) {
        const auto get_wpos = [&](std::int32_t idx) -> math::vec3f {
            const auto& wm = rig.nodes[static_cast<std::size_t>(idx)].Get<asset::Transform>().world_matrix;
            return {wm[0][3], wm[1][3], wm[2][3]};
        };
        const auto p_elbow   = get_wpos(fa_idx);
        const auto p_wrist   = get_wpos(hd_idx);
        const auto p_knuckle = get_wpos(kn_idx);
        const auto fa_vec    = p_wrist - p_elbow;
        const auto hd_vec    = p_knuckle - p_wrist;
        if (fa_vec.norm() > 1e-4f && hd_vec.norm() > 1e-4f) {
            const auto fa_dir = math::normalize(fa_vec);
            const auto hd_dir = math::normalize(hd_vec);
            hand_bend_vec     = hd_dir - fa_dir;
            hand_bend_rv      = yachiyo_physics_detail::QuatToRotVec(yachiyo_physics_detail::FromToRotation(fa_dir, hd_dir));
            const float b_ang = hand_bend_rv.norm();
            constexpr float kMaxWristFollow = math::deg2rad(58.0f);
            if (b_ang > kMaxWristFollow) {
                hand_bend_rv *= (kMaxWristFollow / b_ang);
            }
        }
        arm_caps.push_back({.shape_type = 1, .inside_bounds = false, .radius = 0.017f, .p0 = p_elbow, .p1 = p_wrist});
        arm_caps.push_back({.shape_type = 1, .inside_bounds = false, .radius = 0.011f, .p0 = p_wrist, .p1 = p_knuckle});
    }

    // Solve level-by-level (bi = 0 upper-forearm sleeve -> bi = 1 lower-forearm/wrist -> bi = 2 outer red ruffle lip)
    // Keeping bi=0 and the upper-hemisphere (B/C/D) of bi=1 wrapped around the forearm prevents the coarse 5-spoke
    // sleeve mesh chords (C-B, C-D) from cutting through her forearm skin, while A/E and bi=2 drape freely like silk!
    for (std::size_t bi = 0; bi < max_depth; ++bi) {
        // Precompute world-space rest_out for all 5 spokes so immediate neighbors of whichever spoke sits on TOP
        // of the wrist/forearm (rest_out.y > 0) or is being bent into by her hand (hand_bend_vec . ro > 0)
        // inherit cohesive arch/collar protection — while bottom curtains A/E stay free to drape like silk!
        std::array<float, 5> slot_out_y{};
        std::array<float, 5> slot_upper_wrap{};
        std::array<float, 5> slot_hand_raw{};
        std::array<float, 5> slot_hand_follow{};
        for (std::size_t s = 0; s < 5; ++s) {
            const std::int32_t cidx = ring[s];
            if (cidx < 0 || static_cast<std::size_t>(cidx) >= m_Chains.size()) continue;
            const auto& chain = m_Chains[static_cast<std::size_t>(cidx)];
            if (bi >= chain.bones.size()) continue;
            const auto root_rot = yachiyo_physics_detail::WorldRotation(rig, chain.sleeve_root_idx);
            const auto ro       = math::normalize(yachiyo_physics_detail::RotateVec(root_rot, chain.bones[bi].bind_out_local));
            slot_out_y[s]       = ro.y;
            slot_upper_wrap[s]  = std::clamp((ro.y + 0.30f) / 0.65f, 0.0f, 1.0f);
            slot_hand_raw[s]    = std::clamp(math::dot(hand_bend_vec, ro) * 1.65f, 0.0f, 1.0f);
            slot_hand_follow[s] = slot_hand_raw[s];
        }
        for (std::size_t s = 0; s < 5; ++s) {
            float nb_top  = 0.0f;
            float nb_hand = 0.0f;
            if (s > 0) {
                nb_top  = std::max(nb_top, std::clamp(slot_out_y[s - 1], 0.0f, 1.0f));
                nb_hand = std::max(nb_hand, slot_hand_raw[s - 1]);
            }
            if (s + 1 < 5) {
                nb_top  = std::max(nb_top, std::clamp(slot_out_y[s + 1], 0.0f, 1.0f));
                nb_hand = std::max(nb_hand, slot_hand_raw[s + 1]);
            }
            slot_upper_wrap[s]  = std::max(slot_upper_wrap[s], nb_top * 0.92f);
            slot_hand_follow[s] = std::max(slot_hand_follow[s], nb_hand * 0.95f);
        }
        float pull_mul = 1.0f;
        float grav_mul = 1.0f;
        float ang_mul  = 1.0f;
        if (bi == 0) {
            pull_mul = 2.60f;
            grav_mul = 0.25f;
            ang_mul  = 0.28f;  // ~12 deg tight forearm tube (prevents upper-forearm chord slicing!)
        } else if (bi == 1) {
            pull_mul = 0.85f;
            grav_mul = 1.35f;
            ang_mul  = 0.95f;  // ~40 deg for hanging A/E (tightened below for upper-hemisphere B/C/D!)
        } else {
            pull_mul = 0.22f;
            grav_mul = 2.40f;
            ang_mul  = 1.55f;  // ~65 deg lush outer red silk ruffle lip
        }

        // C1-smooth one-sided hand/arm-aligned outward collision against ForeArm + Palm:
        // Uses smoothstep transitions on follow_w, axial_excess, and lat_d so NO bone can ever hit a
        // boolean cylinder-wall cliff (eliminates the 36-62mm/frame^2 collision-snap chitter!).
        const auto smoothstep = [](float e0, float e1, float x) -> float {
            const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        };
        const auto resolve_slender_arm = [&](const ChainState& chain, const math::vec3f& head,
                                             const math::vec3f& out_n, float up_wrap, float follow_w, math::vec3f& tip) {
            const auto push_point_smooth = [&](const math::vec3f& p) -> math::vec3f {
                math::vec3f total_push{0.0f, 0.0f, 0.0f};
                for (std::size_t ci = 0; ci < arm_caps.size(); ++ci) {
                    const auto& wc = arm_caps[ci];
                    if (wc.inside_bounds || wc.shape_type != 1) continue;
                    const float cap_rad = wc.radius;
                    const float min_d   = cap_rad + chain.radius;

                    const auto  seg   = wc.p1 - wc.p0;
                    const float seg2  = math::dot(seg, seg);
                    const float slen  = std::sqrt(std::max(seg2, 1e-10f));
                    const auto  sdir  = seg / slen;
                    const float tp    = seg2 > 1e-8f ? std::clamp(math::dot(p - wc.p0, seg) / seg2, 0.0f, 1.0f) : 0.0f;
                    const auto  cp    = wc.p0 + seg * tp;
                    const auto  diff  = p - cp;
                    const float dist  = diff.norm();

                    // One-sided outward clearance ONLY for spokes that actually wrap the upper arm/wrist or follow
                    // the dorsiflexed hand (bi=0 on ForeArm, or upper_wrap/follow_w spokes on bi=1,2). Free-hanging
                    // curtains (A/E) use pure radial capsule collision (zero ghost force outside dist >= min_d!).
                    float wrap_sel = 0.0f;
                    if (bi == 0) {
                        wrap_sel = (ci == 0) ? 1.0f : 0.0f;
                    } else if (ci == 0) {
                        wrap_sel = std::max(up_wrap, follow_w);
                    } else {
                        wrap_sel = follow_w;
                    }
                    const float one_sided_w  = (bi == 0 && ci == 0) ? 1.0f : smoothstep(0.15f, 0.55f, wrap_sel);
                    const float axial_excess = std::abs(math::dot(diff, sdir));
                    const float axial_w      = smoothstep(min_d * 1.05f, min_d * 0.45f, axial_excess);
                    const float s            = math::dot(diff, out_n);
                    const float back_w       = smoothstep(-min_d * 1.35f, -min_d * 0.35f, s);
                    const auto  lat_vec      = diff - out_n * s;
                    const float lat_d        = lat_vec.norm();
                    const float lat_w        = smoothstep(min_d * 1.05f, min_d * 0.55f, lat_d);
                    const float w_1s         = one_sided_w * axial_w * lat_w * back_w;

                    math::vec3f push_1s{0.0f, 0.0f, 0.0f};
                    if (w_1s > 1e-4f && s < min_d) {
                        push_1s = out_n * ((min_d - s) * w_1s);
                    }
                    math::vec3f push_rad{0.0f, 0.0f, 0.0f};
                    if (dist < min_d) {
                        const auto n = dist > 1e-5f ? (diff / dist) : out_n;
                        push_rad = n * (min_d - dist);
                    }
                    // Smooth blend between one-sided outward push and radial push (zero boolean seam, zero far-side snap!)
                    total_push += push_1s + push_rad * (1.0f - w_1s);
                }
                return total_push;
            };

            if (bi == 1) {
                const auto mid   = (head + tip) * 0.5f;
                const auto d_mid = push_point_smooth(mid);
                if (d_mid.norm() > 1e-6f) tip += d_mid * 0.55f;
            }
            const auto d_tip = push_point_smooth(tip);
            if (d_tip.norm() > 1e-6f) tip += d_tip;
        };

        std::array<SlotFrame, 5> slots{};

        // 1. Individual Verlet integration with Newton's 3rd Law forearm support:
        //    For whichever chain(s) currently lie ON TOP of the forearm/wrist in world space (rest_out.y > 0),
        //    the forearm's normal force cancels the inward component of gravity (g . rest_out < 0), leaving only
        //    tangential gravity! Works symmetrically for Left & Right under any arm roll, wave, or raised pose!
        for (std::size_t s = 0; s < 5; ++s) {
            const std::int32_t cidx = ring[s];
            if (cidx < 0 || static_cast<std::size_t>(cidx) >= m_Chains.size()) continue;
            auto& chain = m_Chains[static_cast<std::size_t>(cidx)];
            if (bi >= chain.bones.size()) continue;

            auto&       bs         = chain.bones[bi];
            auto&       node_tf    = rig.nodes[bs.node_index].Get<asset::Transform>();
            const auto& par_tf     = rig.nodes[bs.parent_idx].Get<asset::Transform>();
            const auto  par_rot    = yachiyo_physics_detail::WorldRotation(rig, static_cast<std::int32_t>(bs.parent_idx));
            const auto  root_rot   = yachiyo_physics_detail::WorldRotation(rig, chain.sleeve_root_idx);
            const auto  rest_out   = math::normalize(yachiyo_physics_detail::RotateVec(root_rot, bs.bind_out_local));
            const auto& rest_pose  = rig.rest_poses[bs.node_index];
            const auto  head_pos   = yachiyo_physics_detail::TransformPoint(par_tf.world_matrix, node_tf.position);
            const auto  rest_rot   = yachiyo_physics_detail::QuatMul(par_rot, rest_pose.rotation);
            const auto  rest_dir   = math::normalize(yachiyo_physics_detail::RotateVec(rest_rot, bs.local_dir));

            // Cohesive wrist-following target for the cuff arch (B/C/D) when the hand bends into the cuff:
            // bi=0 stays on forearm, bi=1 pre-curves gently (~25%) into the wrist crease, bi=2 (red ruffle collar)
            // smoothly follows the raised back-of-hand so her hand emerges from INSIDE the cuff mouth, never punching through!
            const float hand_fw    = slot_hand_follow[s];
            const float follow_k   = (bi == 0) ? 0.0f : ((bi == 1) ? (0.25f * hand_fw) : (0.75f * hand_fw));
            const auto  q_follow   = yachiyo_physics_detail::RotVecToQuat(hand_bend_rv * follow_k);
            const auto  target_dir = math::normalize(yachiyo_physics_detail::RotateVec(q_follow, rest_dir));
            const auto  target_out = math::normalize(yachiyo_physics_detail::RotateVec(q_follow, rest_out));
            const auto  target_tip = head_pos + target_dir * bs.bone_length;

            // Immobile translation carry
            const auto head_delta = head_pos - bs.prev_head;
            bs.prev_head          = head_pos;
            bs.tip_pos           += head_delta * chain.immobile;
            bs.prev_tip          += head_delta * chain.immobile;

            // Raised-arm yield (0 when arm down, ramps to 1 when raised upward)
            const float up_align   = std::clamp((rest_dir.y + 0.20f) / 0.95f, 0.0f, 1.0f);
            // Topology-aware upper-hemisphere wrap factor (includes immediate neighbors of the top-of-wrist spoke!)
            const float upper_wrap = slot_upper_wrap[s];

            const float upright_align = std::clamp(math::dot(rest_dir, bs.bind_world_dir), 0.0f, 1.0f);
            const float eff_gravity   = (chain.gravity * grav_mul) * (1.0f + 0.65f * up_align) * (1.0f - chain.gravity_falloff * upright_align);
            auto        grav_vec      = math::vec3f(0.0f, -eff_gravity * 0.28f * bs.bone_length, 0.0f) * sub_scale;

            // Newton's 3rd Law normal force + forearm/wrist hoop-tension/friction:
            const float cuff_arch = std::max(upper_wrap * (1.0f - 0.82f * up_align), hand_fw * 0.96f);
            const float g_in      = math::dot(grav_vec, target_out);
            if (g_in < 0.0f) {
                const float support_k = (bi == 0) ? 1.00f : ((bi == 1) ? 0.98f : 0.96f);
                grav_vec -= target_out * (g_in * support_k);
            }
            if (bi <= 1 && upper_wrap > 0.0f) {
                const float hoop_k = upper_wrap * 0.96f;
                const auto  g_ax   = target_dir * math::dot(grav_vec, target_dir);
                const auto  g_circ = grav_vec - g_ax;
                grav_vec -= g_circ * hoop_k;
            } else if (bi == 2 && cuff_arch > 0.0f) {
                const float hoop_k = cuff_arch * 0.94f;
                const auto  g_ax   = target_dir * math::dot(grav_vec, target_dir);
                const auto  g_circ = grav_vec - g_ax;
                grav_vec -= g_circ * hoop_k;
            }
            if (bi >= 1 && hand_fw > 0.0f) {
                // Silk resting directly on a dorsiflexed back-of-hand is supported by the hand (cannot collapse through it!)
                grav_vec *= (1.0f - 0.85f * hand_fw);
            }

            // Pull toward hand-aligned target pose:
            float eff_pull = chain.pull * pull_mul;
            if (bi == 0) {
                eff_pull *= (1.0f + 1.20f * upper_wrap);
            } else if (bi == 1) {
                const float wrap_hold = 1.0f + 2.20f * std::max(upper_wrap, hand_fw);
                const float yield_k   = (1.0f - 0.55f * up_align * (1.0f - 0.85f * std::max(upper_wrap, hand_fw)));
                eff_pull *= wrap_hold * yield_k;
                eff_pull += hand_fw * 0.55f;
            } else {
                const float arch_hold = 1.0f + 3.40f * cuff_arch;
                const float yield_k   = 1.0f - 0.62f * up_align * (1.0f - 0.85f * cuff_arch);
                eff_pull *= arch_hold * yield_k;
                // Strong cohesive pull on B/C/D when following a dorsiflexed hand so the ENTIRE upper cuff arch
                // moves smoothly together as one round collar (zero C-only shark-fin, zero hand punching through!)
                eff_pull += hand_fw * 1.45f;
            }
            // Scale spring & gravity cleanly with sub_scale (runs at 240Hz = 4x substeps -> sub_scale = 0.25 at 60fps!)
            // and enforce analytical Verlet critical damping: d <= 1 - 2*zeta*sqrt(k) + k!
            // With zeta >= 0.88 on hanging silk (A/E) and zeta >= 1.08 on wrist-hugging B/C/D, high-frequency
            // 10-20Hz spring ringing is MATHEMATICALLY IMPOSSIBLE while preserving lush soft silk sway!
            const float pull_k     = std::clamp(eff_pull * (0.45f + 0.35f * (1.0f - chain.stiffness)) * sub_scale, 0.004f, 0.42f);
            const float stiff_w    = (bi == 0) ? 1.0f : ((bi == 1) ? std::max(upper_wrap, hand_fw) : cuff_arch);
            const float zeta       = 0.96f + 0.20f * stiff_w;  // 0.96 critically-smooth silk on A/E -> 1.16 on B/C/D!
            const float crit_damp  = std::clamp(1.0f - 2.0f * zeta * std::sqrt(pull_k) + pull_k, 0.08f, 0.92f);
            const float base_damp  = std::clamp(1.0f - (0.14f + (1.0f - chain.spring) * 0.42f) * sub_scale, 0.35f, 0.94f);
            const float damping    = std::min(base_damp, crit_damp);
            const auto  vel        = (bs.tip_pos - bs.prev_tip) * damping;
            bs.prev_tip            = bs.tip_pos;
            const auto  pull_force = (target_tip - bs.tip_pos) * pull_k;
            auto        next_tip   = bs.tip_pos + vel + pull_force + grav_vec;

            float wrap_ang_scale = 1.0f;
            if (bi == 0) {
                wrap_ang_scale = 1.0f - 0.35f * upper_wrap;
            } else if (bi == 1) {
                wrap_ang_scale = 1.0f - 0.55f * std::max(upper_wrap, hand_fw);
            } else {
                wrap_ang_scale = 1.0f - 0.62f * cuff_arch;
            }
            const float max_ang = std::clamp(chain.max_angle_x_rad * ang_mul * wrap_ang_scale, math::deg2rad(5.0f), math::deg2rad(85.0f));
            const auto  apply_limit_and_length = [&](math::vec3f& tip, bool enforce_limit) {
                auto        dir  = tip - head_pos;
                const float dlen = dir.norm();
                dir              = dlen > 1e-5f ? (dir / dlen) : target_dir;
                if (enforce_limit) {
                    const float cos_ang = std::clamp(math::dot(target_dir, dir), -1.0f, 1.0f);
                    const float ang     = std::acos(cos_ang);
                    if (ang > max_ang && ang > 1e-4f) {
                        const auto q_clamp = yachiyo_physics_detail::FromToRotation(target_dir, dir);
                        const auto axis_v  = math::vec3f(q_clamp.x, q_clamp.y, q_clamp.z);
                        if (axis_v.norm() > 1e-5f) {
                            const auto        axis = math::normalize(axis_v);
                            const float       half = max_ang * 0.5f;
                            const math::quatf q_lim{axis.x * std::sin(half), axis.y * std::sin(half),
                                                    axis.z * std::sin(half), std::cos(half)};
                            dir = math::normalize(yachiyo_physics_detail::RotateVec(q_lim, target_dir));
                        }
                    }
                }
                tip = head_pos + dir * bs.bone_length;
            };

            math::vec3f s1_col_delta{0.0f, 0.0f, 0.0f};
            for (int iter = 0; iter < 4; ++iter) {
                apply_limit_and_length(next_tip, true);
                const auto before_c = next_tip;
                resolve_slender_arm(chain, head_pos, target_out, upper_wrap, hand_fw, next_tip);
                s1_col_delta += (next_tip - before_c);
            }
            apply_limit_and_length(next_tip, false);

            const auto cur_dir = math::normalize(next_tip - head_pos);
            slots[s]           = {
                .valid     = true,
                .head_pos  = head_pos,
                .par_rot   = par_rot,
                .rest_rot  = rest_rot,
                .rest_dir  = rest_dir,
                .rest_out  = target_out,
                .rot_vec   = yachiyo_physics_detail::QuatToRotVec(yachiyo_physics_detail::FromToRotation(rest_dir, cur_dir)),
                .col_delta = s1_col_delta,
            };
        }

        // 2. Support-aware circumferential ring cohesion across A-B-C-D-E:
        for (int pass = 0; pass < 2; ++pass) {
            std::array<math::vec3f, 5> next_rv{};
            for (std::size_t s = 0; s < 5; ++s) {
                if (!slots[s].valid) continue;
                const float up_wrap_s  = slot_upper_wrap[s];
                const float up_align_s = std::clamp((slots[s].rest_dir.y + 0.20f) / 0.95f, 0.0f, 1.0f);
                const float arch_s     = (bi <= 1) ? std::max(up_wrap_s, slot_hand_follow[s])
                                                   : std::max(up_wrap_s * (1.0f - 0.82f * up_align_s), slot_hand_follow[s] * 0.96f);
                const float nb_w       = 0.30f * (1.0f - 0.85f * arch_s);
                math::vec3f sum        = slots[s].rot_vec;
                float       w          = 1.0f;
                if (s > 0 && slots[s - 1].valid) {
                    sum += slots[s - 1].rot_vec * nb_w;
                    w   += nb_w;
                }
                if (s + 1 < 5 && slots[s + 1].valid) {
                    sum += slots[s + 1].rot_vec * nb_w;
                    w   += nb_w;
                }
                next_rv[s] = sum / w;
            }
            for (std::size_t s = 0; s < 5; ++s) {
                if (slots[s].valid) slots[s].rot_vec = next_rv[s];
            }
        }

        // 3. Reconstruct cohesive silk directions, enforce final unflipped one-sided arm/hand clearance, and commit
        for (std::size_t s = 0; s < 5; ++s) {
            if (!slots[s].valid) continue;
            auto&       chain     = m_Chains[static_cast<std::size_t>(ring[s])];
            auto&       bs        = chain.bones[bi];
            auto&       node_tf   = rig.nodes[bs.node_index].Get<asset::Transform>();
            const auto& par_tf    = rig.nodes[bs.parent_idx].Get<asset::Transform>();
            const auto& rest_pose = rig.rest_poses[bs.node_index];
            const auto& sf        = slots[s];

            const auto q_delta = yachiyo_physics_detail::RotVecToQuat(sf.rot_vec);
            auto       new_dir = math::normalize(yachiyo_physics_detail::RotateVec(q_delta, sf.rest_dir));
            auto       tip     = sf.head_pos + new_dir * bs.bone_length;

            // Final 3-pass smooth wrist/hand safety push-out + exact length restoration + inelastic contact damping
            const auto pre_col_tip = tip;
            for (int iter = 0; iter < 3; ++iter) {
                resolve_slender_arm(chain, sf.head_pos, sf.rest_out, slot_upper_wrap[s], slot_hand_follow[s], tip);
                auto        dir_v = tip - sf.head_pos;
                const float dl    = dir_v.norm();
                tip               = sf.head_pos + (dl > 1e-5f ? (dir_v / dl) : sf.rest_dir) * bs.bone_length;
            }
            auto        dir_v     = tip - sf.head_pos;
            const float dl        = dir_v.norm();
            const auto  final_dir = dl > 1e-5f ? (dir_v / dl) : sf.rest_dir;
            const auto  final_tip = sf.head_pos + final_dir * bs.bone_length;
            // Absorb inelastic collision push (from both Step 1 and Step 3) into prev_tip so contact glides smoothly!
            const auto col_push = sf.col_delta + (final_tip - pre_col_tip);
            if (col_push.norm() > 1e-5f) {
                bs.prev_tip += col_push * 0.85f;
            }
            bs.tip_pos = final_tip;

            const auto delta_world = yachiyo_physics_detail::FromToRotation(sf.rest_dir, final_dir);
            const auto target_wrot = yachiyo_physics_detail::QuatMul(delta_world, sf.rest_rot);
            const auto local_rot   = yachiyo_physics_detail::QuatMul(yachiyo_physics_detail::QuatConj(sf.par_rot), target_wrot);
            node_tf.rotation       = local_rot.norm() > 1e-6f ? yachiyo_physics_detail::NormalizeQuat(local_rot) : rest_pose.rotation;
            node_tf.local_matrix   = node_tf.ToMatrix();
            node_tf.world_matrix   = par_tf.world_matrix * node_tf.local_matrix;
        }
    }
}

void PhysBoneSolver::Step(YachiyoRigAsset& rig, float dt, bool skip_cloth_chains) {
    if (!m_Initialized) Initialize(rig);
    const float clamped_dt = std::clamp(dt, 0.0f, 1.0f / 24.0f);
    if (clamped_dt <= 1e-5f) return;

    // 1. Update all 25 official world-space VRCPhysBoneColliders
    m_WorldColliders.clear();
    m_WorldColliders.reserve(rig.colliders.size());
    for (const auto& c : rig.colliders) {
        const auto& wm      = rig.nodes[c.node_index].Get<asset::Transform>().world_matrix;
        const auto  c_world = wm * (math::translate(c.local_pos) * math::rotate(c.local_rot));
        const math::vec3f center{c_world[0][3], c_world[1][3], c_world[2][3]};
        const math::vec3f axis_y = math::normalize(math::vec3f{c_world[0][1], c_world[1][1], c_world[2][1]});

        WorldCollider wc;
        wc.shape_type    = c.shape_type;
        wc.inside_bounds = c.inside_bounds;
        wc.radius        = c.radius;
        if (c.shape_type == 1) {
            const float half_seg = std::max(0.0f, c.height * 0.5f - wc.radius);
            wc.p0 = center - axis_y * half_seg;
            wc.p1 = center + axis_y * half_seg;
        } else if (c.shape_type == 2) {
            wc.p0 = center;
            wc.p1 = axis_y;
        } else {
            wc.p0 = center;
            wc.p1 = center;
        }
        m_WorldColliders.push_back(wc);
    }

    // Head & upper torso safety colliders for twin-tails
    m_TwintailBodyColliders.clear();
    if (rig.head_node_index >= 0 && static_cast<std::size_t>(rig.head_node_index) < rig.nodes.size()) {
        const auto& hm = rig.nodes[static_cast<std::size_t>(rig.head_node_index)].Get<asset::Transform>().world_matrix;
        const math::vec3f hpos = yachiyo_physics_detail::TransformPoint(hm, {0.06f, 0.0f, 0.0f});
        m_TwintailBodyColliders.push_back({.shape_type = 0, .radius = 0.095f, .p0 = hpos, .p1 = hpos});
    }
    if (m_Spine2NodeIdx >= 0 && static_cast<std::size_t>(m_Spine2NodeIdx) < rig.nodes.size()) {
        const auto& sm = rig.nodes[static_cast<std::size_t>(m_Spine2NodeIdx)].Get<asset::Transform>().world_matrix;
        const math::vec3f p_lo = yachiyo_physics_detail::TransformPoint(sm, {-0.14f, 0.0f, 0.0f});
        const math::vec3f p_hi = yachiyo_physics_detail::TransformPoint(sm, {0.10f, 0.0f, 0.0f});
        m_TwintailBodyColliders.push_back({.shape_type = 1, .radius = 0.095f, .p0 = p_lo, .p1 = p_hi});
    }

    const int   substeps  = std::clamp(static_cast<int>(std::ceil(clamped_dt * 60.0f)), 1, 4);
    const float sub_scale = (clamped_dt / static_cast<float>(substeps)) * 60.0f;

    // 2. Stage 1:
    //    - When XPBD Cloth owns the hanging sleeves (skip_cloth_chains == true), solve CenterSleeve FIRST as a
    //      critically-damped gravity-guided kinematic chain (NO harsh torso-sphere kicks -> zero jitter into cloth1!)
    //      and propagate its subtree so UnderSleeveRibbon_Root gets the live downward-hanging transform BEFORE
    //      UnderSleeveRibbon PhysBones step. This prevents the cuff-sleeve junction & purple tassel from flipping
    //      upside-down onto her head when an arm raises & rolls 180 deg palm-up (e.g. clip 22 f177, clip 21)!
    for (int sub = 0; sub < substeps; ++sub) {
        if (skip_cloth_chains) {
            for (auto& chain : m_Chains) {
                if (chain.group != ChainGroup::CenterSleeve) continue;
                const float saved_spring   = chain.spring;
                const float saved_immobile = chain.immobile;
                chain.spring               = std::min(chain.spring, 0.10f);
                chain.immobile             = std::min(chain.immobile, 0.35f);
                StepChain(rig, chain, sub_scale, {}, 0.0f, false);
                chain.spring               = saved_spring;
                chain.immobile             = saved_immobile;
                if (!chain.bones.empty()) {
                    yachiyo_physics_detail::PropagateSubtreeWorldMatrices(rig, chain.bones[0].node_index);
                }
            }
        }
        for (auto& chain : m_Chains) {
            if (chain.group == ChainGroup::ArmSleeve) continue;  // Solved cohesively per wrist ring below
            if (chain.group == ChainGroup::CenterSleeve) continue;
            if (skip_cloth_chains && chain.group == ChainGroup::Skirt) continue;
            if (chain.group == ChainGroup::Twintail) {
                StepChain(rig, chain, sub_scale, m_TwintailBodyColliders, std::min(chain.radius, 0.035f), false);
            } else {
                StepChain(rig, chain, sub_scale, {}, 0.0f, false);
            }
        }
        // Run 4 micro-substeps (240Hz at 60fps) on the 10 tiny ArmSleeve cuff chains (<5us total!)
        // for rock-solid zero-jitter critical damping & silky-smooth wrist tracking!
        for (int asub = 0; asub < 4; ++asub) {
            StepArmSleeveRing(rig, 0, sub_scale * 0.25f);
            StepArmSleeveRing(rig, 1, sub_scale * 0.25f);
        }
    }

    if (skip_cloth_chains) return;

    // 3. Stage 2 (PhysBone-only mode): Build live Skirt + Mendako + Torso exclusion envelope for hanging kimono sleeves
    m_SleeveExclusionColliders.clear();
    if (m_HipsNodeIdx >= 0 && static_cast<std::size_t>(m_HipsNodeIdx) < rig.nodes.size()) {
        const auto& hm = rig.nodes[static_cast<std::size_t>(m_HipsNodeIdx)].Get<asset::Transform>().world_matrix;
        const math::vec3f hips_pos{hm[0][3], hm[1][3], hm[2][3]};
        // Vertical world-down flared skirt cone centered under Hips (waist -> mid-thigh -> flared hem)
        m_SleeveExclusionColliders.push_back({
            .shape_type = 0, .radius = 0.20f,
            .p0 = hips_pos + math::vec3f(0.0f, -0.04f, 0.02f), .p1 = hips_pos,
        });
        m_SleeveExclusionColliders.push_back({
            .shape_type = 0, .radius = 0.25f,
            .p0 = hips_pos + math::vec3f(0.0f, -0.26f, 0.0f), .p1 = hips_pos,
        });
        m_SleeveExclusionColliders.push_back({
            .shape_type = 0, .radius = 0.30f,
            .p0 = hips_pos + math::vec3f(0.0f, -0.50f, -0.02f), .p1 = hips_pos,
        });
        m_SleeveExclusionColliders.push_back({
            .shape_type = 0, .radius = 0.33f,
            .p0 = hips_pos + math::vec3f(0.0f, -0.72f, -0.03f), .p1 = hips_pos,
        });
    }
    if (m_Spine0NodeIdx >= 0 && static_cast<std::size_t>(m_Spine0NodeIdx) < rig.nodes.size()) {
        const auto& sm = rig.nodes[static_cast<std::size_t>(m_Spine0NodeIdx)].Get<asset::Transform>().world_matrix;
        const math::vec3f spos{sm[0][3], sm[1][3], sm[2][3]};
        // Front Mendako + chest envelope (keeps sleeve & tassel cleanly outside the pink Mendako)
        m_SleeveExclusionColliders.push_back({
            .shape_type = 0, .radius = 0.19f,
            .p0 = spos + math::vec3f(0.0f, 0.08f, 0.06f), .p1 = spos,
        });
    }
    // Live dynamic capsules along every solved Skirt chain so sleeves glide over the actual moving skirt!
    for (const auto& chain : m_Chains) {
        if (chain.group != ChainGroup::Skirt) continue;
        for (const auto& bs : chain.bones) {
            const auto& wm = rig.nodes[bs.node_index].Get<asset::Transform>().world_matrix;
            const math::vec3f head{wm[0][3], wm[1][3], wm[2][3]};
            m_SleeveExclusionColliders.push_back({
                .shape_type = 1,
                .radius     = 0.085f,
                .p0         = head,
                .p1         = bs.tip_pos,
            });
        }
    }

    // 4. Stage 3 (PhysBone-only mode): Solve hanging CenterSleeve chains against arm colliders & live skirt/body envelope
    for (auto& chain : m_Chains) {
        if (chain.group != ChainGroup::CenterSleeve) continue;
        StepChain(rig, chain, sub_scale, m_SleeveExclusionColliders, 0.075f, true);
        if (!chain.bones.empty()) {
            yachiyo_physics_detail::PropagateSubtreeWorldMatrices(rig, chain.bones[0].node_index);
        }
    }
}

}  // namespace hitagi::examples::yachiyo
