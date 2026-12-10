export module yachiyo_showcase:cloth_sim;

import std;
import core;
import math;
import utils;
import gfx;
import asset;
import :asset_loader;

export namespace hitagi::examples::yachiyo {

// Production-Grade Single-Layer Proxy Substepped Cloth Simulator
// Supports:
//   - GPU Compute XPBD (600 Hz Graph-Colored Parallel XPBD in DX12/Vulkan RenderGraph)
//   - CPU reference XPBD path (--cpu-cloth) for A/B telemetry & parity verification.
class YachiyoClothSim {
public:
    ~YachiyoClothSim();
    void Initialize(const YachiyoRigAsset& rig, const asset::ResourceLoadContext& resources, bool use_gpu = true);
    void Reset(const YachiyoRigAsset& rig);
    void Step(const YachiyoRigAsset& rig, float dt);

    // GPU Compute Real-Time Path (600 Hz XPBD in RenderGraph)
    auto IsGpuMode() const noexcept -> bool { return m_UseGpu; }
    void RequestReset() noexcept { m_GpuResetPending = true; }
    void PrepareGpuStep(const YachiyoRigAsset& rig, float dt);
    void PrepareGpuReset(const YachiyoRigAsset& rig, double anim_time);
    void BuildComputePass(rg::RenderGraph& graph, const asset::ResourceLoadContext& resources);

    auto HasClothBuffers(std::size_t mesh_index) const noexcept -> bool;
    auto GetPositionBuffer(std::size_t mesh_index) const noexcept -> const std::shared_ptr<gfx::GPUBuffer>&;
    auto GetNormalBuffer(std::size_t mesh_index) const noexcept -> const std::shared_ptr<gfx::GPUBuffer>&;
    auto GetFramePositionHandle(std::size_t mesh_index) const noexcept -> rg::GPUBufferHandle;
    auto GetFrameNormalHandle(std::size_t mesh_index) const noexcept -> rg::GPUBufferHandle;
    auto HasOutlineIndexBuffer(std::size_t mesh_index) const noexcept -> bool;
    auto GetOutlineIndexBuffer(std::size_t mesh_index) const noexcept -> const std::shared_ptr<gfx::GPUBuffer>&;
    auto GetOutlineSubmeshRange(std::size_t mesh_index, std::size_t submesh_index) const noexcept
        -> std::pair<std::size_t, std::size_t>;

private:
    struct DistConstraint {
        std::uint32_t i          = 0;
        std::uint32_t j          = 0;
        float         rest_len   = 0.0f;
        float         compliance = 0.0f;
        float         lambda     = 0.0f;
    };

    struct PouchPair {
        std::uint32_t front_idx = 0;
        std::uint32_t back_idx  = 0;
        float         min_dist  = 0.015f;
        float         max_dist  = 0.045f;
    };

    struct LraTether {
        std::uint32_t particle = 0;
        std::uint32_t anchor   = 0;
        float         max_len  = 0.0f;
    };

    struct InteriorEdge {
        std::uint32_t a             = 0;
        std::uint32_t b             = 0;
        std::uint32_t opp0          = 0;
        std::uint32_t opp1          = 0;
        float         bind_dihedral = 0.0f;
        float         compliance    = 0.08f;
        float         lambda        = 0.0f;
    };

    // Binds an inner-lining render vertex rigidly to an outer simulated triangle in its orthonormal (T, B, N) frame
    struct CageBinding {
        std::uint32_t render_v = 0;
        std::uint32_t sim_a    = 0;
        std::uint32_t sim_b    = 0;
        std::uint32_t sim_c    = 0;
        float         bary_u   = 1.0f;
        float         bary_v   = 0.0f;
        float         bary_w   = 0.0f;
        float         off_t    = 0.0f;
        float         off_b    = 0.0f;
        float         off_n    = -0.0022f;
        float         nrm_t      = 0.0f;
        float         nrm_b      = 0.0f;
        float         nrm_n      = -1.0f;
        float         skin_blend = 1.0f;
    };

    // Zero-lever-arm rigid-delta binding for 3D braided UnderSleeveRibbon tassels:
    // Applies smooth cloth anchor displacement onto the tassel's exact skinned pose (0% rotation spike!)
    struct TasselBinding {
        std::uint32_t render_v   = 0;
        std::uint32_t anchor_sim = 0;
    };

    struct WorldCollider {
        std::uint32_t shape_type    = 0;  // 0=Sphere, 1=Capsule, 2=Plane
        bool          inside_bounds = false;
        std::uint8_t  layer_mask    = 3u; // bit0=sleeves(cloth1), bit1=skirt(cloth2)
        float         radius        = 0.05f;
        math::vec3f   p0            = {0.0f, 0.0f, 0.0f};
        math::vec3f   p1            = {0.0f, 0.0f, 0.0f};
    };

    struct ClothMesh {
        std::size_t   mesh_index    = 0;
        bool          is_sleeve     = false;  // true=cloth1 (sleeves), false=cloth2 (skirt)
        std::uint32_t render_vcount = 0;
        std::uint32_t sim_vcount    = 0;

        // Per-render-vertex role: 0 = rigid skinned, 1 = outer proxy simulated, 2 = solidify cage-bound inner lining
        std::vector<std::uint8_t>  render_role;
        std::vector<std::uint32_t> render_to_sim;     // valid when render_role == 1 (else 0xFFFFFFFF)
        std::vector<std::uint32_t> sim_rep_render;    // representative render vertex per proxy particle
        std::vector<std::uint32_t> sim_island_id;     // original triangle island id per proxy particle
        std::vector<std::uint32_t> indices;           // original render triangle indices
        std::vector<std::uint32_t>              sim_tris;          // proxy outer triangle indices (3 per tri)
        std::vector<float>                      sim_tri_bind_area; // bind-pose area per proxy triangle
        std::vector<std::vector<std::uint32_t>> sim_adj;           // 1-ring proxy adjacency for smooth normals
        std::vector<math::vec3f>   bind_pos;
        std::vector<math::vec3f>   bind_nrm;
        std::vector<math::vec4u>   blend_idx;
        std::vector<math::vec4f>   blend_wgt;

        // Rigid Mendako/Obi collider surface (render vertex indices on cloth1 weighted to Acs_Obi)
        std::vector<std::uint32_t> obi_render_verts;

        // Outer-layer ordering on skirt: outer_over_inner[islandA * num_islands + islandB] == 1 means islandA lies outside islandB
        std::uint32_t             num_islands = 0;
        std::vector<std::uint8_t> island_outside_matrix;

        // Solidify cage bindings for inner lining & back wall vertices + zero-lever tassel bindings
        std::vector<CageBinding>   cage_bindings;
        std::vector<TasselBinding> tassel_bindings;

        // Per-proxy-particle simulation state
        std::vector<math::vec3f>   pos;
        std::vector<math::vec3f>   prev_pos;
        std::vector<math::vec3f>   vel;
        std::vector<math::vec3f>   skin_pos_prev;
        std::vector<math::vec3f>   skin_pos_curr;
        std::vector<math::vec3f>   skin_nrm_curr;
        std::vector<math::vec3f>   sim_bind_pos;      // bind-pose proxy positions (mid-surface for single-sheet sleeves!)
        std::vector<float>         sim_kappa;         // 1-ring curvature for anti-caustic thickness compression
        std::vector<math::vec3f>   sim_nrm;
        std::vector<float>         inv_mass;
        std::vector<float>         sim_mask;
        std::vector<float>         anim_compliance;
        std::vector<float>         max_deviation;
        std::vector<std::uint32_t> dynamic_indices;
        std::vector<std::uint32_t> c2c_outer_indices; // skirt dynamic verts whose island lies outside another island
        std::vector<float>         sim_wall_sign;     // cloth1: +1 = Front Outer wall, -1 = Back Outer wall

        // XPBD constraints
        std::vector<DistConstraint> stretch_constraints;
        std::vector<DistConstraint> bend_constraints;
        std::vector<DistConstraint> pouch_constraints;
        std::vector<PouchPair>      pouch_pairs;
        std::vector<LraTether>      lra_tethers;
        std::vector<InteriorEdge>   interior_edges;

        struct ColorBatch {
            std::uint32_t offset = 0;
            std::uint32_t count  = 0;
        };

        // Output CPU & GPU buffers
        std::vector<math::vec3f>                        out_pos;
        std::vector<math::vec3f>                        out_nrm;
        std::shared_ptr<gfx::GPUBuffer>                 gpu_pos;
        std::shared_ptr<gfx::GPUBuffer>                 gpu_nrm;
        std::shared_ptr<gfx::GPUBuffer>                 gpu_outline_indices;
        std::vector<std::pair<std::size_t, std::size_t>> outline_submesh_ranges;

        // GPU Compute XPBD resources (Graph-Colored parallel batches + VRAM buffers)
        std::vector<ColorBatch> stretch_batches;
        std::vector<ColorBatch> bend_batches;
        std::vector<ColorBatch> slat_batches;
        std::vector<ColorBatch> dihedral_batches;
        std::vector<ColorBatch> pouch_batches;

        std::shared_ptr<gfx::GPUBuffer> gpu_bind_pos;
        std::shared_ptr<gfx::GPUBuffer> gpu_bind_nrm;
        std::shared_ptr<gfx::GPUBuffer> gpu_blend_idx;
        std::shared_ptr<gfx::GPUBuffer> gpu_blend_wgt;
        std::shared_ptr<gfx::GPUBuffer> gpu_render_meta;
        std::shared_ptr<gfx::GPUBuffer> gpu_sim_meta;
        std::shared_ptr<gfx::GPUBuffer> gpu_sim_bind_pos;
        std::shared_ptr<gfx::GPUBuffer> gpu_sim_tris;
        std::shared_ptr<gfx::GPUBuffer> gpu_incident_tris;
        std::shared_ptr<gfx::GPUBuffer> gpu_sim_adj_ranges;
        std::shared_ptr<gfx::GPUBuffer> gpu_sim_adj_indices;
        std::shared_ptr<gfx::GPUBuffer> gpu_stretch_constraints;
        std::shared_ptr<gfx::GPUBuffer> gpu_bend_constraints;
        std::shared_ptr<gfx::GPUBuffer> gpu_slat_constraints;
        std::shared_ptr<gfx::GPUBuffer> gpu_dihedral_edges;
        std::shared_ptr<gfx::GPUBuffer> gpu_pouch_pairs;
        std::shared_ptr<gfx::GPUBuffer> gpu_cage_bindings;
        std::shared_ptr<gfx::GPUBuffer> gpu_tassel_bindings;
        std::shared_ptr<gfx::GPUBuffer> gpu_c2c_outer_indices;
        std::shared_ptr<gfx::GPUBuffer> gpu_island_outside;

        // Persistent GPU simulation state buffers (StorageWrite)
        std::shared_ptr<gfx::GPUBuffer> gpu_sim_pos;
        std::shared_ptr<gfx::GPUBuffer> gpu_sim_prev_pos;
        std::shared_ptr<gfx::GPUBuffer> gpu_sim_vel;
        std::shared_ptr<gfx::GPUBuffer> gpu_skin_pos_prev;
        std::shared_ptr<gfx::GPUBuffer> gpu_skin_pos_curr;
        std::shared_ptr<gfx::GPUBuffer> gpu_skin_nrm_curr;
        std::shared_ptr<gfx::GPUBuffer> gpu_sim_nrm;
        std::shared_ptr<gfx::GPUBuffer> gpu_sim_nrm_tmp;
        std::shared_ptr<gfx::GPUBuffer> gpu_stretch_lambda;
        std::shared_ptr<gfx::GPUBuffer> gpu_slat_lambda;
        std::shared_ptr<gfx::GPUBuffer> gpu_dihedral_lambda;

        // Per-frame CPU-side joint palette & transient RenderGraph vertex handles
        std::vector<math::mat4f> frame_palette;
        rg::GPUBufferHandle      frame_out_pos{};
        rg::GPUBufferHandle      frame_out_nrm{};
    };

    struct SpatialHash {
        static constexpr std::uint32_t kTableSize = 4096u;
        float                          cell_size  = 0.030f;
        std::vector<std::uint32_t>     head;
        std::vector<std::uint32_t>     next;
        std::vector<std::uint32_t>     tag;      // 1=skirt outer proxy, 2=mendako/obi rigid
        std::vector<std::uint32_t>     part_id;

        void Clear(std::size_t reserve_entries) {
            head.assign(kTableSize, 0xFFFFFFFFu);
            next.clear();
            tag.clear();
            part_id.clear();
            next.reserve(reserve_entries);
            tag.reserve(reserve_entries);
            part_id.reserve(reserve_entries);
        }

        auto HashCoord(std::int32_t x, std::int32_t y, std::int32_t z) const noexcept -> std::uint32_t {
            const std::uint32_t h = (static_cast<std::uint32_t>(x) * 73856093u) ^
                                    (static_cast<std::uint32_t>(y) * 19349663u) ^
                                    (static_cast<std::uint32_t>(z) * 83492791u);
            return h & (kTableSize - 1u);
        }

        void Insert(const math::vec3f& p, std::uint32_t t, std::uint32_t pid) {
            const auto cx  = static_cast<std::int32_t>(std::floor(p.x / cell_size));
            const auto cy  = static_cast<std::int32_t>(std::floor(p.y / cell_size));
            const auto cz  = static_cast<std::int32_t>(std::floor(p.z / cell_size));
            const auto b   = HashCoord(cx, cy, cz);
            const auto idx = static_cast<std::uint32_t>(part_id.size());
            tag.push_back(t);
            part_id.push_back(pid);
            next.push_back(head[b]);
            head[b] = idx;
        }
    };

    void BuildClothMesh(const YachiyoRigAsset& rig, std::size_t mesh_index, bool is_sleeve,
                        const asset::ResourceLoadContext& resources);
    void BuildGpuClothResources(ClothMesh& cm, const asset::ResourceLoadContext& resources);
    void EnsureGpuPipelines(const asset::ResourceLoadContext& resources);
    void ComputeJointPalette(const YachiyoRigAsset& rig, ClothMesh& cm) const;
    void ComputeKinematicTargets(const YachiyoRigAsset& rig, ClothMesh& cm, bool copy_to_prev);
    void GatherBodyColliders(const YachiyoRigAsset& rig, std::vector<WorldCollider>& out) const;
    void UpdateProxyNormals(ClothMesh& cm);
    void ApplyAerodynamicDrag(ClothMesh& cm, float dt_sub);
    void SolveDistanceConstraints(ClothMesh& cm, std::vector<DistConstraint>& list, float inv_dt2,
                                  float rayleigh_gamma, bool blend_seam_rest, bool reverse_sweep = false);
    void SolveUnilateralStretch(ClothMesh& cm, const std::vector<DistConstraint>& list, bool reverse_sweep = false);
    void SolveDihedralConstraints(ClothMesh& cm, float inv_dt2, float rayleigh_gamma, bool reverse_sweep = false);
    void SolveSleevePouchConstraints(ClothMesh& cm, float relax);
    void SolveClothToCloth(float relax);
    void DeformCageAndUpload(ClothMesh& cm);
    void RecordJitterTelemetry();

    struct JitterMeshStats {
        bool                     has_prev1 = false;
        bool                     has_prev2 = false;
        std::vector<math::vec3f> prev1_pos, prev2_pos;
        std::vector<math::vec3f> prev1_skin, prev2_skin;
        std::vector<math::vec3f> prev1_out, prev2_out;
        std::vector<math::vec3f> prev1_nrm, prev2_nrm;
        std::vector<float>       v_d2_sum;       // sum of ||d2 rel|| per proxy vertex
        std::vector<float>       v_dnrm_max;     // max d2_normal_ang per proxy vertex
        std::vector<float>       v_cage_max;     // max d2_cage_bound per cage binding
        std::vector<float>       v_flip_sum;     // sum of reversal ping-pong amplitude per proxy vertex
        std::vector<std::uint32_t> v_flip_cnt;
        std::vector<float>       all_d2_pos_mm;  // samples of ||d2 p|| in mm (proxy dynamic)
        std::vector<float>       all_d2_skin_mm; // samples of ||d2 skin|| in mm (baseline)
        std::vector<float>       all_d2_rel_mm;  // samples of ||d2 (p - skin)|| in mm
        std::vector<float>       all_d2_cage_mm; // samples of ||d2 out_pos|| in mm (cage-bound inner/back/ribbon)
        std::vector<float>       all_dnrm_deg;   // samples of ||d2 nrm|| in degrees
        // Softness / Drape & Curvature metrics (anti-steel-plate objective)
        std::vector<float>       all_drape_mm;   // ||pos - skin_pos|| in mm (mask > 0.5)
        std::vector<float>       all_drop_y_mm;  // (skin_pos.y - pos.y) in mm (gravity drape, mask > 0.5)
        std::vector<float>       all_bend_deg;   // |dihedral_live - dihedral_bind| in degrees
        // Jelly-vs-Silk diagnostics (inextensibility, area preservation, spectral wobble, settle decay)
        std::vector<float>       all_edge_strain_pct; // |len - rest| / rest * 100%
        std::vector<float>       all_area_strain_pct; // |area - bind_area| / bind_area * 100%
        std::vector<float>       late_vel_mm_s;       // ||dr/dt|| in mm/s for frame >= 45
        std::vector<float>       late_d2_rel_mm;      // ||d2 r|| in mm for frame >= 45
        std::vector<std::vector<math::vec3f>> traj_r; // per-frame r(t) = pos - skin for DFT band analysis (mask > 0.7)
        std::uint64_t            flip_events    = 0;
        std::uint64_t            total_samples  = 0;
        double                   flip_amp_sum   = 0.0;
        float                    flip_amp_max   = 0.0f;

        // Per-stage per-substep attribution (max & RMS displacement in mm)
        // [0]=stretch, [1]=bend, [2]=pouch, [3]=anim_drive, [4]=lra, [5]=c2c_layer, [6]=c2c_slv_skt, [7]=body_col
        std::array<double, 8>    stage_sum2{};
        std::array<std::uint64_t, 8> stage_cnt{};
        std::array<float, 8>     stage_max{};
        std::vector<std::array<float, 8>> v_stage_sum;
    };

    std::vector<ClothMesh>       m_Meshes;
    std::vector<JitterMeshStats> m_JitterStats;
    bool                         m_CollectStats = false;
    std::uint64_t                m_StatFrames   = 0;
    std::vector<WorldCollider> m_PrevColliders;
    std::vector<WorldCollider> m_CurrColliders;
    std::vector<WorldCollider> m_SubColliders;
    std::vector<WorldCollider> m_SleeveColliders;
    std::vector<WorldCollider> m_SkirtColliders;
    std::vector<math::vec3f>   m_SmoothNrmBuf;
    SpatialHash                m_Hash;

    std::int32_t m_HipsNodeIdx      = -1;
    std::int32_t m_Spine0NodeIdx    = -1;
    std::int32_t m_Spine2NodeIdx    = -1;
    std::int32_t m_HeadNodeIdx      = -1;
    math::mat4f  m_Spine0InvBind    = math::mat4f::identity();
    math::mat4f  m_Spine2InvBind    = math::mat4f::identity();
    math::mat4f  m_HeadInvBind      = math::mat4f::identity();
    bool         m_HasSpine0InvBind = false;
    bool         m_HasSpine2InvBind = false;
    bool         m_HasHeadInvBind   = false;
    bool         m_Initialized      = false;

    // GPU Compute XPBD state & pipelines
    static constexpr std::size_t kGpuKernelCount = 19;
    bool                         m_UseGpu          = true;
    bool                         m_GpuResetPending = true;
    bool                         m_GpuStepReady    = false;
    float                        m_PendingDt       = 0.0f;
    double                       m_LastResetTime   = -1.0;
    std::uint64_t                m_TotalSubsteps   = 0;
    std::size_t                  m_SleeveMeshIdx   = 0;
    std::size_t                  m_SkirtMeshIdx    = 1;

    std::array<std::shared_ptr<gfx::ComputePipeline>, kGpuKernelCount> m_GpuPipelines;
    std::shared_ptr<gfx::GPUBuffer>                                    m_GpuHashHead;
    std::shared_ptr<gfx::GPUBuffer>                                    m_GpuHashNext;
    std::shared_ptr<gfx::GPUBuffer>                                    m_GpuC2CPosSnap;
};

}  // namespace hitagi::examples::yachiyo

namespace hitagi::examples::yachiyo {

namespace yachiyo_cloth_detail {

struct GridKey {
    std::int64_t x, y, z;
    auto operator==(const GridKey&) const noexcept -> bool = default;
};

struct GridKeyHash {
    auto operator()(const GridKey& k) const noexcept -> std::size_t {
        std::size_t h = static_cast<std::size_t>(k.x) * 73856093ull;
        h ^= static_cast<std::size_t>(k.y) * 19349663ull;
        h ^= static_cast<std::size_t>(k.z) * 83492791ull;
        return h;
    }
};

auto MakeEdgeKey(std::uint32_t a, std::uint32_t b) noexcept -> std::uint64_t {
    const std::uint32_t lo = std::min(a, b);
    const std::uint32_t hi = std::max(a, b);
    return (static_cast<std::uint64_t>(lo) << 32) | static_cast<std::uint64_t>(hi);
}

auto Smoothstep(float e0, float e1, float x) noexcept -> float {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

auto TransformPoint(const math::mat4f& m, const math::vec3f& p) noexcept -> math::vec3f {
    const auto r = m * math::vec4f(p.x, p.y, p.z, 1.0f);
    return {r.x, r.y, r.z};
}

auto TransformDir(const math::mat4f& m, const math::vec3f& v) noexcept -> math::vec3f {
    const auto r = m * math::vec4f(v.x, v.y, v.z, 0.0f);
    return {r.x, r.y, r.z};
}

// Signed dihedral angle (radians) between adjacent triangles (a, b, opp0) and (b, a, opp1)
auto ComputeDihedralAngle(const math::vec3f& pa, const math::vec3f& pb,
                          const math::vec3f& p0, const math::vec3f& p1) noexcept -> float {
    const auto e  = pb - pa;
    const float el = e.norm();
    if (el < 1e-6f) return 0.0f;
    const auto n0 = math::cross(e, p0 - pa);
    const auto n1 = math::cross(p1 - pa, e);
    const float l0 = n0.norm();
    const float l1 = n1.norm();
    if (l0 < 1e-8f || l1 < 1e-8f) return 0.0f;
    const auto  u0  = n0 / l0;
    const auto  u1  = n1 / l1;
    const float c   = std::clamp(math::dot(u0, u1), -1.0f, 1.0f);
    const float s   = math::dot(math::cross(u0, u1), e / el);
    return std::atan2(s, c);
}

// Exact closest point + barycentric coordinates on triangle (a, b, c) (Ericson, Real-Time Collision Detection)
void ClosestPointOnTriangle(const math::vec3f& p, const math::vec3f& a, const math::vec3f& b, const math::vec3f& c,
                            math::vec3f& out_pt, float& out_u, float& out_v, float& out_w) noexcept {
    const auto  ab = b - a;
    const auto  ac = c - a;
    const auto  ap = p - a;
    const float d1 = math::dot(ab, ap);
    const float d2 = math::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) {
        out_pt = a; out_u = 1.0f; out_v = 0.0f; out_w = 0.0f;
        return;
    }

    const auto  bp = p - b;
    const float d3 = math::dot(ab, bp);
    const float d4 = math::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) {
        out_pt = b; out_u = 0.0f; out_v = 1.0f; out_w = 0.0f;
        return;
    }

    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        const float v = d1 / (d1 - d3);
        out_pt = a + ab * v; out_u = 1.0f - v; out_v = v; out_w = 0.0f;
        return;
    }

    const auto  cp = p - c;
    const float d5 = math::dot(ab, cp);
    const float d6 = math::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) {
        out_pt = c; out_u = 0.0f; out_v = 0.0f; out_w = 1.0f;
        return;
    }

    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        const float w = d2 / (d2 - d6);
        out_pt = a + ac * w; out_u = 1.0f - w; out_v = 0.0f; out_w = w;
        return;
    }

    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        out_pt = b + (c - b) * w; out_u = 0.0f; out_v = 1.0f - w; out_w = w;
        return;
    }

    const float denom = 1.0f / (va + vb + vc);
    const float v     = vb * denom;
    const float w     = vc * denom;
    out_u = 1.0f - v - w;
    out_v = v;
    out_w = w;
    out_pt = a + ab * v + ac * w;
}

// Build C0-continuous smooth orthonormal triangle frame (T, B, N) from interpolated vertex normals
// (Eliminates normal-jump cracks/overlaps on offset cage layers like kimono sleeve Back Outer!)
auto BuildSmoothTriFrame(const math::vec3f& a, const math::vec3f& b, const math::vec3f& c,
                         const math::vec3f& na, const math::vec3f& nb, const math::vec3f& nc,
                         float u, float v, float w,
                         math::vec3f& T, math::vec3f& B, math::vec3f& N) noexcept -> bool {
    const auto  e1 = b - a;
    const auto  e2 = c - a;
    auto        n  = na * u + nb * v + nc * w;
    float       nl = n.norm();
    if (nl < 1e-6f) {
        n  = math::cross(e1, e2);
        nl = n.norm();
        if (nl < 1e-8f) return false;
    }
    N = n / nl;

    auto  t_raw = e1 - N * math::dot(e1, N);
    float tl    = t_raw.norm();
    if (tl < 1e-6f) {
        t_raw = e2 - N * math::dot(e2, N);
        tl    = t_raw.norm();
        if (tl < 1e-6f) return false;
    }
    T = t_raw / tl;
    B = math::cross(N, T);
    return true;
}

// Macklin 2019 Velocity-Free Inelastic Contact Stabilization:
// Resolves penetration smoothly without turning depenetration (pen/dt_sub) into rebound velocity!
void ResolveParticleCollider(math::vec3f& p, math::vec3f& vel, float p_radius,
                             std::uint32_t shape_type, bool inside_bounds, float col_radius,
                             const math::vec3f& p0, const math::vec3f& p1,
                             float relax, float friction) noexcept {
    if (inside_bounds) return;

    math::vec3f normal{0.0f, 1.0f, 0.0f};
    float       pen = 0.0f;

    if (shape_type == 0) {
        const auto  diff  = p - p0;
        const float dist2 = math::dot(diff, diff);
        const float min_d = col_radius + p_radius;
        if (dist2 < min_d * min_d) {
            const float dist = std::sqrt(std::max(dist2, 1e-12f));
            normal = dist > 1e-5f ? (diff / dist) : math::vec3f(0.0f, 1.0f, 0.0f);
            pen    = min_d - dist;
        }
    } else if (shape_type == 1) {
        const auto  seg   = p1 - p0;
        const float seg2  = math::dot(seg, seg);
        const float t     = seg2 > 1e-8f ? std::clamp(math::dot(p - p0, seg) / seg2, 0.0f, 1.0f) : 0.0f;
        const auto  close = p0 + seg * t;
        const auto  diff  = p - close;
        const float dist2 = math::dot(diff, diff);
        const float min_d = col_radius + p_radius;
        if (dist2 < min_d * min_d) {
            const float dist = std::sqrt(std::max(dist2, 1e-12f));
            normal = dist > 1e-5f ? (diff / dist) : math::vec3f(0.0f, 1.0f, 0.0f);
            pen    = min_d - dist;
        }
    } else if (shape_type == 2) {
        const auto  rel  = p - p0;
        const float sd   = math::dot(rel, p1);
        const auto  proj = rel - p1 * sd;
        if (math::dot(proj, proj) <= (col_radius + p_radius) * (col_radius + p_radius) && sd < p_radius) {
            normal = p1;
            pen    = p_radius - sd;
        }
    }

    if (pen > 0.0f) {
        const float max_push = (relax > 0.6f) ? 0.012f : 0.005f;
        p += normal * std::min(pen * relax, max_push);
        // Strictly inelastic velocity projection (restitution = 0) + tangential friction:
        const float vn = math::dot(vel, normal);
        if (vn < 0.0f) vel -= normal * vn;
        const auto vt = vel - normal * math::dot(vel, normal);
        vel -= vt * std::clamp(friction, 0.0f, 0.85f);
    }
}

// Exact C++ <-> Slang mirrors for examples/yachiyo-showcase/assets/shaders/yachiyo_cloth.slang
struct GpuSimParticle {
    std::uint32_t rep_render      = 0;
    std::uint32_t island_id       = 0;
    float         inv_mass        = 0.0f;
    float         sim_mask        = 0.0f;
    float         anim_compliance = 0.0f;
    float         max_deviation   = 0.0f;
    std::uint32_t tri_offset      = 0;
    std::uint32_t tri_count       = 0;
    std::uint32_t lra_anchor      = 0xFFFFFFFFu;
    float         lra_max_len     = 0.0f;
    std::uint32_t _pad0           = 0;
    std::uint32_t _pad1           = 0;
};
static_assert(sizeof(GpuSimParticle) == 48);

struct GpuRenderVertMeta {
    std::uint32_t role          = 0;
    std::uint32_t render_to_sim = 0xFFFFFFFFu;
};
static_assert(sizeof(GpuRenderVertMeta) == 8);

struct GpuDistConstraint {
    std::uint32_t i          = 0;
    std::uint32_t j          = 0;
    float         rest_len   = 0.0f;
    float         compliance = 0.0f;
};
static_assert(sizeof(GpuDistConstraint) == 16);

struct GpuDihedralEdge {
    std::uint32_t a             = 0;
    std::uint32_t b             = 0;
    std::uint32_t opp0          = 0;
    std::uint32_t opp1          = 0;
    float         bind_dihedral = 0.0f;
    float         compliance    = 0.0f;
    std::uint32_t _pad0         = 0;
    std::uint32_t _pad1         = 0;
};
static_assert(sizeof(GpuDihedralEdge) == 32);

struct GpuPouchPair {
    std::uint32_t front_idx = 0;
    std::uint32_t back_idx  = 0;
    float         min_dist  = 0.0f;
    float         max_dist  = 0.0f;
};
static_assert(sizeof(GpuPouchPair) == 16);

struct GpuCageBinding {
    std::uint32_t render_v = 0;
    std::uint32_t sim_a    = 0;
    std::uint32_t sim_b    = 0;
    std::uint32_t sim_c    = 0;
    float         bary_u   = 0.0f;
    float         bary_v   = 0.0f;
    float         bary_w   = 0.0f;
    float         off_t    = 0.0f;
    float         off_b    = 0.0f;
    float         off_n    = 0.0f;
    float         nrm_t      = 0.0f;
    float         nrm_b      = 0.0f;
    float         nrm_n      = 0.0f;
    float         skin_blend = 1.0f;
    std::uint32_t _pad1      = 0;
    std::uint32_t _pad2      = 0;
};
static_assert(sizeof(GpuCageBinding) == 64);

struct GpuTasselBinding {
    std::uint32_t render_v   = 0;
    std::uint32_t anchor_sim = 0;
};
static_assert(sizeof(GpuTasselBinding) == 8);

struct GpuColliderPair {
    math::vec4f p0_prev_rad{};
    math::vec4f p1_prev_type{};
    math::vec4f p0_curr_mask{};
    math::vec4f p1_curr_in{};
};
static_assert(sizeof(GpuColliderPair) == 64);

struct GpuMeshBuffers {
    gfx::BindlessHandle bind_pos;
    gfx::BindlessHandle bind_nrm;
    gfx::BindlessHandle blend_idx;
    gfx::BindlessHandle blend_wgt;
    gfx::BindlessHandle render_meta;
    gfx::BindlessHandle sim_meta;
    gfx::BindlessHandle sim_bind_pos;
    gfx::BindlessHandle sim_tris;
    gfx::BindlessHandle incident_tris;
    gfx::BindlessHandle sim_adj_ranges;
    gfx::BindlessHandle sim_adj_indices;
    gfx::BindlessHandle stretch_constraints;
    gfx::BindlessHandle bend_constraints;
    gfx::BindlessHandle slat_constraints;
    gfx::BindlessHandle dihedral_edges;
    gfx::BindlessHandle pouch_pairs;
    gfx::BindlessHandle cage_bindings;
    gfx::BindlessHandle tassel_bindings;
    gfx::BindlessHandle c2c_outer_indices;
    gfx::BindlessHandle island_outside;
    gfx::BindlessHandle palette;
    gfx::BindlessHandle colliders;

    gfx::BindlessHandle pos;
    gfx::BindlessHandle prev_pos;
    gfx::BindlessHandle vel;
    gfx::BindlessHandle skin_pos_prev;
    gfx::BindlessHandle skin_pos_curr;
    gfx::BindlessHandle skin_nrm_curr;
    gfx::BindlessHandle sim_nrm;
    gfx::BindlessHandle sim_nrm_tmp;
    gfx::BindlessHandle stretch_lambda;
    gfx::BindlessHandle slat_lambda;
    gfx::BindlessHandle dihedral_lambda;
    gfx::BindlessHandle out_pos;
    gfx::BindlessHandle out_nrm;
    gfx::BindlessHandle hash_head;
    gfx::BindlessHandle hash_next;
    gfx::BindlessHandle c2c_pos_snap;

    std::uint32_t render_vcount   = 0;
    std::uint32_t sim_vcount      = 0;
    std::uint32_t is_sleeve       = 0;
    std::uint32_t num_islands     = 0;
    std::uint32_t cage_count      = 0;
    std::uint32_t tassel_count    = 0;
    std::uint32_t c2c_outer_count = 0;
    std::uint32_t _pad_counts     = 0;
};
static_assert(sizeof(GpuMeshBuffers) == 640);

struct GpuDispatchParams {
    gfx::BindlessHandle mesh_table;
    std::uint32_t       mesh_id        = 0;
    std::uint32_t       other_mesh_id  = 0;
    std::uint32_t       batch_offset   = 0;
    std::uint32_t       batch_count    = 0;
    std::uint32_t       flags          = 0;
    float               dt_sub         = 0.0f;
    float               inv_dt2        = 0.0f;
    float               alpha_t        = 0.0f;
    float               prev_alpha_t   = 0.0f;
    float               param0         = 0.0f;
    float               param1         = 0.0f;
    std::uint32_t       collider_count = 0;
};
static_assert(sizeof(GpuDispatchParams) == 64);

enum GpuKernel : std::uint8_t {
    kSkinProxy = 0,
    kSkinRenderStatic,
    kComputeAreaNormals,
    kPredictAndAero,
    kSolveDistanceBatch,
    kSolveUnilateralBatch,
    kSolveDihedralBatch,
    kAnimDriveLraVel,
    kSolveSleevePouchBatch,
    kHashClear,
    kHashBuild,
    kC2CSkirt,
    kC2CSleeve,
    kBodyCollide,
    kSmoothNormals,
    kWriteProxyOut,
    kDeformCage,
    kDeformTassels,
    kComputeCurvature,
};

constexpr std::array<const char*, 19> kGpuKernelEntries = {
    "CSSkinProxy",
    "CSSkinRenderStatic",
    "CSComputeAreaNormals",
    "CSPredictAndAero",
    "CSSolveDistanceBatch",
    "CSSolveUnilateralBatch",
    "CSSolveDihedralBatch",
    "CSAnimDriveLraVel",
    "CSSolveSleevePouchBatch",
    "CSHashClear",
    "CSHashBuild",
    "CSC2CSkirt",
    "CSC2CSleeve",
    "CSBodyCollide",
    "CSSmoothNormals",
    "CSWriteProxyOut",
    "CSDeformCage",
    "CSDeformTassels",
    "CSComputeCurvature",
};

struct ColorMask256 {
    std::array<std::uint64_t, 4> w{};
    void Set(std::uint32_t c) noexcept {
        if (c < 256u) w[c >> 6] |= (1ull << (c & 63u));
    }
    static auto FindFirstFree(const ColorMask256& used) noexcept -> std::uint32_t {
        for (std::uint32_t k = 0; k < 4u; ++k) {
            const std::uint64_t inv = ~used.w[k];
            if (inv != 0ull) return k * 64u + static_cast<std::uint32_t>(std::countr_zero(inv));
        }
        return 255u;
    }
    static auto Or(const ColorMask256& a, const ColorMask256& b) noexcept -> ColorMask256 {
        return {.w = {a.w[0] | b.w[0], a.w[1] | b.w[1], a.w[2] | b.w[2], a.w[3] | b.w[3]}};
    }
};

template <typename T, typename BatchT, typename GetVertsFn>
void GreedyGraphColor(std::vector<T>& items, std::uint32_t sim_vcount, const std::vector<float>& inv_mass,
                      std::vector<BatchT>& out_batches, GetVertsFn&& get_verts) {
    out_batches.clear();
    if (items.empty()) return;

    std::vector<ColorMask256> vert_used(sim_vcount);
    std::vector<std::uint32_t> item_color(items.size(), 0u);
    std::uint32_t max_color = 0u;

    for (std::size_t idx = 0; idx < items.size(); ++idx) {
        const auto verts = get_verts(items[idx]);
        ColorMask256 used{};
        for (const auto v : verts) {
            if (v < sim_vcount && inv_mass[v] > 0.0f) used = ColorMask256::Or(used, vert_used[v]);
        }
        const auto c = ColorMask256::FindFirstFree(used);
        item_color[idx] = c;
        if (c > max_color) max_color = c;
        for (const auto v : verts) {
            if (v < sim_vcount && inv_mass[v] > 0.0f) vert_used[v].Set(c);
        }
    }

    const std::uint32_t num_colors = max_color + 1u;
    std::vector<std::uint32_t> counts(num_colors, 0u);
    for (const auto c : item_color) ++counts[c];

    std::vector<std::uint32_t> offsets(num_colors, 0u);
    std::uint32_t running = 0u;
    for (std::uint32_t c = 0; c < num_colors; ++c) {
        offsets[c] = running;
        if (counts[c] > 0u) out_batches.push_back({.offset = running, .count = counts[c]});
        running += counts[c];
    }

    std::vector<T> sorted(items.size());
    auto write_pos = offsets;
    for (std::size_t idx = 0; idx < items.size(); ++idx) {
        sorted[write_pos[item_color[idx]]++] = items[idx];
    }
    items = std::move(sorted);
}

template <typename T>
auto CreateStaticStorageBuffer(gfx::Device& device, std::string_view name, std::span<const T> data)
    -> std::shared_ptr<gfx::GPUBuffer> {
    const auto align     = gfx::GPUBuffer::GetStorageViewRequirements(device).size_alignment;
    const auto raw_bytes = data.size() * sizeof(T);
    const auto buf_bytes = utils::align(std::max<std::size_t>(raw_bytes, 16u), std::max<std::size_t>(align, 16u));
    std::vector<std::byte> padded(buf_bytes, std::byte{0});
    if (raw_bytes > 0) std::memcpy(padded.data(), data.data(), raw_bytes);
    return gfx::GPUBuffer::Create(
        device,
        {
            .name   = std::pmr::string(name),
            .size   = buf_bytes,
            .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::CopyDst,
        },
        padded);
}

auto CreateRWStorageBuffer(gfx::Device& device, std::string_view name, std::size_t raw_bytes)
    -> std::shared_ptr<gfx::GPUBuffer> {
    const auto align     = gfx::GPUBuffer::GetStorageViewRequirements(device).size_alignment;
    const auto buf_bytes = utils::align(std::max<std::size_t>(raw_bytes, 16u), std::max<std::size_t>(align, 16u));
    return gfx::GPUBuffer::Create(
        device,
        {
            .name   = std::pmr::string(name),
            .size   = buf_bytes,
            .usages = gfx::GPUBufferUsageFlags::StorageWrite,
        });
}

}  // namespace yachiyo_cloth_detail

void YachiyoClothSim::Initialize(const YachiyoRigAsset& rig, const asset::ResourceLoadContext& resources, bool use_gpu) {
    m_Meshes.clear();
    m_HipsNodeIdx      = -1;
    m_Spine0NodeIdx    = -1;
    m_Spine2NodeIdx    = -1;
    m_HeadNodeIdx      = rig.head_node_index;
    m_HasSpine0InvBind = false;
    m_HasSpine2InvBind = false;
    m_HasHeadInvBind   = false;
    m_CollectStats     = (std::getenv("YACHIYO_JITTER_STATS") != nullptr);
    m_UseGpu           = use_gpu && !m_CollectStats;
    m_GpuResetPending  = true;
    m_GpuStepReady     = false;
    m_PendingDt        = 0.0f;
    m_LastResetTime    = -1.0;
    m_TotalSubsteps    = 0;

    for (std::size_t i = 0; i < rig.node_names.size(); ++i) {
        if (rig.node_names[i] == "Hips") m_HipsNodeIdx = static_cast<std::int32_t>(i);
        else if (rig.node_names[i] == "Spine0") m_Spine0NodeIdx = static_cast<std::int32_t>(i);
        else if (rig.node_names[i] == "Spine2") m_Spine2NodeIdx = static_cast<std::int32_t>(i);
    }

    for (const auto& mb : rig.meshes) {
        const auto& sm   = mb.entity.Get<asset::SkinnedMesh>();
        const auto  ibms = sm.skin->GetInverseBindMatrices();
        for (std::size_t ji = 0; ji < sm.joints.size(); ++ji) {
            const auto& jent = sm.joints[ji];
            if (!m_HasSpine0InvBind && m_Spine0NodeIdx >= 0 && jent == rig.nodes[static_cast<std::size_t>(m_Spine0NodeIdx)]) {
                m_Spine0InvBind    = ibms[ji];
                m_HasSpine0InvBind = true;
            }
            if (!m_HasSpine2InvBind && m_Spine2NodeIdx >= 0 && jent == rig.nodes[static_cast<std::size_t>(m_Spine2NodeIdx)]) {
                m_Spine2InvBind    = ibms[ji];
                m_HasSpine2InvBind = true;
            }
            if (!m_HasHeadInvBind && m_HeadNodeIdx >= 0 && jent == rig.nodes[static_cast<std::size_t>(m_HeadNodeIdx)]) {
                m_HeadInvBind    = ibms[ji];
                m_HasHeadInvBind = true;
            }
        }
    }

    for (std::size_t mi = 0; mi < rig.meshes.size(); ++mi) {
        if (rig.meshes[mi].name == "cloth1") {
            m_SleeveMeshIdx = m_Meshes.size();
            BuildClothMesh(rig, mi, true, resources);
        } else if (rig.meshes[mi].name == "cloth2") {
            m_SkirtMeshIdx = m_Meshes.size();
            BuildClothMesh(rig, mi, false, resources);
        }
    }

    GatherBodyColliders(rig, m_CurrColliders);
    m_PrevColliders = m_CurrColliders;
    m_StatFrames    = 0;
    m_JitterStats.assign(m_Meshes.size(), {});
    for (std::size_t mi = 0; mi < m_Meshes.size(); ++mi) {
        m_JitterStats[mi].v_d2_sum.assign(m_Meshes[mi].sim_vcount, 0.0f);
        m_JitterStats[mi].v_dnrm_max.assign(m_Meshes[mi].sim_vcount, 0.0f);
        m_JitterStats[mi].v_cage_max.assign(m_Meshes[mi].cage_bindings.size(), 0.0f);
        m_JitterStats[mi].v_flip_sum.assign(m_Meshes[mi].sim_vcount, 0.0f);
        m_JitterStats[mi].v_flip_cnt.assign(m_Meshes[mi].sim_vcount, 0u);
        m_JitterStats[mi].v_stage_sum.assign(m_Meshes[mi].sim_vcount, {});
    }

    if (m_UseGpu) {
        std::uint32_t max_sim = 1u;
        for (auto& cm : m_Meshes) {
            max_sim = std::max(max_sim, cm.sim_vcount);
            BuildGpuClothResources(cm, resources);
        }
        m_GpuHashHead   = yachiyo_cloth_detail::CreateRWStorageBuffer(resources.device, "YachiyoClothHashHead", SpatialHash::kTableSize * sizeof(std::uint32_t));
        m_GpuHashNext   = yachiyo_cloth_detail::CreateRWStorageBuffer(resources.device, "YachiyoClothHashNext", max_sim * sizeof(std::uint32_t));
        m_GpuC2CPosSnap = yachiyo_cloth_detail::CreateRWStorageBuffer(resources.device, "YachiyoClothC2CSnap", max_sim * sizeof(math::vec4f));
        EnsureGpuPipelines(resources);
        m_Initialized = true;
        // GPU Reset runs automatically on the first BuildComputePass (~50ms on GPU instead of ~8s on CPU!)
    } else {
        m_Initialized = true;
        Reset(rig);
    }
}

YachiyoClothSim::~YachiyoClothSim() {
    if (!m_CollectStats || m_StatFrames < 5) return;
    const auto pct = [](std::vector<float> v, double p) -> float {
        if (v.empty()) return 0.0f;
        std::sort(v.begin(), v.end());
        return v[std::min(v.size() - 1, static_cast<std::size_t>(static_cast<double>(v.size() - 1) * p))];
    };
    const auto rms = [](const std::vector<float>& v) -> float {
        if (v.empty()) return 0.0f;
        double s = 0.0;
        for (float x : v) s += static_cast<double>(x) * x;
        return static_cast<float>(std::sqrt(s / static_cast<double>(v.size())));
    };
    const auto mean = [](const std::vector<float>& v) -> float {
        if (v.empty()) return 0.0f;
        double s = 0.0;
        for (float x : v) s += static_cast<double>(x);
        return static_cast<float>(s / static_cast<double>(v.size()));
    };
    constexpr std::array<const char*, 8> kStages = {
        "stretch", "bend", "pouch", "anim_drive", "lra", "c2c_layer", "c2c_slv_skt", "body_col"
    };
    std::cout << "\n================ [XPBD DUAL-OBJECTIVE TELEMETRY (" << m_StatFrames << " frames)] ================\n";
    for (std::size_t mi = 0; mi < m_Meshes.size(); ++mi) {
        const auto& cm = m_Meshes[mi];
        const auto& st = m_JitterStats[mi];
        const float flip_rate = st.total_samples > 0
            ? (100.0f * static_cast<float>(st.flip_events) / static_cast<float>(st.total_samples))
            : 0.0f;
        const float mean_flip_mm = st.flip_events > 0
            ? static_cast<float>(st.flip_amp_sum / static_cast<double>(st.flip_events))
            : 0.0f;
        std::cout << "Mesh: " << (cm.is_sleeve ? "cloth1 (Sleeves)" : "cloth2 (Skirt)")
                  << " | dyn=" << cm.dynamic_indices.size() << " cage=" << cm.cage_bindings.size() << "\n"
                  << "  [SOFTNESS] drape_offset  (mm): Mean=" << mean(st.all_drape_mm)
                  << " P95=" << pct(st.all_drape_mm, 0.95) << " MAX=" << pct(st.all_drape_mm, 1.0) << "\n"
                  << "  [SOFTNESS] grav_drop_dy  (mm): Mean=" << mean(st.all_drop_y_mm)
                  << " P95=" << pct(st.all_drop_y_mm, 0.95) << " MAX=" << pct(st.all_drop_y_mm, 1.0) << "\n"
                  << "  [SOFTNESS] dihedral_bend(deg): Mean=" << mean(st.all_bend_deg)
                  << " P95=" << pct(st.all_bend_deg, 0.95) << " MAX=" << pct(st.all_bend_deg, 1.0) << "\n"
                  << "  [JELLY]    edge_strain   (%): Mean=" << mean(st.all_edge_strain_pct)
                  << " P95=" << pct(st.all_edge_strain_pct, 0.95) << " MAX=" << pct(st.all_edge_strain_pct, 1.0) << "\n"
                  << "  [JELLY]    tri_area_dist (%): Mean=" << mean(st.all_area_strain_pct)
                  << " P95=" << pct(st.all_area_strain_pct, 0.95) << " MAX=" << pct(st.all_area_strain_pct, 1.0) << "\n"
                  << "  [JELLY]    late_settle(f>=45): vel_RMS=" << rms(st.late_vel_mm_s)
                  << "mm/s d2_RMS=" << rms(st.late_d2_rel_mm) << "mm\n";
        // Compute DFT temporal power spectrum of r(t) = pos(t) - skin(t) at 30fps across free vertices (mask > 0.7)
        if (st.traj_r.size() >= 30 && !st.traj_r[0].empty()) {
            const std::size_t T = st.traj_r.size();
            const std::size_t V = st.traj_r[0].size();
            constexpr double kFs = 30.0;
            // Bands: [0]=0.2-1.2Hz (slow drape/sway), [1]=1.2-3.5Hz (jelly bounce!), [2]=3.5-7.5Hz (rubber jiggle!), [3]=7.5-15Hz (hf buzz)
            std::array<double, 4> band_e{};
            double total_ac_e = 0.0;
            for (std::size_t v = 0; v < V; ++v) {
                math::vec3f mu{0.0f, 0.0f, 0.0f};
                for (std::size_t t = 0; t < T; ++t) mu += st.traj_r[t][v];
                mu /= static_cast<float>(T);
                for (std::size_t k = 1; k <= T / 2; ++k) {
                    const double freq = static_cast<double>(k) * kFs / static_cast<double>(T);
                    double re_x = 0, im_x = 0, re_y = 0, im_y = 0, re_z = 0, im_z = 0;
                    for (std::size_t t = 0; t < T; ++t) {
                        const double ang = -2.0 * std::numbers::pi * static_cast<double>(k * t) / static_cast<double>(T);
                        const double cs  = std::cos(ang);
                        const double sn  = std::sin(ang);
                        const auto   d   = (st.traj_r[t][v] - mu) * 1000.0f;  // mm
                        re_x += d.x * cs; im_x += d.x * sn;
                        re_y += d.y * cs; im_y += d.y * sn;
                        re_z += d.z * cs; im_z += d.z * sn;
                    }
                    const double norm = 2.0 / (static_cast<double>(T) * static_cast<double>(T));
                    const double pwr  = (re_x * re_x + im_x * im_x + re_y * re_y + im_y * im_y + re_z * re_z + im_z * im_z) * norm;
                    total_ac_e += pwr;
                    if (freq < 1.2) band_e[0] += pwr;
                    else if (freq < 3.5) band_e[1] += pwr;
                    else if (freq < 7.5) band_e[2] += pwr;
                    else band_e[3] += pwr;
                }
            }
            const auto b_rms = [&](int idx) { return std::sqrt(band_e[idx] / static_cast<double>(V)); };
            const auto b_pct = [&](int idx) { return total_ac_e > 1e-9 ? (100.0 * band_e[idx] / total_ac_e) : 0.0; };
            std::cout << "  [JELLY]    DFT_bands (mm RMS / %E): "
                      << "0.2-1.2Hz=" << b_rms(0) << "mm(" << b_pct(0) << "%) | "
                      << "1.2-3.5Hz[JELLY]=" << b_rms(1) << "mm(" << b_pct(1) << "%) | "
                      << "3.5-7.5Hz[JIGGLE]=" << b_rms(2) << "mm(" << b_pct(2) << "%) | "
                      << "7.5-15Hz[BUZZ]=" << b_rms(3) << "mm(" << b_pct(3) << "%)\n";
        }
        std::cout << "  d2_skin_baseline (mm): RMS=" << rms(st.all_d2_skin_mm)
                  << " P95=" << pct(st.all_d2_skin_mm, 0.95) << " MAX=" << pct(st.all_d2_skin_mm, 1.0) << "\n"
                  << "  d2_proxy_world   (mm): RMS=" << rms(st.all_d2_pos_mm)
                  << " P95=" << pct(st.all_d2_pos_mm, 0.95) << " MAX=" << pct(st.all_d2_pos_mm, 1.0) << "\n"
                  << "  d2_rel_to_skin   (mm): RMS=" << rms(st.all_d2_rel_mm)
                  << " P95=" << pct(st.all_d2_rel_mm, 0.95) << " MAX=" << pct(st.all_d2_rel_mm, 1.0) << "\n"
                  << "  d2_cage_bound    (mm): RMS=" << rms(st.all_d2_cage_mm)
                  << " P95=" << pct(st.all_d2_cage_mm, 0.95) << " MAX=" << pct(st.all_d2_cage_mm, 1.0) << "\n"
                  << "  d2_normal_ang   (deg): RMS=" << rms(st.all_dnrm_deg)
                  << " P95=" << pct(st.all_dnrm_deg, 0.95) << " MAX=" << pct(st.all_dnrm_deg, 1.0) << "\n"
                  << "  Nyquist_SignFlip (>1.5mm, cos<-0.5): rate=" << flip_rate << "% (" << st.flip_events
                  << "/" << st.total_samples << ") mean_amp=" << mean_flip_mm << "mm max_amp=" << st.flip_amp_max << "mm\n"
                  << "  Per-Substep Stage Displacement (mm):\n";
        for (std::size_t k = 0; k < 8; ++k) {
            const float s_rms = st.stage_cnt[k] > 0
                ? static_cast<float>(std::sqrt(st.stage_sum2[k] / static_cast<double>(st.stage_cnt[k])))
                : 0.0f;
            std::cout << "    " << kStages[k] << ": RMS=" << s_rms << "mm MAX=" << st.stage_max[k] << "mm\n";
        }
        // Top 5 worst-jittering vertices
        std::vector<std::uint32_t> order = cm.dynamic_indices;
        std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
            return st.v_d2_sum[a] > st.v_d2_sum[b];
        });
        std::cout << "  Top 5 Worst-Jittering Vertices (mean d2_rel mm / flips / dominant substep stages):\n";
        for (std::size_t k = 0; k < std::min<std::size_t>(5, order.size()); ++k) {
            const auto s = order[k];
            const auto& bp = cm.bind_pos[cm.sim_rep_render[s]];
            std::cout << "    v[" << s << "] mask=" << cm.sim_mask[s]
                      << " wall=" << (s < cm.sim_wall_sign.size() ? cm.sim_wall_sign[s] : 0.0f)
                      << " deg=" << (s < cm.sim_adj.size() ? cm.sim_adj[s].size() : 0u)
                      << " bind=(" << bp.x << "," << bp.y << "," << bp.z << ")"
                      << " mean_d2=" << (st.v_d2_sum[s] / static_cast<float>(std::max<std::uint64_t>(1, m_StatFrames - 2))) << "mm"
                      << " flips=" << st.v_flip_cnt[s]
                      << " stages(str/bnd/pouch/drv/c2cS/body)=("
                      << st.v_stage_sum[s][0] / static_cast<float>(m_StatFrames) << "/"
                      << st.v_stage_sum[s][1] / static_cast<float>(m_StatFrames) << "/"
                      << st.v_stage_sum[s][2] / static_cast<float>(m_StatFrames) << "/"
                      << st.v_stage_sum[s][3] / static_cast<float>(m_StatFrames) << "/"
                      << st.v_stage_sum[s][6] / static_cast<float>(m_StatFrames) << "/"
                      << st.v_stage_sum[s][7] / static_cast<float>(m_StatFrames) << ")\n";
        }
        // Top 5 worst normal-flip proxy vertices & Top 5 worst cage-bound render vertices
        std::vector<std::uint32_t> norder = cm.dynamic_indices;
        std::sort(norder.begin(), norder.end(), [&](std::uint32_t a, std::uint32_t b) {
            return st.v_dnrm_max[a] > st.v_dnrm_max[b];
        });
        std::cout << "  Top 5 Worst Normal-Jump Proxy Vertices (max d2_nrm deg):\n";
        for (std::size_t k = 0; k < std::min<std::size_t>(5, norder.size()); ++k) {
            const auto s = norder[k];
            const auto& bp = cm.sim_bind_pos[s];
            std::cout << "    v[" << s << "] mask=" << cm.sim_mask[s]
                      << " deg=" << (s < cm.sim_adj.size() ? cm.sim_adj[s].size() : 0u)
                      << " mid=(" << bp.x << "," << bp.y << "," << bp.z << ")"
                      << " max_dnrm=" << st.v_dnrm_max[s] << "deg\n";
        }
        if (!cm.cage_bindings.empty()) {
            std::vector<std::size_t> corder(cm.cage_bindings.size());
            std::iota(corder.begin(), corder.end(), 0u);
            std::sort(corder.begin(), corder.end(), [&](std::size_t a, std::size_t b) {
                return st.v_cage_max[a] > st.v_cage_max[b];
            });
            std::cout << "  Top 5 Worst Cage-Bound Vertices (max d2_cage mm):\n";
            for (std::size_t k = 0; k < std::min<std::size_t>(5, corder.size()); ++k) {
                const auto ci = corder[k];
                const auto& cb = cm.cage_bindings[ci];
                const auto& bp = cm.bind_pos[cb.render_v];
                std::cout << "    rv[" << cb.render_v << "] tri=(" << cb.sim_a << "," << cb.sim_b << "," << cb.sim_c << ")"
                          << " off=(t=" << (cb.off_t * 1000.0f) << ",b=" << (cb.off_b * 1000.0f)
                          << ",n=" << (cb.off_n * 1000.0f) << ")mm sb=" << cb.skin_blend
                          << " bind=(" << bp.x << "," << bp.y << "," << bp.z << ")"
                          << " max_d2_cage=" << st.v_cage_max[ci] << "mm\n";
            }
        }
    }
    std::cout << "=====================================================================================\n";
}

void YachiyoClothSim::BuildClothMesh(const YachiyoRigAsset& rig, std::size_t mesh_index, bool is_sleeve,
                                     const asset::ResourceLoadContext& resources) {
    const auto& mb = rig.meshes[mesh_index];
    const auto& va = *mb.mesh->vertices;
    const auto& ia = *mb.mesh->indices;
    const auto& sm = mb.entity.Get<asset::SkinnedMesh>();
    const auto  vc = static_cast<std::uint32_t>(va.Size());

    ClothMesh cm;
    cm.mesh_index    = mesh_index;
    cm.is_sleeve     = is_sleeve;
    cm.render_vcount = vc;

    const auto pos_span = va.Span<asset::VertexAttribute::Position>();
    const auto nrm_span = va.Span<asset::VertexAttribute::Normal>();
    const auto bi_span  = va.Span<asset::VertexAttribute::BlendIndex>();
    const auto bw_span  = va.Span<asset::VertexAttribute::BlendWeight>();

    cm.bind_pos.assign(pos_span.begin(), pos_span.end());
    cm.bind_nrm.assign(nrm_span.begin(), nrm_span.end());
    cm.blend_idx.assign(bi_span.begin(), bi_span.end());
    cm.blend_wgt.assign(bw_span.begin(), bw_span.end());

    if (ia.Type() == asset::IndexType::UINT32) {
        const auto ispan = ia.Span<asset::IndexType::UINT32>();
        cm.indices.assign(ispan.begin(), ispan.end());
    } else {
        const auto ispan = ia.Span<asset::IndexType::UINT16>();
        cm.indices.reserve(ispan.size());
        for (const auto idx : ispan) cm.indices.push_back(idx);
    }

    // 1. Classify joint names
    std::vector<float> joint_sim_weight(sm.joints.size(), 0.0f);
    std::vector<bool>  joint_is_ribbon(sm.joints.size(), false);
    std::vector<bool>  joint_is_hips(sm.joints.size(), false);
    std::vector<bool>  joint_is_obi(sm.joints.size(), false);
    for (std::size_t ji = 0; ji < sm.joints.size(); ++ji) {
        const auto& jname = sm.joints[ji].Get<asset::MetaInfo>().name;
        if (is_sleeve) {
            if (jname.find("CenterSleeve_001") != std::string::npos) joint_sim_weight[ji] = 0.80f;
            else if (jname.find("CenterSleeve_002") != std::string::npos) joint_sim_weight[ji] = 0.96f;
            else if (jname.find("CenterSleeve_003") != std::string::npos ||
                     jname.find("CenterSleeve_004") != std::string::npos) joint_sim_weight[ji] = 1.0f;
            else if (jname.find("UnderSleeveRibbon") != std::string::npos) {
                joint_sim_weight[ji] = 1.0f;
                joint_is_ribbon[ji]  = true;
            } else if (jname.find("Obi") != std::string::npos || jname.find("Mendako") != std::string::npos) {
                joint_is_obi[ji] = true;
            }
        } else {
            if (jname == "Hips") {
                joint_is_hips[ji]    = true;
                joint_sim_weight[ji] = 0.0f;
            } else if (jname.find("Skirt") != std::string::npos || jname.find("Sirt") != std::string::npos) {
                joint_sim_weight[ji] = 1.0f;
            }
        }
    }

    // Compute per-render-vertex bone weights
    std::vector<float> v_free_w(vc, 0.0f);
    std::vector<float> v_hips_w(vc, 0.0f);
    std::vector<bool>  v_is_ribbon(vc, false);
    for (std::uint32_t v = 0; v < vc; ++v) {
        float fw = 0.0f, hw = 0.0f, ow = 0.0f;
        bool  rib = false;
        for (unsigned k = 0; k < 4; ++k) {
            const float w = cm.blend_wgt[v][k];
            if (w <= 1e-5f) continue;
            const auto bi = cm.blend_idx[v][k];
            if (bi < joint_sim_weight.size()) {
                fw += w * joint_sim_weight[bi];
                if (joint_is_hips[bi]) hw += w;
                if (joint_is_ribbon[bi] && w > 0.35f) rib = true;
                if (joint_is_obi[bi]) ow += w;
            }
        }
        v_free_w[v]    = fw;
        v_hips_w[v]    = hw;
        v_is_ribbon[v] = rib;
        if (is_sleeve && ow > 0.45f) {
            cm.obi_render_verts.push_back(v);
        }
    }

    // 2. Discover unwelded raw triangle islands (cleanly separates outer fabric from inner lining!)
    std::vector<std::vector<std::uint32_t>> raw_adj(vc);
    const std::size_t tri_count = cm.indices.size() / 3;
    for (std::size_t t = 0; t < tri_count; ++t) {
        const auto a = cm.indices[t * 3 + 0];
        const auto b = cm.indices[t * 3 + 1];
        const auto c = cm.indices[t * 3 + 2];
        raw_adj[a].push_back(b); raw_adj[b].push_back(a);
        raw_adj[b].push_back(c); raw_adj[c].push_back(b);
        raw_adj[c].push_back(a); raw_adj[a].push_back(c);
    }

    std::vector<std::int32_t>               v_island(vc, -1);
    std::vector<std::vector<std::uint32_t>> islands;
    for (std::uint32_t v = 0; v < vc; ++v) {
        if (v_island[v] >= 0) continue;
        const auto iid = static_cast<std::int32_t>(islands.size());
        std::vector<std::uint32_t> comp;
        std::queue<std::uint32_t>  q;
        q.push(v);
        v_island[v] = iid;
        while (!q.empty()) {
            const auto u = q.front();
            q.pop();
            comp.push_back(u);
            for (const auto nb : raw_adj[u]) {
                if (v_island[nb] < 0) {
                    v_island[nb] = iid;
                    q.push(nb);
                }
            }
        }
        islands.push_back(std::move(comp));
    }
    cm.num_islands = static_cast<std::uint32_t>(islands.size());

    // Classify islands:
    //   0 = Rigid skinned
    //   1 = OuterProxy simulated sheet (cloth1: single Mid-Surface proxy built from Front Outer topology; cloth2: outer skirt)
    //   2 = Cage-bound geometry (cloth1: ALL Front/Back Outer, Inner linings & bevels bound to single Mid-Surface sheet; cloth2: inner skirt lining)
    //   3 = Ribbon (purple UnderSleeveRibbon 3D braided tassel — zero-lever displacement from single Mid-Surface sheet!)
    std::vector<std::uint8_t> island_role(islands.size(), 0u);
    std::vector<float>        island_wall_sign(islands.size(), 1.0f);
    std::vector<bool>         island_is_outer_wall(islands.size(), false);
    for (std::size_t ii = 0; ii < islands.size(); ++ii) {
        const auto& isl = islands[ii];
        std::size_t dyn_cnt = 0, rib_cnt = 0;
        for (const auto u : isl) {
            if (v_free_w[u] > 0.30f) ++dyn_cnt;
            if (v_is_ribbon[u]) ++rib_cnt;
        }
        if (is_sleeve) {
            float min_y = 1e9f, avg_z = 0.0f, avg_nz = 0.0f;
            for (const auto u : isl) {
                min_y  = std::min(min_y, cm.bind_pos[u].y);
                avg_z += cm.bind_pos[u].z;
                avg_nz += cm.bind_nrm[u].z;
            }
            avg_z  /= static_cast<float>(isl.size());
            avg_nz /= static_cast<float>(isl.size());

            // Any 3D purple bow/knot/tassel island on the sleeve sits entirely above y=0.75 (min_y > 0.75)
            // whereas EVERY actual hanging kimono sleeve sheet/lining/hem extends down to y=0.56!
            if (rib_cnt * 3 > isl.size() || (dyn_cnt * 2 >= isl.size() && min_y > 0.75f)) {
                island_role[ii]          = 3u;
                island_is_outer_wall[ii] = true;
            } else if (dyn_cnt * 2 >= isl.size()) {
                // Single Mid-Surface Physical Sheet Architecture:
                //   - Front Outer (+1) provides the single 2D manifold proxy topology (shifted to mid-plane between Front & Back!)
                //   - Back Outer (-1) + all inner linings & bevels ride smoothly on that single sheet -> 0% two-wall jitter!
                if (avg_z > -0.055f && avg_nz >= 0.0f && isl.size() >= 100u) {
                    island_role[ii]          = 1u;
                    island_wall_sign[ii]     = 1.0f;
                    island_is_outer_wall[ii] = true;
                } else if (avg_z <= -0.055f && avg_nz < 0.0f && isl.size() >= 100u) {
                    island_role[ii]          = 2u;
                    island_wall_sign[ii]     = -1.0f;
                    island_is_outer_wall[ii] = true;
                } else {
                    island_role[ii]          = 2u;
                    island_wall_sign[ii]     = (avg_z > -0.055f) ? 1.0f : -1.0f;
                    island_is_outer_wall[ii] = false;
                }
            } else {
                island_role[ii]          = 0u;
                island_is_outer_wall[ii] = true;
            }
        } else {
            if (dyn_cnt == 0) {
                island_role[ii] = 0u;
            } else {
                float r_sum = 0.0f;
                for (const auto u : isl) {
                    const auto& p = cm.bind_pos[u];
                    const auto& n = cm.bind_nrm[u];
                    const float rl = std::hypot(p.x, p.z) + 1e-6f;
                    r_sum += (p.x * n.x + p.z * n.z) / rl;
                }
                island_role[ii] = (r_sum >= 0.0f) ? 1u : 2u;
            }
        }
    }

    // Helper: spatial grid over OuterProxy (role==1) raw triangles (used for skirt inner culling/binding)
    struct RawTri {
        std::uint32_t a, b, c;
        std::int32_t  iid;
        math::vec3f   fn;
    };
    std::vector<RawTri>                                                                   outer_raw_tris;
    std::unordered_map<yachiyo_cloth_detail::GridKey, std::vector<std::uint32_t>, yachiyo_cloth_detail::GridKeyHash> tri_grid;
    constexpr float kTriCell = 0.05f;

    // Strip perpendicular 6mm bevel-rim triangles from Front/Back outer walls
    std::vector<bool> tri_is_clean(tri_count, false);
    std::vector<bool> v_is_clean_outer(vc, false);
    for (std::size_t t = 0; t < tri_count; ++t) {
        const auto a   = cm.indices[t * 3 + 0];
        const auto b   = cm.indices[t * 3 + 1];
        const auto c   = cm.indices[t * 3 + 2];
        const auto iid = static_cast<std::size_t>(v_island[a]);
        const bool is_proxy_isl = (island_role[iid] == 1u);
        const bool is_back_outer_isl = (is_sleeve && island_is_outer_wall[iid] && island_wall_sign[iid] < 0.0f);
        if (!is_proxy_isl && !is_back_outer_isl) continue;
        const auto& pa = cm.bind_pos[a];
        const auto& pb = cm.bind_pos[b];
        const auto& pc = cm.bind_pos[c];
        const auto  cr = math::cross(pb - pa, pc - pa);
        const float nl = cr.norm();
        if (nl < 1e-8f) continue;
        const auto fn = cr / nl;
        if (is_sleeve && (fn.z * island_wall_sign[iid]) < 0.20f) continue;
        v_is_clean_outer[a] = true;
        v_is_clean_outer[b] = true;
        v_is_clean_outer[c] = true;
        if (is_proxy_isl) tri_is_clean[t] = true;
    }

    // Track clean exterior vertices for outline pass (excludes hidden inner linings & bevel rims -> 0% black patches!)
    std::vector<bool> v_is_outer_wall(vc, true);
    if (is_sleeve) {
        for (std::uint32_t v = 0; v < vc; ++v) {
            const auto iid = static_cast<std::size_t>(v_island[v]);
            const auto r   = island_role[iid];
            if (r == 0u || r == 3u) v_is_outer_wall[v] = true;
            else v_is_outer_wall[v] = (island_is_outer_wall[iid] && v_is_clean_outer[v]);
        }
    }

    std::vector<bool> v_is_clean_proxy(vc, false);
    for (std::size_t t = 0; t < tri_count; ++t) {
        if (!tri_is_clean[t]) continue;
        const auto a   = cm.indices[t * 3 + 0];
        const auto b   = cm.indices[t * 3 + 1];
        const auto c   = cm.indices[t * 3 + 2];
        const auto iid = v_island[a];
        const auto& pa = cm.bind_pos[a];
        const auto& pb = cm.bind_pos[b];
        const auto& pc = cm.bind_pos[c];
        const auto  fn = math::normalize(math::cross(pb - pa, pc - pa));
        v_is_clean_proxy[a] = true;
        v_is_clean_proxy[b] = true;
        v_is_clean_proxy[c] = true;
        const auto ti = static_cast<std::uint32_t>(outer_raw_tris.size());
        outer_raw_tris.push_back({a, b, c, iid, fn});
        const auto x0 = static_cast<std::int64_t>(std::floor(std::min({pa.x, pb.x, pc.x}) / kTriCell));
        const auto x1 = static_cast<std::int64_t>(std::floor(std::max({pa.x, pb.x, pc.x}) / kTriCell));
        const auto y0 = static_cast<std::int64_t>(std::floor(std::min({pa.y, pb.y, pc.y}) / kTriCell));
        const auto y1 = static_cast<std::int64_t>(std::floor(std::max({pa.y, pb.y, pc.y}) / kTriCell));
        const auto z0 = static_cast<std::int64_t>(std::floor(std::min({pa.z, pb.z, pc.z}) / kTriCell));
        const auto z1 = static_cast<std::int64_t>(std::floor(std::max({pa.z, pb.z, pc.z}) / kTriCell));
        for (auto gx = x0; gx <= x1; ++gx) {
            for (auto gy = y0; gy <= y1; ++gy) {
                for (auto gz = z0; gz <= z1; ++gz) {
                    tri_grid[{gx, gy, gz}].push_back(ti);
                }
            }
        }
    }

    const auto find_best_outer_tri = [&](std::uint32_t rv, bool require_opposite_nrm, std::int32_t required_iid,
                                         int search_rad, std::uint32_t& best_ti, math::vec3f& best_pt,
                                         float& bu, float& bv, float& bw) -> float {
        const auto& p  = cm.bind_pos[rv];
        const auto& nu = cm.bind_nrm[rv];
        const auto  cx = static_cast<std::int64_t>(std::floor(p.x / kTriCell));
        const auto  cy = static_cast<std::int64_t>(std::floor(p.y / kTriCell));
        const auto  cz = static_cast<std::int64_t>(std::floor(p.z / kTriCell));

        float best_d2 = 1e9f;
        best_ti       = 0xFFFFFFFFu;
        for (int dx = -search_rad; dx <= search_rad; ++dx) {
            for (int dy = -search_rad; dy <= search_rad; ++dy) {
                for (int dz = -search_rad; dz <= search_rad; ++dz) {
                    const auto it = tri_grid.find({cx + dx, cy + dy, cz + dz});
                    if (it == tri_grid.end()) continue;
                    for (const auto ti : it->second) {
                        const auto& rt = outer_raw_tris[ti];
                        if (required_iid >= 0 && rt.iid != required_iid) continue;
                        if (require_opposite_nrm && math::dot(nu, rt.fn) > -0.15f) continue;
                        math::vec3f q;
                        float       u, v, w;
                        yachiyo_cloth_detail::ClosestPointOnTriangle(
                            p, cm.bind_pos[rt.a], cm.bind_pos[rt.b], cm.bind_pos[rt.c], q, u, v, w);
                        const auto  diff = p - q;
                        const float d2   = math::dot(diff, diff);
                        if (d2 < best_d2) {
                            best_d2 = d2;
                            best_ti = ti;
                            best_pt = q;
                            bu = u; bv = v; bw = w;
                        }
                    }
                }
            }
        }
        return best_ti != 0xFFFFFFFFu ? std::sqrt(best_d2) : 1e9f;
    };

    if (!is_sleeve) {
        for (std::size_t ii = 0; ii < islands.size(); ++ii) {
            if (island_role[ii] != 2u) continue;
            const auto& isl = islands[ii];
            std::size_t close_matches = 0;
            for (const auto rv : isl) {
                std::uint32_t ti = 0;
                math::vec3f   q;
                float         u, v, w;
                const float d = find_best_outer_tri(rv, true, -1, 1, ti, q, u, v, w);
                if (d < 0.022f) ++close_matches;
            }
            if (close_matches * 2 < isl.size()) {
                island_role[ii] = 0u;
            }
        }
    }

    const bool log_diag = (std::getenv("YACHIYO_JITTER_STATS") != nullptr);

    cm.render_role.assign(vc, 0u);
    for (std::uint32_t v = 0; v < vc; ++v) {
        const auto r = island_role[static_cast<std::size_t>(v_island[v])];
        if (r == 1u) {
            cm.render_role[v] = v_is_clean_proxy[v] ? 1u : 2u;
        } else if (r == 3u) cm.render_role[v] = 3u;
        else if (r == 2u) cm.render_role[v] = 2u;
        else cm.render_role[v] = 0u;
    }

    // 3. Normal-aware UV-seam & micro-chamfer welding ONLY on OuterProxy (render_role == 1) vertices!
    //    - Sleeves (cloth1): 4.5mm Euclidean 27-neighbor merge collapses 0.8mm perimeter micro-chamfer strips
    //      that otherwise lack dihedral bend support (<4mm) and flip normals 180 deg at the sleeve hem!
    //    - Skirt (cloth2): exact 0.5mm UV-seam welding preserves sharp pleat geometry.
    cm.render_to_sim.assign(vc, 0xFFFFFFFFu);
    std::unordered_map<yachiyo_cloth_detail::GridKey, std::vector<std::uint32_t>, yachiyo_cloth_detail::GridKeyHash> weld_buckets;
    weld_buckets.reserve(vc / 2);

    std::vector<math::vec3f>   welded_bind_pos;
    std::vector<math::vec3f>   welded_bind_nrm;
    std::vector<float>         welded_free_w;
    std::vector<float>         welded_hips_w;
    std::vector<std::uint32_t> weld_counts;

    const float weld_rad  = is_sleeve ? 0.0045f : 0.0005f;
    const float weld_rad2 = weld_rad * weld_rad;
    const float weld_inv  = 1.0f / weld_rad;

    for (std::uint32_t v = 0; v < vc; ++v) {
        if (cm.render_role[v] != 1u) continue;
        const auto& p = cm.bind_pos[v];
        const auto& n = cm.bind_nrm[v];
        const auto gx = static_cast<std::int64_t>(std::floor(p.x * weld_inv));
        const auto gy = static_cast<std::int64_t>(std::floor(p.y * weld_inv));
        const auto gz = static_cast<std::int64_t>(std::floor(p.z * weld_inv));

        std::uint32_t matched_sid = 0xFFFFFFFFu;
        float         best_d2     = weld_rad2;
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dz = -1; dz <= 1; ++dz) {
                    const auto it = weld_buckets.find({gx + dx, gy + dy, gz + dz});
                    if (it == weld_buckets.end()) continue;
                    for (const auto sid : it->second) {
                        const auto avg_p = welded_bind_pos[sid] / static_cast<float>(weld_counts[sid]);
                        const auto diff  = p - avg_p;
                        const float d2   = math::dot(diff, diff);
                        if (d2 >= best_d2) continue;
                        const auto avg_n = welded_bind_nrm[sid] / static_cast<float>(weld_counts[sid]);
                        if (is_sleeve || math::dot(n, avg_n) > 0.25f) {
                            best_d2     = d2;
                            matched_sid = sid;
                        }
                    }
                }
            }
        }
        if (matched_sid == 0xFFFFFFFFu) {
            matched_sid = static_cast<std::uint32_t>(welded_bind_pos.size());
            weld_buckets[{gx, gy, gz}].push_back(matched_sid);
            welded_bind_pos.push_back(p);
            welded_bind_nrm.push_back(n);
            welded_free_w.push_back(v_free_w[v]);
            welded_hips_w.push_back(v_hips_w[v]);
            weld_counts.push_back(1u);
            cm.sim_rep_render.push_back(v);
            cm.sim_island_id.push_back(static_cast<std::uint32_t>(v_island[v]));
            cm.sim_wall_sign.push_back(island_wall_sign[static_cast<std::size_t>(v_island[v])]);
        } else {
            welded_bind_pos[matched_sid] += p;
            welded_bind_nrm[matched_sid] += n;
            welded_free_w[matched_sid] = std::min(welded_free_w[matched_sid], v_free_w[v]);
            welded_hips_w[matched_sid] = std::max(welded_hips_w[matched_sid], v_hips_w[v]);
            weld_counts[matched_sid] += 1u;
        }
        cm.render_to_sim[v] = matched_sid;
    }

    const auto sw = static_cast<std::uint32_t>(welded_bind_pos.size());
    cm.sim_vcount = sw;
    for (std::uint32_t s = 0; s < sw; ++s) {
        welded_bind_pos[s] /= static_cast<float>(weld_counts[s]);
        const float nl = welded_bind_nrm[s].norm();
        welded_bind_nrm[s] = nl > 1e-5f ? (welded_bind_nrm[s] / nl) : math::vec3f(0.0f, 1.0f, 0.0f);
    }

    // 4. Assign per-proxy-particle simulation mask, inverse mass, and AnimDrive compliance FIRST
    // (needed before Mid-Surface shifting & single-sheet cage skin_blend!)
    cm.pos.resize(sw);
    cm.prev_pos.resize(sw);
    cm.vel.assign(sw, {0.0f, 0.0f, 0.0f});
    cm.skin_pos_prev.resize(sw);
    cm.skin_pos_curr.resize(sw);
    cm.skin_nrm_curr.resize(sw);
    cm.sim_nrm.resize(sw);
    cm.sim_kappa.assign(sw, 0.0f);
    cm.inv_mass.assign(sw, 0.0f);
    cm.sim_mask.assign(sw, 0.0f);
    cm.anim_compliance.assign(sw, 0.0f);
    cm.max_deviation.assign(sw, 0.0f);

    std::vector<math::vec3f> sleeve_rigid_seam;
    if (is_sleeve) {
        for (std::uint32_t v = 0; v < vc; ++v) {
            if (cm.render_role[v] == 0u && std::abs(cm.bind_pos[v].x) > 0.45f && cm.bind_pos[v].y > 0.98f) {
                sleeve_rigid_seam.push_back(cm.bind_pos[v]);
            }
        }
    }

    for (std::uint32_t s = 0; s < sw; ++s) {
        float mask = 0.0f;
        if (is_sleeve) {
            mask = yachiyo_cloth_detail::Smoothstep(0.18f, 0.78f, welded_free_w[s]);
            if (mask > 0.0f && !sleeve_rigid_seam.empty()) {
                const auto& p = welded_bind_pos[s];
                float min_d2 = 1e9f;
                for (const auto& sp : sleeve_rigid_seam) {
                    if (sp.x * p.x < 0.0f) continue;
                    const auto  d  = p - sp;
                    const float d2 = math::dot(d, d);
                    if (d2 < min_d2) min_d2 = d2;
                }
                const float d_cuff = std::sqrt(min_d2);
                mask *= yachiyo_cloth_detail::Smoothstep(0.020f, 0.090f, d_cuff);
            }
        } else {
            if (welded_hips_w[s] < 0.35f && welded_bind_pos[s].y < 1.015f) {
                const float y_ramp = yachiyo_cloth_detail::Smoothstep(1.015f, 0.87f, welded_bind_pos[s].y);
                mask = y_ramp * yachiyo_cloth_detail::Smoothstep(0.45f, 0.90f, welded_free_w[s]);
            }
        }
        cm.sim_mask[s] = mask;
        if (mask > 0.01f) {
            cm.inv_mass[s] = 0.35f + 0.65f * mask;
            if (is_sleeve) {
                cm.anim_compliance[s] = (mask < 0.45f) ? (0.004f + mask * 0.06f) : 0.0f;
                cm.max_deviation[s]   = 0.16f + mask * 1.45f;
            } else {
                cm.anim_compliance[s] = 0.0005f + mask * mask * 0.018f;
                cm.max_deviation[s]   = 0.08f + mask * 0.50f;
            }
            cm.dynamic_indices.push_back(s);
        }
    }

    // 5. Build proxy triangles & 1-ring adjacency (before mid-surface shift so we can smooth mid-surface & normals!)
    struct EdgeAdj {
        std::uint32_t opp0  = 0xFFFFFFFFu;
        std::uint32_t opp1  = 0xFFFFFFFFu;
        std::uint32_t count = 0;
    };
    std::unordered_map<std::uint64_t, EdgeAdj> edge_map;
    edge_map.reserve(sw * 3);
    std::vector<std::vector<std::uint32_t>> adj(sw);

    const auto add_edge = [&](std::uint32_t a, std::uint32_t b, std::uint32_t opp) {
        if (a == b) return;
        const auto key = yachiyo_cloth_detail::MakeEdgeKey(a, b);
        auto&      e   = edge_map[key];
        if (e.count == 0) {
            e.opp0  = opp;
            e.count = 1;
            adj[a].push_back(b);
            adj[b].push_back(a);
        } else if (e.count == 1 && opp != e.opp0) {
            e.opp1  = opp;
            e.count = 2;
        }
    };

    for (std::size_t t = 0; t < tri_count; ++t) {
        if (!tri_is_clean[t]) continue;
        const auto ra = cm.indices[t * 3 + 0];
        const auto rb = cm.indices[t * 3 + 1];
        const auto rc = cm.indices[t * 3 + 2];
        if (cm.render_role[ra] != 1u || cm.render_role[rb] != 1u || cm.render_role[rc] != 1u) continue;
        const auto a = cm.render_to_sim[ra];
        const auto b = cm.render_to_sim[rb];
        const auto c = cm.render_to_sim[rc];
        if (a == b || b == c || c == a) continue;
        cm.sim_tris.push_back(a);
        cm.sim_tris.push_back(b);
        cm.sim_tris.push_back(c);
        add_edge(a, b, c);
        add_edge(b, c, a);
        add_edge(c, a, b);
    }

    // 5b. For sleeves (cloth1): shift the single proxy sheet smoothly to the TRUE MID-SURFACE between Front & Back!
    // Halves normal extrusion offset (±15..22mm instead of -55mm), eliminates two-wall jitter completely!
    if (is_sleeve) {
        std::vector<math::vec3f> back_outer_pts;
        back_outer_pts.reserve(vc / 6);
        for (std::uint32_t v = 0; v < vc; ++v) {
            const auto iid = static_cast<std::size_t>(v_island[v]);
            if (island_is_outer_wall[iid] && island_wall_sign[iid] < 0.0f && v_is_clean_outer[v]) {
                back_outer_pts.push_back(cm.bind_pos[v]);
            }
        }
        std::vector<math::vec3f> mid_pos = welded_bind_pos;
        for (std::uint32_t s = 0; s < sw; ++s) {
            const float mb = yachiyo_cloth_detail::Smoothstep(0.10f, 0.45f, cm.sim_mask[s]);
            if (mb <= 1e-4f) continue;
            const auto& pf = welded_bind_pos[s];
            float best_dxy2 = 0.045f * 0.045f;
            math::vec3f best_pb = pf;
            bool found = false;
            for (const auto& pb : back_outer_pts) {
                if (pf.x * pb.x < 0.0f) continue;
                const float dx = pf.x - pb.x;
                const float dy = pf.y - pb.y;
                const float dxy2 = dx * dx + dy * dy;
                if (dxy2 < best_dxy2) {
                    best_dxy2 = dxy2;
                    best_pb   = pb;
                    found     = true;
                }
            }
            if (found) {
                const auto mid = (pf + best_pb) * 0.5f;
                mid_pos[s]     = pf * (1.0f - mb) + mid * mb;
            }
        }
        // 2 passes of gentle 1-ring smoothing on dynamic mid-surface Z to keep bind sheet C2-smooth
        for (int sp = 0; sp < 2; ++sp) {
            auto next_p = mid_pos;
            for (const auto s : cm.dynamic_indices) {
                if (adj[s].empty()) continue;
                math::vec3f avg{0.0f, 0.0f, 0.0f};
                for (const auto nb : adj[s]) avg += mid_pos[nb];
                avg /= static_cast<float>(adj[s].size());
                next_p[s].z = mid_pos[s].z * 0.5f + avg.z * 0.5f;
            }
            mid_pos.swap(next_p);
        }
        welded_bind_pos = std::move(mid_pos);

        // Recompute smooth outward (+Z) normals of the Mid-Surface bind sheet
        std::fill(welded_bind_nrm.begin(), welded_bind_nrm.end(), math::vec3f{0.0f, 0.0f, 0.0f});
        const std::size_t n_st = cm.sim_tris.size() / 3;
        for (std::size_t t = 0; t < n_st; ++t) {
            const auto a = cm.sim_tris[t * 3 + 0];
            const auto b = cm.sim_tris[t * 3 + 1];
            const auto c = cm.sim_tris[t * 3 + 2];
            const auto fn = math::cross(welded_bind_pos[b] - welded_bind_pos[a], welded_bind_pos[c] - welded_bind_pos[a]);
            welded_bind_nrm[a] += fn;
            welded_bind_nrm[b] += fn;
            welded_bind_nrm[c] += fn;
        }
        for (std::uint32_t s = 0; s < sw; ++s) {
            const float nl = welded_bind_nrm[s].norm();
            welded_bind_nrm[s] = nl > 1e-6f ? (welded_bind_nrm[s] / nl) : math::vec3f(0.0f, 0.0f, 1.0f);
        }
        for (int sp = 0; sp < 3; ++sp) {
            auto next_n = welded_bind_nrm;
            for (std::uint32_t s = 0; s < sw; ++s) {
                auto acc = welded_bind_nrm[s] * 1.5f;
                for (const auto nb : adj[s]) {
                    if (math::dot(welded_bind_nrm[s], welded_bind_nrm[nb]) > 0.0f) acc += welded_bind_nrm[nb];
                }
                const float nl = acc.norm();
                next_n[s] = nl > 1e-6f ? (acc / nl) : welded_bind_nrm[s];
            }
            welded_bind_nrm.swap(next_n);
        }
    }

    cm.sim_bind_pos = welded_bind_pos;

    cm.sim_tri_bind_area.reserve(cm.sim_tris.size() / 3);
    for (std::size_t t = 0; t < cm.sim_tris.size() / 3; ++t) {
        const auto a = cm.sim_tris[t * 3 + 0];
        const auto b = cm.sim_tris[t * 3 + 1];
        const auto c = cm.sim_tris[t * 3 + 2];
        cm.sim_tri_bind_area.push_back(
            0.5f * math::cross(welded_bind_pos[b] - welded_bind_pos[a], welded_bind_pos[c] - welded_bind_pos[a]).norm());
    }

    // 5c. Zero-lever-arm tassel bindings (role == 3): bind ALL bow/tassel sub-islands on each side (Left/Right)
    //     to ONE shared Mid-Surface sleeve knot vertex per side so the 3D purple bow & tassels move as one intact piece
    //     and can NEVER split into floating fragments across sharp elbow folds (e.g. clip 21)!
    std::array<std::uint32_t, 2> side_knot_rv{0xFFFFFFFFu, 0xFFFFFFFFu};
    for (std::size_t ii = 0; ii < islands.size(); ++ii) {
        if (island_role[ii] != 3u || islands[ii].empty()) continue;
        const int side = (cm.bind_pos[islands[ii].front()].x >= 0.0f) ? 0 : 1;
        for (const auto rv : islands[ii]) {
            if (side_knot_rv[static_cast<std::size_t>(side)] == 0xFFFFFFFFu ||
                cm.bind_pos[rv].y > cm.bind_pos[side_knot_rv[static_cast<std::size_t>(side)]].y) {
                side_knot_rv[static_cast<std::size_t>(side)] = rv;
            }
        }
    }
    std::array<std::uint32_t, 2> side_anchor_sim{0xFFFFFFFFu, 0xFFFFFFFFu};
    for (int side = 0; side < 2; ++side) {
        const auto krv = side_knot_rv[static_cast<std::size_t>(side)];
        if (krv == 0xFFFFFFFFu) continue;
        const auto& rp      = cm.bind_pos[krv];
        float       best_d2 = 1e9f;
        for (std::uint32_t s = 0; s < sw; ++s) {
            if ((welded_bind_pos[s].x >= 0.0f ? 0 : 1) != side) continue;
            const auto  diff = rp - welded_bind_pos[s];
            const float d2   = math::dot(diff, diff);
            if (d2 < best_d2) {
                best_d2                                      = d2;
                side_anchor_sim[static_cast<std::size_t>(side)] = s;
            }
        }
    }
    for (std::size_t ii = 0; ii < islands.size(); ++ii) {
        if (island_role[ii] != 3u || islands[ii].empty()) continue;
        const int  side   = (cm.bind_pos[islands[ii].front()].x >= 0.0f) ? 0 : 1;
        const auto best_s = side_anchor_sim[static_cast<std::size_t>(side)];
        if (best_s != 0xFFFFFFFFu) {
            for (const auto rv : islands[ii]) {
                cm.tassel_bindings.push_back({.render_v = rv, .anchor_sim = best_s});
            }
        } else {
            for (const auto rv : islands[ii]) cm.render_role[rv] = 0u;
        }
    }

    // 5d. Build Solidify Cage Bindings!
    //   - cloth1 (Single Mid-Surface Sheet): ALL sleeve render vertices (Front Outer, Front Inner, Back Outer, Back Inner, Bevels)
    //     bind onto the single Mid-Surface sheet with strict layer-ordered thickness & smooth arm skin_blend!
    //   - cloth2 (Skirt): unchanged inner lining cage binding behind outer skirt!
    std::size_t cage_fallbacks = 0;
    if (is_sleeve) {
        // Reclassify Front Outer render vertices to role == 2 so ALL sleeve vertices deform via the single Mid-Surface cage!
        for (std::uint32_t v = 0; v < vc; ++v) {
            if (cm.render_role[v] == 1u) cm.render_role[v] = 2u;
        }

        // Spatial grid over Mid-Surface sim_tris
        const std::size_t n_mt = cm.sim_tris.size() / 3;
        std::unordered_map<yachiyo_cloth_detail::GridKey, std::vector<std::uint32_t>, yachiyo_cloth_detail::GridKeyHash> mid_grid;
        for (std::uint32_t t = 0; t < static_cast<std::uint32_t>(n_mt); ++t) {
            const auto& pa = welded_bind_pos[cm.sim_tris[t * 3 + 0]];
            const auto& pb = welded_bind_pos[cm.sim_tris[t * 3 + 1]];
            const auto& pc = welded_bind_pos[cm.sim_tris[t * 3 + 2]];
            const auto x0 = static_cast<std::int64_t>(std::floor(std::min({pa.x, pb.x, pc.x}) / kTriCell));
            const auto x1 = static_cast<std::int64_t>(std::floor(std::max({pa.x, pb.x, pc.x}) / kTriCell));
            const auto y0 = static_cast<std::int64_t>(std::floor(std::min({pa.y, pb.y, pc.y}) / kTriCell));
            const auto y1 = static_cast<std::int64_t>(std::floor(std::max({pa.y, pb.y, pc.y}) / kTriCell));
            const auto z0 = static_cast<std::int64_t>(std::floor(std::min({pa.z, pb.z, pc.z}) / kTriCell));
            const auto z1 = static_cast<std::int64_t>(std::floor(std::max({pa.z, pb.z, pc.z}) / kTriCell));
            for (auto gx = x0; gx <= x1; ++gx)
                for (auto gy = y0; gy <= y1; ++gy)
                    for (auto gz = z0; gz <= z1; ++gz)
                        mid_grid[{gx, gy, gz}].push_back(t);
        }

        cm.cage_bindings.reserve(vc);
        for (std::uint32_t v = 0; v < vc; ++v) {
            if (cm.render_role[v] != 2u) continue;
            const auto& p    = cm.bind_pos[v];
            const auto  iid  = static_cast<std::size_t>(v_island[v]);
            const float wsign = island_wall_sign[iid];
            const bool  is_ext_wall = (island_is_outer_wall[iid] && v_is_clean_outer[v]);

            std::uint32_t best_t  = 0xFFFFFFFFu;
            float         best_d2 = 1e9f;
            math::vec3f   best_pt{0.0f, 0.0f, 0.0f};
            float         bu = 1.0f, bv = 0.0f, bw = 0.0f;

            const auto cx = static_cast<std::int64_t>(std::floor(p.x / kTriCell));
            const auto cy = static_cast<std::int64_t>(std::floor(p.y / kTriCell));
            const auto cz = static_cast<std::int64_t>(std::floor(p.z / kTriCell));
            for (int rad : {1, 2}) {
                if (best_t != 0xFFFFFFFFu) break;
                for (int dx = -rad; dx <= rad; ++dx) {
                    for (int dy = -rad; dy <= rad; ++dy) {
                        for (int dz = -rad; dz <= rad; ++dz) {
                            const auto it = mid_grid.find({cx + dx, cy + dy, cz + dz});
                            if (it == mid_grid.end()) continue;
                            for (const auto t : it->second) {
                                const auto sa = cm.sim_tris[t * 3 + 0];
                                const auto sb = cm.sim_tris[t * 3 + 1];
                                const auto sc = cm.sim_tris[t * 3 + 2];
                                if (p.x * welded_bind_pos[sa].x < 0.0f) continue;
                                math::vec3f q;
                                float u, vv, w;
                                yachiyo_cloth_detail::ClosestPointOnTriangle(
                                    p, welded_bind_pos[sa], welded_bind_pos[sb], welded_bind_pos[sc], q, u, vv, w);
                                const auto  diff = p - q;
                                const float d2   = math::dot(diff, diff);
                                if (d2 < best_d2) {
                                    best_d2 = d2; best_t = t; best_pt = q; bu = u; bv = vv; bw = w;
                                }
                            }
                        }
                    }
                }
            }
            if (best_t == 0xFFFFFFFFu) {
                for (std::uint32_t t = 0; t < static_cast<std::uint32_t>(n_mt); ++t) {
                    const auto sa = cm.sim_tris[t * 3 + 0];
                    const auto sb = cm.sim_tris[t * 3 + 1];
                    const auto sc = cm.sim_tris[t * 3 + 2];
                    if (p.x * welded_bind_pos[sa].x < 0.0f) continue;
                    math::vec3f q;
                    float u, vv, w;
                    yachiyo_cloth_detail::ClosestPointOnTriangle(
                        p, welded_bind_pos[sa], welded_bind_pos[sb], welded_bind_pos[sc], q, u, vv, w);
                    const auto  diff = p - q;
                    const float d2   = math::dot(diff, diff);
                    if (d2 < best_d2) {
                        best_d2 = d2; best_t = t; best_pt = q; bu = u; bv = vv; bw = w;
                    }
                }
            }
            if (best_t == 0xFFFFFFFFu) {
                cm.render_role[v] = 0u;
                ++cage_fallbacks;
                continue;
            }

            const auto sa = cm.sim_tris[best_t * 3 + 0];
            const auto sb = cm.sim_tris[best_t * 3 + 1];
            const auto sc = cm.sim_tris[best_t * 3 + 2];
            math::vec3f T, B, N;
            if (!yachiyo_cloth_detail::BuildSmoothTriFrame(
                    welded_bind_pos[sa], welded_bind_pos[sb], welded_bind_pos[sc],
                    welded_bind_nrm[sa], welded_bind_nrm[sb], welded_bind_nrm[sc],
                    bu, bv, bw, T, B, N)) {
                cm.render_role[v] = 0u;
                ++cage_fallbacks;
                continue;
            }

            const auto  delta = p - best_pt;
            const float off_t = math::dot(delta, T);
            const float off_b = math::dot(delta, B);
            float       off_n = math::dot(delta, N);

            // Strict layer-ordered Mid-Surface extrusion offsets (guaranteed outer<->inner clearance!):
            //   Front Outer: [+5mm, +22mm] | Front Inner/Bevel: [+1mm, +16mm]
            //   Back  Inner/Bevel: [-16mm, -1mm] | Back Outer: [-22mm, -5mm]
            if (wsign > 0.0f) {
                if (is_ext_wall) off_n = std::clamp(off_n, 0.005f, 0.022f);
                else off_n = std::clamp(off_n - 0.0025f, 0.001f, 0.016f);
            } else {
                if (is_ext_wall) off_n = std::clamp(off_n, -0.022f, -0.005f);
                else off_n = std::clamp(off_n + 0.0025f, -0.016f, -0.001f);
            }

            // Combine proxy triangle mask WITH render vertex's OWN sleeve weight so pinned Back-armpit vertices
            // (v_free_w == 0) stay 100% locked to the arm/shoulder bone instead of swinging on tangential lever arms!
            const float avg_mask   = bu * cm.sim_mask[sa] + bv * cm.sim_mask[sb] + bw * cm.sim_mask[sc];
            const float v_own_mask = yachiyo_cloth_detail::Smoothstep(0.18f, 0.78f, v_free_w[v]);
            const float eff_mask   = std::min(avg_mask, v_own_mask);
            float       skin_blend = yachiyo_cloth_detail::Smoothstep(0.02f, 0.35f, eff_mask);
            const float off_tb     = std::hypot(off_t, off_b);
            if (p.y > 0.95f && off_tb > 0.012f) {
                skin_blend *= (1.0f - yachiyo_cloth_detail::Smoothstep(0.012f, 0.026f, off_tb));
            }

            cm.cage_bindings.push_back({
                .render_v   = v,
                .sim_a      = sa,
                .sim_b      = sb,
                .sim_c      = sc,
                .bary_u     = bu,
                .bary_v     = bv,
                .bary_w     = bw,
                .off_t      = off_t,
                .off_b      = off_b,
                .off_n      = off_n,
                .nrm_t      = math::dot(cm.bind_nrm[v], T),
                .nrm_b      = math::dot(cm.bind_nrm[v], B),
                .nrm_n      = math::dot(cm.bind_nrm[v], N),
                .skin_blend = skin_blend,
            });
        }
    } else {
        cm.cage_bindings.reserve(vc / 2);
        for (std::uint32_t v = 0; v < vc; ++v) {
            if (cm.render_role[v] != 2u) continue;
            const auto ii   = static_cast<std::size_t>(v_island[v]);
            const auto role = island_role[ii];
            std::uint32_t best_ti = 0xFFFFFFFFu;
            math::vec3f   best_pt;
            float         bu = 1.0f, bv = 0.0f, bw = 0.0f;
            const std::int32_t req_iid = (role == 1u) ? static_cast<std::int32_t>(ii) : -1;
            const bool         opp_nrm = (role == 2u);
            float d = find_best_outer_tri(v, opp_nrm, req_iid, 1, best_ti, best_pt, bu, bv, bw);
            if (best_ti == 0xFFFFFFFFu) d = find_best_outer_tri(v, opp_nrm, req_iid, 3, best_ti, best_pt, bu, bv, bw);
            if (best_ti == 0xFFFFFFFFu) d = find_best_outer_tri(v, false, req_iid, 3, best_ti, best_pt, bu, bv, bw);
            if (best_ti == 0xFFFFFFFFu || d > 0.20f) {
                cm.render_role[v] = 0u;
                ++cage_fallbacks;
                continue;
            }
            const auto& rt = outer_raw_tris[best_ti];
            const auto  sa = cm.render_to_sim[rt.a];
            const auto  sb = cm.render_to_sim[rt.b];
            const auto  sc = cm.render_to_sim[rt.c];
            if (sa == 0xFFFFFFFFu || sb == 0xFFFFFFFFu || sc == 0xFFFFFFFFu) {
                cm.render_role[v] = 0u;
                continue;
            }
            math::vec3f T, B, N;
            if (!yachiyo_cloth_detail::BuildSmoothTriFrame(
                    welded_bind_pos[sa], welded_bind_pos[sb], welded_bind_pos[sc],
                    welded_bind_nrm[sa], welded_bind_nrm[sb], welded_bind_nrm[sc],
                    bu, bv, bw, T, B, N)) {
                cm.render_role[v] = 0u;
                continue;
            }
            const auto  delta = cm.bind_pos[v] - best_pt;
            const float off_t = math::dot(delta, T);
            const float off_b = math::dot(delta, B);
            float       off_n = math::dot(delta, N);
            if (role == 2u) off_n = std::clamp(off_n, -0.014f, -0.0024f);
            else if (role == 1u) off_n = std::clamp(off_n, -0.007f, -0.0005f);

            cm.cage_bindings.push_back({
                .render_v   = v,
                .sim_a      = sa,
                .sim_b      = sb,
                .sim_c      = sc,
                .bary_u     = bu,
                .bary_v     = bv,
                .bary_w     = bw,
                .off_t      = off_t,
                .off_b      = off_b,
                .off_n      = off_n,
                .nrm_t      = math::dot(cm.bind_nrm[v], T),
                .nrm_b      = math::dot(cm.bind_nrm[v], B),
                .nrm_n      = math::dot(cm.bind_nrm[v], N),
                .skin_blend = 1.0f,
            });
        }
    }
    if (log_diag && is_sleeve) {
        std::cout << "[cloth1 single-sheet] proxy=" << sw << " cage=" << cm.cage_bindings.size()
                  << " cage_fallbacks=" << cage_fallbacks << "\n";
    }

    // True inextensible silk weave (stretch compliance = 0.0!) + resolution-scaled dihedral bending compliance @ 600Hz:
    // On 4x finer 18mm sleeve mesh (4 hinges in series per fold), dihedral_comp = 5.0 yields crisp smooth silk folds without micro-crumpling!
    const float stretch_comp  = 0.0f;
    const float dihedral_comp = is_sleeve ? 5.0f : 1.2f;
    const float min_dih_edge  = is_sleeve ? 0.005f : 0.008f;
    const float min_dih_area  = is_sleeve ? 3.0e-5f : 1.2e-4f;
    const float min_dih_h     = is_sleeve ? 0.004f : 0.006f;

    for (const auto& [ekey, eadj] : edge_map) {
        const auto a = static_cast<std::uint32_t>(ekey >> 32);
        const auto b = static_cast<std::uint32_t>(ekey & 0xFFFFFFFFu);
        if (cm.inv_mass[a] > 0.0f || cm.inv_mass[b] > 0.0f) {
            const float len = (welded_bind_pos[a] - welded_bind_pos[b]).norm();
            if (len > 1.5e-3f) {
                const float min_m = std::min(cm.sim_mask[a], cm.sim_mask[b]);
                const float ecomp = (min_m < 0.25f) ? 2.0e-7f : stretch_comp;
                cm.stretch_constraints.push_back({.i = a, .j = b, .rest_len = len, .compliance = ecomp});
            }
        }
        if (eadj.count == 2) {
            const auto c = eadj.opp0;
            const auto d = eadj.opp1;
            if (c != d && (cm.inv_mass[c] > 0.0f || cm.inv_mass[d] > 0.0f)) {
                const auto& pa = welded_bind_pos[a];
                const auto& pb = welded_bind_pos[b];
                const auto& pc = welded_bind_pos[c];
                const auto& pd = welded_bind_pos[d];
                const auto  e  = pb - pa;
                const float el = e.norm();
                const float a1 = math::cross(e, pc - pa).norm();
                const float a2 = math::cross(pd - pa, e).norm();
                if (el >= min_dih_edge && a1 >= min_dih_area && a2 >= min_dih_area &&
                    (a1 / el) >= min_dih_h && (a2 / el) >= min_dih_h) {
                    const float bind_dih = yachiyo_cloth_detail::ComputeDihedralAngle(pa, pb, pc, pd);
                    if (std::abs(bind_dih) < 2.2f) {
                        float edge_comp = dihedral_comp;
                        if (is_sleeve) {
                            // Orthotropic "Bamboo Scroll" (竹简) bending stiffness on kimono sleeves:
                            //   - Bind pose: arm runs along X (transverse/横向), sleeve hangs along Y (longitudinal/纵向).
                            //   - Horizontal hinge (e || X) bends the sleeve VERTICALLY (纵向, perpendicular to arm) -> SOFT (c_long = 6.5)!
                            //   - Vertical hinge   (e || Y) bends the sleeve HORIZONTALLY (横向, along arm width)   -> STIFF (c_trans = 0.08, ~80x stiffer)!
                            //   - Ramped by mask^2 so the elbow/armpit stays flexible while the hanging sleeve panel holds crisp bamboo-slat width!
                            const float r_xy   = std::hypot(e.x, e.y);
                            const float sin_h  = (r_xy > 1e-5f) ? (std::abs(e.y) / r_xy) : 0.0f;
                            const float m_eff  = std::min(0.5f * (cm.sim_mask[a] + cm.sim_mask[b]),
                                                          0.5f * (cm.sim_mask[c] + cm.sim_mask[d]));
                            const float tw     = (sin_h * sin_h) * (m_eff * m_eff);
                            constexpr float kLong  = 1.0f / 6.5f;
                            constexpr float kTrans = 1.0f / 0.08f;
                            edge_comp = 1.0f / (kLong * (1.0f - tw) + kTrans * tw);
                        }
                        cm.interior_edges.push_back({
                            .a = a, .b = b, .opp0 = c, .opp1 = d,
                            .bind_dihedral = bind_dih, .compliance = edge_comp, .lambda = 0.0f,
                        });
                    }
                }
            }
        }
    }

    // 6b. Multi-Grid 2-Hop & 4-Hop Structural Skip Constraints on subdivided sleeves:
    //   - Horizontal slats (|d0.x| > 0.85, free hanging panel mask >= 0.45): soft BILATERAL bamboo-slat bars (cm.pouch_constraints)
    //     that keep the horizontal sleeve width & bottom hem crisp and straight like bamboo slats without resisting vertical rolling!
    //   - Vertical/diagonal paths: strictly UNILATERAL tension-only (cm.bend_constraints, 0% vertical bending resistance!).
    if (is_sleeve) {
        std::unordered_set<std::uint64_t> skip_seen;
        skip_seen.reserve(sw * 4);
        for (std::uint32_t u = 0; u < sw; ++u) {
            const auto& pu = welded_bind_pos[u];
            for (const auto v : adj[u]) {
                const auto  e0 = welded_bind_pos[v] - pu;
                const float l0 = e0.norm();
                if (l0 < 1e-4f) continue;
                const auto    d0   = e0 / l0;
                float         geo  = l0;
                std::uint32_t prev = u;
                std::uint32_t cur  = v;
                for (int hop = 2; hop <= 4; ++hop) {
                    std::uint32_t best_nxt = 0xFFFFFFFFu;
                    float         best_dot = 0.94f;
                    float         best_len = 0.0f;
                    const auto&   pc       = welded_bind_pos[cur];
                    for (const auto nb : adj[cur]) {
                        if (nb == prev) continue;
                        const auto  en = welded_bind_pos[nb] - pc;
                        const float ln = en.norm();
                        if (ln < 1e-4f) continue;
                        const float dp = math::dot(en / ln, d0);
                        if (dp > best_dot) {
                            best_dot = dp;
                            best_nxt = nb;
                            best_len = ln;
                        }
                    }
                    if (best_nxt == 0xFFFFFFFFu) break;
                    geo += best_len;
                    prev = cur;
                    cur  = best_nxt;
                    if ((hop == 2 || hop == 4) && (cm.inv_mass[u] > 0.0f || cm.inv_mass[cur] > 0.0f)) {
                        const auto key = yachiyo_cloth_detail::MakeEdgeKey(u, cur);
                        if (skip_seen.insert(key).second) {
                            const float min_m = std::min(cm.sim_mask[u], cm.sim_mask[cur]);
                            if (std::abs(d0.x) > 0.85f && min_m >= 0.45f) {
                                // Horizontal bamboo-slat bar (parallel to arm): resists sideways buckling/scrunching!
                                const float chord_len = (welded_bind_pos[u] - welded_bind_pos[cur]).norm();
                                cm.pouch_constraints.push_back({
                                    .i          = u,
                                    .j          = cur,
                                    .rest_len   = chord_len,
                                    .compliance = (hop == 2) ? 8.0e-5f : 4.0e-5f,
                                });
                            } else {
                                cm.bend_constraints.push_back({
                                    .i          = u,
                                    .j          = cur,
                                    .rest_len   = geo * 1.002f,
                                    .compliance = 0.0f,
                                });
                            }
                        }
                    }
                }
            }
        }
    }

    // 7. Single-Sheet Sleeves (cloth1: ZERO Front<->Back pouch fighting!) / Skirt Outer-Layer Ordering Matrix (cloth2)
    if (is_sleeve) {
        if (log_diag) {
            int deg_le2 = 0;
            for (const auto s : cm.dynamic_indices) {
                if (adj[s].size() <= 2) ++deg_le2;
            }
            std::cout << "[SLEEVE SINGLE-SHEET DIAG] mid_proxy=" << sw
                      << " dynamic=" << cm.dynamic_indices.size()
                      << " cage_bound=" << cm.cage_bindings.size()
                      << " pouch_pairs=0 dyn_deg<=2=" << deg_le2 << "\n";
        }
    } else {
        // 7b. Automatic Skirt Outer-Layer Ordering Matrix (e.g. Outer Indigo Skirt outside Inner Cyan Petticoat!)
        const auto N = cm.num_islands;
        cm.island_outside_matrix.assign(static_cast<std::size_t>(N) * N, 0u);
        std::vector<int> pos_votes(static_cast<std::size_t>(N) * N, 0);
        std::vector<int> neg_votes(static_cast<std::size_t>(N) * N, 0);

        SpatialHash bhash;
        bhash.cell_size = 0.045f;
        bhash.Clear(sw);
        for (std::uint32_t s = 0; s < sw; ++s) bhash.Insert(welded_bind_pos[s], 0u, s);

        for (std::uint32_t s = 0; s < sw; ++s) {
            const auto  ia_id = cm.sim_island_id[s];
            const auto& ps    = welded_bind_pos[s];
            const auto  cx    = static_cast<std::int32_t>(std::floor(ps.x / bhash.cell_size));
            const auto  cy    = static_cast<std::int32_t>(std::floor(ps.y / bhash.cell_size));
            const auto  cz    = static_cast<std::int32_t>(std::floor(ps.z / bhash.cell_size));
            for (int dx = -1; dx <= 1; ++dx) {
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dz = -1; dz <= 1; ++dz) {
                        const auto b = bhash.HashCoord(cx + dx, cy + dy, cz + dz);
                        for (std::uint32_t e = bhash.head[b]; e != 0xFFFFFFFFu; e = bhash.next[e]) {
                            const auto j     = bhash.part_id[e];
                            const auto ib_id = cm.sim_island_id[j];
                            if (ia_id == ib_id) continue;
                            const auto  diff = ps - welded_bind_pos[j];
                            const float d2   = math::dot(diff, diff);
                            if (d2 < 0.045f * 0.045f && d2 > 1e-6f) {
                                const float sd = math::dot(diff, welded_bind_nrm[j]);
                                const auto  idx = static_cast<std::size_t>(ia_id) * N + ib_id;
                                if (sd > 0.002f) ++pos_votes[idx];
                                else if (sd < -0.002f) ++neg_votes[idx];
                            }
                        }
                    }
                }
            }
        }
        for (std::uint32_t a = 0; a < N; ++a) {
            for (std::uint32_t b = 0; b < N; ++b) {
                if (a == b) continue;
                const auto idx = static_cast<std::size_t>(a) * N + b;
                if (pos_votes[idx] > 15 && pos_votes[idx] > neg_votes[idx] * 2) {
                    cm.island_outside_matrix[idx] = 1u;
                }
            }
        }
        // Pre-filter skirt dynamic particles whose island actually sits outside an inner layer!
        std::vector<bool> island_has_inner(N, false);
        for (std::uint32_t a = 0; a < N; ++a) {
            for (std::uint32_t b = 0; b < N; ++b) {
                if (cm.island_outside_matrix[static_cast<std::size_t>(a) * N + b]) {
                    island_has_inner[a] = true;
                    break;
                }
            }
        }
        for (const auto s : cm.dynamic_indices) {
            if (island_has_inner[cm.sim_island_id[s]]) cm.c2c_outer_indices.push_back(s);
        }
    }

    // 8. Long-Range Attachment (LRA) Geodesic Tethers (Multi-source Dijkstra from all pinned vertices)
    {
        std::vector<float>         dist(sw, std::numeric_limits<float>::infinity());
        std::vector<std::uint32_t> nearest_anchor(sw, 0xFFFFFFFFu);
        using QItem = std::pair<float, std::uint32_t>;
        std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;

        for (std::uint32_t s = 0; s < sw; ++s) {
            if (cm.inv_mass[s] == 0.0f) {
                dist[s]           = 0.0f;
                nearest_anchor[s] = s;
                pq.emplace(0.0f, s);
            }
        }
        while (!pq.empty()) {
            const auto [d, u] = pq.top();
            pq.pop();
            if (d > dist[u]) continue;
            for (const auto v : adj[u]) {
                const float nd = d + (welded_bind_pos[u] - welded_bind_pos[v]).norm();
                if (nd < dist[v]) {
                    dist[v]           = nd;
                    nearest_anchor[v] = nearest_anchor[u];
                    pq.emplace(nd, v);
                }
            }
        }
        std::size_t unanchored = 0;
        for (const auto s : cm.dynamic_indices) {
            if (nearest_anchor[s] != 0xFFFFFFFFu && std::isfinite(dist[s]) && dist[s] > 1e-4f) {
                cm.lra_tethers.push_back({.particle = s, .anchor = nearest_anchor[s], .max_len = dist[s] * 1.04f});
            } else {
                ++unanchored;
            }
        }
        std::cout << "[XPBD Proxy Cloth] " << mb.name
                  << ": proxy=" << sw << " dynamic=" << cm.dynamic_indices.size()
                  << " cage_bound_inner=" << cm.cage_bindings.size()
                  << " stretch=" << cm.stretch_constraints.size()
                  << " dihedral=" << cm.interior_edges.size()
                  << " pouch=" << cm.pouch_pairs.size()
                  << " c2c_outer=" << cm.c2c_outer_indices.size()
                  << " lra=" << cm.lra_tethers.size()
                  << " unanchored=" << unanchored << "\n";
        if (log_diag) {
            float sum_el = 0.0f, max_el = 0.0f;
            for (const auto& sc : cm.stretch_constraints) {
                sum_el += sc.rest_len;
                max_el  = std::max(max_el, sc.rest_len);
            }
            std::cout << "  [" << mb.name << "] avg_edge="
                      << (cm.stretch_constraints.empty() ? 0.0f : (sum_el / cm.stretch_constraints.size()) * 1000.0f)
                      << "mm max_edge=" << (max_el * 1000.0f) << "mm\n";
        }
    }

    cm.sim_adj = std::move(adj);

    // 9. Persistent MapWrite GPU vertex buffers + Inner-Lining-Excluded Outline Index Buffer!
    // Excluding hidden back-facing inner linings (render_role == 2) from CullMode::Front Outline Pass
    // mathematically eliminates dark-maroon outline patches poking through concave silk/skirt folds
    // while preserving 100% crisp outer silhouette outlines on Front/Back sleeves, skirt, bodice & tassels!
    cm.out_pos = cm.bind_pos;
    cm.out_nrm = cm.bind_nrm;

    cm.gpu_pos = gfx::GPUBuffer::Create(
        resources.device,
        {
            .name   = std::pmr::string(std::format("YachiyoClothPos_{}", mb.name)),
            .size   = static_cast<std::size_t>(vc) * sizeof(math::vec3f),
            .usages = gfx::GPUBufferUsageFlags::Vertex | gfx::GPUBufferUsageFlags::MapWrite,
        });
    cm.gpu_nrm = gfx::GPUBuffer::Create(
        resources.device,
        {
            .name   = std::pmr::string(std::format("YachiyoClothNrm_{}", mb.name)),
            .size   = static_cast<std::size_t>(vc) * sizeof(math::vec3f),
            .usages = gfx::GPUBufferUsageFlags::Vertex | gfx::GPUBufferUsageFlags::MapWrite,
        });

    std::vector<std::uint32_t> outline_idx;
    outline_idx.reserve(cm.indices.size());
    cm.outline_submesh_ranges.reserve(mb.submeshes.size());
    for (const auto& sm : mb.submeshes) {
        const std::size_t start_out = outline_idx.size();
        const std::size_t sm_tris   = sm.index_count / 3;
        for (std::size_t t = 0; t < sm_tris; ++t) {
            const auto a = cm.indices[sm.first_index + t * 3 + 0];
            const auto b = cm.indices[sm.first_index + t * 3 + 1];
            const auto c = cm.indices[sm.first_index + t * 3 + 2];
            if (is_sleeve ? (!v_is_outer_wall[a] || !v_is_outer_wall[b] || !v_is_outer_wall[c])
                          : (cm.render_role[a] == 2u || cm.render_role[b] == 2u || cm.render_role[c] == 2u)) continue;
            outline_idx.push_back(a);
            outline_idx.push_back(b);
            outline_idx.push_back(c);
        }
        cm.outline_submesh_ranges.emplace_back(start_out, outline_idx.size() - start_out);
    }
    if (!outline_idx.empty()) {
        cm.gpu_outline_indices = gfx::GPUBuffer::Create(
            resources.device,
            {
                .name   = std::pmr::string(std::format("YachiyoClothOutlineIdx_{}", mb.name)),
                .size   = outline_idx.size() * sizeof(std::uint32_t),
                .usages = gfx::GPUBufferUsageFlags::Index | gfx::GPUBufferUsageFlags::MapWrite,
            });
        if (auto* p = cm.gpu_outline_indices->Map()) {
            std::memcpy(p, outline_idx.data(), outline_idx.size() * sizeof(std::uint32_t));
            cm.gpu_outline_indices->UnMap();
        }
    }

    m_Meshes.push_back(std::move(cm));
}

void YachiyoClothSim::ComputeKinematicTargets(const YachiyoRigAsset& rig, ClothMesh& cm, bool copy_to_prev) {
    const auto& mb      = rig.meshes[cm.mesh_index];
    const auto& sm      = mb.entity.Get<asset::SkinnedMesh>();
    const auto& mesh_wm = mb.entity.Get<asset::Transform>().world_matrix;
    const auto  w2m     = math::inverse(mesh_wm);
    const auto  ibms    = sm.skin->GetInverseBindMatrices();
    const auto  jcount  = sm.joints.size();

    std::vector<math::mat4f> palette(jcount);
    for (std::size_t j = 0; j < jcount; ++j) {
        palette[j] = w2m * sm.joints[j].Get<asset::Transform>().world_matrix * ibms[j];
    }

    if (copy_to_prev) {
        cm.skin_pos_prev = cm.skin_pos_curr;
    }

    const auto skin_point = [&](std::uint32_t rv, const math::vec3f& bp, math::vec3f& out_p, math::vec3f& out_n) {
        const auto& bn = cm.bind_nrm[rv];
        const auto& bi = cm.blend_idx[rv];
        const auto& bw = cm.blend_wgt[rv];
        math::vec3f p{0.0f, 0.0f, 0.0f};
        math::vec3f n{0.0f, 0.0f, 0.0f};
        float       wsum = 0.0f;
        for (unsigned k = 0; k < 4; ++k) {
            const float w = bw[k];
            if (w <= 1e-6f) continue;
            const auto& M = palette[bi[k]];
            p += yachiyo_cloth_detail::TransformPoint(M, bp) * w;
            n += yachiyo_cloth_detail::TransformDir(M, bn) * w;
            wsum += w;
        }
        if (wsum > 1e-6f) {
            p /= wsum;
            const float nl = n.norm();
            n = nl > 1e-5f ? (n / nl) : bn;
        } else {
            p = bp;
            n = bn;
        }
        out_p = p;
        out_n = n;
    };

    for (std::uint32_t s = 0; s < cm.sim_vcount; ++s) {
        skin_point(cm.sim_rep_render[s], cm.sim_bind_pos[s], cm.skin_pos_curr[s], cm.skin_nrm_curr[s]);
    }

    // Skin all rigid (role == 0), tassel (role == 3), single-sheet sleeve (role == 2 && is_sleeve, for skin_blend), and pinned outer proxy render vertices
    for (std::uint32_t v = 0; v < cm.render_vcount; ++v) {
        const auto r = cm.render_role[v];
        if (r == 0u || r == 3u || (r == 2u && cm.is_sleeve) ||
            (r == 1u && cm.inv_mass[cm.render_to_sim[v]] == 0.0f)) {
            skin_point(v, cm.bind_pos[v], cm.out_pos[v], cm.out_nrm[v]);
        }
    }

    if (!copy_to_prev) {
        cm.skin_pos_prev = cm.skin_pos_curr;
    }
}

void YachiyoClothSim::GatherBodyColliders(const YachiyoRigAsset& rig, std::vector<WorldCollider>& out) const {
    out.clear();
    out.reserve(rig.colliders.size() + 6);

    for (const auto& c : rig.colliders) {
        // Skip single-chain Plane colliders (e.g. FrontSkirt plane) — applying a one-sided plane globally
        // to a 360-degree skirt teleports the back half of the skirt through the body!
        if (c.shape_type == 2u) continue;
        const auto& nname   = rig.node_names[c.node_index];
        const auto& wm      = rig.nodes[c.node_index].Get<asset::Transform>().world_matrix;
        const auto  c_world = wm * (math::translate(c.local_pos) * math::rotate(c.local_rot));
        const math::vec3f center{c_world[0][3], c_world[1][3], c_world[2][3]};
        const math::vec3f axis_y = math::normalize(math::vec3f{c_world[0][1], c_world[1][1], c_world[2][1]});

        // Route colliders cleanly by anatomy & radius:
        // Giant non-anatomical VRC envelope colliders (r > 0.11m on Hips, intended for outer twintails/sleeves)
        // penetrate the inner bind-pose skirt by 80mm -> route ONLY anatomical leg/hip colliders (r <= 0.11m) to cloth2!
        std::uint8_t mask = 3u;
        if (nname.find("Arm") != std::string::npos || nname.find("Hand") != std::string::npos ||
            nname.find("Shoulder") != std::string::npos || nname.find("Head") != std::string::npos) {
            mask = 1u;
        } else if (nname.find("Leg") != std::string::npos || nname.find("Foot") != std::string::npos) {
            mask = 2u;
        } else if (c.radius > 0.11f) {
            // Giant Hips envelope capsules (r=0.14..0.17m) -> sleeves only (never pierce inner skirt!)
            mask = 1u;
        }

        WorldCollider wc;
        wc.shape_type    = c.shape_type;
        wc.inside_bounds = c.inside_bounds;
        wc.layer_mask    = mask;
        wc.radius        = c.radius;
        if (c.shape_type == 1) {
            const float half_seg = std::max(0.0f, c.height * 0.5f - c.radius);
            wc.p0 = center - axis_y * half_seg;
            wc.p1 = center + axis_y * half_seg;
        } else if (c.shape_type == 2) {
            wc.p0 = center;
            wc.p1 = axis_y;
        } else {
            wc.p0 = center;
            wc.p1 = center;
        }
        out.push_back(wc);
    }

    // Exact anatomical Mendako/Waist/Torso/Head colliders mapped via world_matrix * inv_bind_matrix
    if (m_Spine0NodeIdx >= 0 && m_HasSpine0InvBind && static_cast<std::size_t>(m_Spine0NodeIdx) < rig.nodes.size()) {
        const auto delta = rig.nodes[static_cast<std::size_t>(m_Spine0NodeIdx)].Get<asset::Transform>().world_matrix * m_Spine0InvBind;
        const auto m_lo  = yachiyo_cloth_detail::TransformPoint(delta, {0.0f, 1.05f, 0.145f});
        const auto m_hi  = yachiyo_cloth_detail::TransformPoint(delta, {0.0f, 1.18f, 0.130f});
        const auto w_c   = yachiyo_cloth_detail::TransformPoint(delta, {0.0f, 1.01f, 0.00f});
        out.push_back({.shape_type = 1, .layer_mask = 1u, .radius = 0.135f, .p0 = m_lo, .p1 = m_hi});
        out.push_back({.shape_type = 0, .layer_mask = 3u, .radius = 0.095f, .p0 = w_c, .p1 = w_c});
    }
    if (m_Spine2NodeIdx >= 0 && m_HasSpine2InvBind && static_cast<std::size_t>(m_Spine2NodeIdx) < rig.nodes.size()) {
        const auto delta = rig.nodes[static_cast<std::size_t>(m_Spine2NodeIdx)].Get<asset::Transform>().world_matrix * m_Spine2InvBind;
        const auto p_lo  = yachiyo_cloth_detail::TransformPoint(delta, {0.0f, 1.14f, 0.00f});
        const auto p_hi  = yachiyo_cloth_detail::TransformPoint(delta, {0.0f, 1.31f, 0.00f});
        out.push_back({.shape_type = 1, .layer_mask = 1u, .radius = 0.125f, .p0 = p_lo, .p1 = p_hi});
    }
    if (m_HeadNodeIdx >= 0 && m_HasHeadInvBind && static_cast<std::size_t>(m_HeadNodeIdx) < rig.nodes.size()) {
        const auto delta = rig.nodes[static_cast<std::size_t>(m_HeadNodeIdx)].Get<asset::Transform>().world_matrix * m_HeadInvBind;
        const auto hp    = yachiyo_cloth_detail::TransformPoint(delta, {0.0f, 1.49f, 0.01f});
        out.push_back({.shape_type = 0, .layer_mask = 1u, .radius = 0.115f, .p0 = hp, .p1 = hp});
    }
}

void YachiyoClothSim::UpdateProxyNormals(ClothMesh& cm) {
    std::fill(cm.sim_nrm.begin(), cm.sim_nrm.end(), math::vec3f{0.0f, 0.0f, 0.0f});
    const auto* pos = cm.pos.data();
    auto*       nrm = cm.sim_nrm.data();
    const auto* tri = cm.sim_tris.data();
    const std::size_t ntri = cm.sim_tris.size() / 3;
    for (std::size_t t = 0; t < ntri; ++t) {
        const auto a  = tri[t * 3 + 0];
        const auto b  = tri[t * 3 + 1];
        const auto c  = tri[t * 3 + 2];
        const auto fn = math::cross(pos[b] - pos[a], pos[c] - pos[a]);
        nrm[a] += fn;
        nrm[b] += fn;
        nrm[c] += fn;
    }
    for (std::uint32_t s = 0; s < cm.sim_vcount; ++s) {
        const float nl = nrm[s].norm();
        nrm[s]         = nl > 1e-6f ? (nrm[s] / nl) : cm.skin_nrm_curr[s];
    }

    // Laplacian normal smoothing over 1-ring adjacency (9 passes on single-sheet sleeves -> C^2 smooth cage normal, 1 pass on skirt)
    // Reuses pre-allocated m_SmoothNrmBuf (zero per-substep heap allocations!)
    if (cm.sim_adj.size() == cm.sim_vcount) {
        const int passes = cm.is_sleeve ? 9 : 1;
        m_SmoothNrmBuf.resize(cm.sim_vcount);
        const float w_center = cm.is_sleeve ? 0.5f : 1.5f;
        for (int p = 0; p < passes; ++p) {
            const auto* src = cm.sim_nrm.data();
            for (std::uint32_t s = 0; s < cm.sim_vcount; ++s) {
                auto acc = src[s] * w_center;
                for (const auto nb : cm.sim_adj[s]) {
                    if (cm.is_sleeve || math::dot(src[s], src[nb]) > 0.0f) acc += src[nb];
                }
                const float nl    = acc.norm();
                m_SmoothNrmBuf[s] = nl > 1e-6f ? (acc / nl) : src[s];
            }
            cm.sim_nrm.swap(m_SmoothNrmBuf);
        }

        // Compute local 1-ring directional normal curvature kappa for anti-caustic thickness compression on single-sheet sleeves
        if (cm.is_sleeve) {
            cm.sim_kappa.resize(cm.sim_vcount);
            const auto* sn = cm.sim_nrm.data();
            for (std::uint32_t s = 0; s < cm.sim_vcount; ++s) {
                float k_max = 0.0f;
                for (const auto nb : cm.sim_adj[s]) {
                    const auto  dp_v = pos[nb] - pos[s];
                    const float d2   = math::dot(dp_v, dp_v);
                    if (d2 > 1e-6f) {
                        const float kn = std::abs(math::dot(sn[nb] - sn[s], dp_v)) / d2;
                        k_max          = std::max(k_max, kn);
                    }
                }
                cm.sim_kappa[s] = k_max;
            }
        }
    }
}

void YachiyoClothSim::ApplyAerodynamicDrag(ClothMesh& cm, float dt_sub) {
    // True Area-Cancelled Anisotropic Silk-in-Air Aerodynamics:
    //   Mass m = rho_silk * A; Drag F_n = -(0.5 * rho_air * Cd * |vn| + c_stokes) * A * vn
    //   -> Area A cancels out of acceleration a_n = F_n / m!
    //   For lightweight Japanese silk (rho_silk ~ 50 g/m^2, rho_air = 1.225, Cd ~ 1.2):
    //     k_quad = (rho_air * Cd) / (2 * rho_silk) ~ 15.0 m^-1
    //   Exact per-vertex exponential decay on normal vs tangential velocity components:
    //     - Normal: strong air cushion (wide sleeves billow crisply AND stop dead with ZERO jelly bounce!)
    //     - Tangential: low air drag (crisp snappy gravity fall along fabric plane, never feels underwater!)
    const float k_quad = cm.is_sleeve ? 15.0f : 12.0f;
    const float k_lin  = cm.is_sleeve ? 6.8f  : 4.5f;
    const float k_tan  = cm.is_sleeve ? 1.75f : 1.60f;
    const float damp_t = std::exp(-k_tan * dt_sub);

    // Accumulate live area-weighted vertex normals for accurate anisotropic decomposition
    std::fill(cm.sim_nrm.begin(), cm.sim_nrm.end(), math::vec3f{0.0f, 0.0f, 0.0f});
    const auto* pos  = cm.pos.data();
    auto*       nrm  = cm.sim_nrm.data();
    const auto* tri  = cm.sim_tris.data();
    const std::size_t ntri = cm.sim_tris.size() / 3;
    for (std::size_t t = 0; t < ntri; ++t) {
        const auto a  = tri[t * 3 + 0];
        const auto b  = tri[t * 3 + 1];
        const auto c  = tri[t * 3 + 2];
        const auto fn = math::cross(pos[b] - pos[a], pos[c] - pos[a]);
        nrm[a] += fn;
        nrm[b] += fn;
        nrm[c] += fn;
    }

    auto* vel = cm.vel.data();
    for (const auto s : cm.dynamic_indices) {
        const float nl = nrm[s].norm();
        if (nl < 1e-7f) {
            vel[s] *= damp_t;
            continue;
        }
        const auto  n      = nrm[s] / nl;
        const auto  v      = vel[s];
        const float vn     = math::dot(v, n);
        const auto  v_tan  = v - n * vn;
        const float damp_n = std::exp(-(k_quad * std::abs(vn) + k_lin) * dt_sub);
        vel[s]             = v_tan * damp_t + n * (vn * damp_n);
    }
}

void YachiyoClothSim::SolveDihedralConstraints(ClothMesh& cm, float inv_dt2, float rayleigh_gamma, bool reverse_sweep) {
    // Exact Bridson (2003) / Macklin XPBD Signed Dihedral Angle Bending with Rayleigh angular damping:
    //   - 100% orthogonal to in-plane stretch (zero rubbery stretch-bend coupling!)
    //   - Zero singularity at flat theta=0 (uses analytical triangle-area gradients, never divides by sin(theta)!)
    //   - Preserves exact bind-pose pleat angles theta_0 on skirt & orthotropic bamboo-scroll stiffness on sleeves!
    auto*       pos  = cm.pos.data();
    const auto* prev = cm.prev_pos.data();
    const auto* invm = cm.inv_mass.data();

    const std::size_t n = cm.interior_edges.size();
    for (std::size_t idx = 0; idx < n; ++idx) {
        auto& ie = cm.interior_edges[reverse_sweep ? (n - 1u - idx) : idx];
        const float w1 = invm[ie.a];
        const float w2 = invm[ie.b];
        const float w3 = invm[ie.opp0];
        const float w4 = invm[ie.opp1];
        if (w1 + w2 + w3 + w4 <= 0.0f) continue;

        auto& p1 = pos[ie.a];
        auto& p2 = pos[ie.b];
        auto& p3 = pos[ie.opp0];
        auto& p4 = pos[ie.opp1];

        const auto  e  = p2 - p1;
        const float e2 = math::dot(e, e);
        if (e2 < 1.6e-5f) continue;  // skip < 4mm degenerate edges
        const float el = std::sqrt(e2);

        const auto  n1 = math::cross(e, p3 - p1);
        const auto  n2 = math::cross(p4 - p1, e);
        const float a1 = n1.norm();
        const float a2 = n2.norm();
        if (a1 < 2.0e-5f || a2 < 2.0e-5f) continue;

        const float h13 = math::dot(p3 - p1, e) / e2;
        const float h14 = math::dot(p4 - p1, e) / e2;
        if (std::abs(h13) > 2.2f || std::abs(h14) > 2.2f) continue;  // skip extreme obtuse slivers

        const auto  u1   = n1 / a1;
        const auto  u2   = n2 / a2;
        const float c_th = std::clamp(math::dot(u1, u2), -1.0f, 1.0f);
        const float s_th = math::dot(math::cross(u1, u2), e / el);
        const float th   = std::atan2(s_th, c_th);

        float C = th - ie.bind_dihedral;
        if (C > std::numbers::pi_v<float>) C -= 2.0f * std::numbers::pi_v<float>;
        else if (C < -std::numbers::pi_v<float>) C += 2.0f * std::numbers::pi_v<float>;

        // Exact analytical gradients (100% zero-sum & zero-torque momentum conserving!)
        const float k1  = el / a1;
        const float k2  = el / a2;
        const float h23 = 1.0f - h13;
        const float h24 = 1.0f - h14;

        const auto g3 = u1 * (-k1);
        const auto g4 = u2 * (-k2);
        const auto g1 = u1 * (h23 * k1) + u2 * (h24 * k2);
        const auto g2 = u1 * (h13 * k1) + u2 * (h14 * k2);

        const float S = w1 * math::dot(g1, g1) + w2 * math::dot(g2, g2) +
                        w3 * math::dot(g3, g3) + w4 * math::dot(g4, g4);
        if (S < 1e-9f) continue;

        const float dth = math::dot(g1, p1 - prev[ie.a]) + math::dot(g2, p2 - prev[ie.b]) +
                          math::dot(g3, p3 - prev[ie.opp0]) + math::dot(g4, p4 - prev[ie.opp1]);
        const float alpha = ie.compliance * inv_dt2;
        const float dlam  = (-C - alpha * ie.lambda - rayleigh_gamma * dth) /
                            ((1.0f + rayleigh_gamma) * S + alpha);
        ie.lambda += dlam;
        if (w1 > 0.0f) p1 += g1 * (w1 * dlam);
        if (w2 > 0.0f) p2 += g2 * (w2 * dlam);
        if (w3 > 0.0f) p3 += g3 * (w3 * dlam);
        if (w4 > 0.0f) p4 += g4 * (w4 * dlam);
    }
}

void YachiyoClothSim::SolveSleevePouchConstraints(ClothMesh& cm, float relax) {
    if (cm.pouch_pairs.empty()) return;

    // Velocity-Free Inelastic Front <-> Back Sleeve Pouch Stabilization:
    //   - Uses live smoothed normals so separation direction (nf - nb) stays exact in any 3D arm orientation!
    //   - Strictly capped displacement + inelastic relative-velocity cancellation -> 0% Nyquist ping-pong!
    std::fill(cm.sim_nrm.begin(), cm.sim_nrm.end(), math::vec3f{0.0f, 0.0f, 0.0f});
    const auto* pos  = cm.pos.data();
    auto*       nrm  = cm.sim_nrm.data();
    const auto* tri  = cm.sim_tris.data();
    const std::size_t ntri = cm.sim_tris.size() / 3;
    for (std::size_t t = 0; t < ntri; ++t) {
        const auto a  = tri[t * 3 + 0];
        const auto b  = tri[t * 3 + 1];
        const auto c  = tri[t * 3 + 2];
        const auto fn = math::cross(pos[b] - pos[a], pos[c] - pos[a]);
        nrm[a] += fn;
        nrm[b] += fn;
        nrm[c] += fn;
    }

    auto*       mpos = cm.pos.data();
    auto*       mvel = cm.vel.data();
    const auto* invm = cm.inv_mass.data();
    for (const auto& pp : cm.pouch_pairs) {
        const float wf   = invm[pp.front_idx];
        const float wb   = invm[pp.back_idx];
        const float wsum = wf + wb;
        if (wsum <= 0.0f) continue;

        auto& pf = mpos[pp.front_idx];
        auto& pb = mpos[pp.back_idx];
        auto& vf = mvel[pp.front_idx];
        auto& vb = mvel[pp.back_idx];

        const float lf = nrm[pp.front_idx].norm();
        const float lb = nrm[pp.back_idx].norm();
        auto        ns = (lf > 1e-7f ? (nrm[pp.front_idx] / lf) : math::vec3f(0.0f, 0.0f, 1.0f)) -
                         (lb > 1e-7f ? (nrm[pp.back_idx] / lb) : math::vec3f(0.0f, 0.0f, -1.0f));
        const float lns = ns.norm();
        if (lns > 1e-5f) {
            ns /= lns;
            const float h = math::dot(pf - pb, ns);
            if (h < pp.min_dist) {
                // Strictly 1-to-1 gentle unilateral anti-crossing guard (cohesion handled smoothly inside XPBD solver!)
                const float push = std::min((pp.min_dist - h) * relax, 0.0012f);
                if (wf > 0.0f) pf += ns * (push * (wf / wsum));
                if (wb > 0.0f) pb -= ns * (push * (wb / wsum));
                const float vn = math::dot(vf - vb, ns);
                if (vn < 0.0f) {
                    if (wf > 0.0f) vf -= ns * (vn * (wf / wsum));
                    if (wb > 0.0f) vb += ns * (vn * (wb / wsum));
                }
            }
        }
    }
}

void YachiyoClothSim::Reset(const YachiyoRigAsset& rig) {
    if (!m_Initialized) return;
    GatherBodyColliders(rig, m_CurrColliders);
    m_PrevColliders = m_CurrColliders;
    m_SubColliders  = m_CurrColliders;
    m_SleeveColliders.clear();
    m_SkirtColliders.clear();
    for (const auto& col : m_SubColliders) {
        if (col.layer_mask & 1u) m_SleeveColliders.push_back(col);
        if (col.layer_mask & 2u) m_SkirtColliders.push_back(col);
    }

    for (auto& cm : m_Meshes) {
        ComputeKinematicTargets(rig, cm, false);
        cm.pos      = cm.skin_pos_curr;
        cm.prev_pos = cm.pos;
        cm.vel.assign(cm.sim_vcount, {0.0f, 0.0f, 0.0f});
    }

    // 260-step two-phase offline static-equilibrium settle @ 240Hz (~1.08s):
    //   - Phase 1 (0..199, damp=0.965, v_term~1.1m/s): drops even overhead raised-arm sleeves (clip 21) full 60cm into equilibrium!
    //   - Phase 2 (200..259, damp=0.80): kills all residual swing velocity dead before Frame 0!
    constexpr float   kEqDt     = 1.0f / 240.0f;
    constexpr float   kEqInvDt2 = 1.0f / (kEqDt * kEqDt);
    const math::vec3f gravity{0.0f, -9.81f, 0.0f};

    for (int it = 0; it < 260; ++it) {
        const float vel_damp = (it < 200) ? 0.965f : 0.80f;
        for (auto& cm : m_Meshes) {
            const float g_scale = cm.is_sleeve ? 1.0f : 0.85f;
            for (const auto s : cm.dynamic_indices) {
                cm.prev_pos[s] = cm.pos[s];
                cm.vel[s]      = (cm.vel[s] + gravity * (g_scale * kEqDt)) * vel_damp;
                cm.pos[s]     += cm.vel[s] * kEqDt;
            }
            for (auto& c : cm.stretch_constraints) c.lambda = 0.0f;
            for (auto& c : cm.pouch_constraints) c.lambda = 0.0f;
            for (auto& ie : cm.interior_edges) ie.lambda = 0.0f;
            const int pre_stretch = cm.is_sleeve ? 6 : 4;
            for (int si = 0; si < pre_stretch; ++si) {
                SolveDistanceConstraints(cm, cm.stretch_constraints, kEqInvDt2, 0.0f, true, (si & 1) != 0);
            }
            if (!cm.bend_constraints.empty()) {
                SolveUnilateralStretch(cm, cm.bend_constraints, false);
                SolveUnilateralStretch(cm, cm.bend_constraints, true);
            }
            if (!cm.pouch_constraints.empty()) {
                SolveDistanceConstraints(cm, cm.pouch_constraints, kEqInvDt2, 0.35f, false, false);
                SolveDistanceConstraints(cm, cm.pouch_constraints, kEqInvDt2, 0.35f, false, true);
            }
            if (cm.is_sleeve) {
                SolveDistanceConstraints(cm, cm.stretch_constraints, kEqInvDt2, 0.0f, true, false);
                SolveDistanceConstraints(cm, cm.stretch_constraints, kEqInvDt2, 0.0f, true, true);
            }
            if (cm.is_sleeve) {
                SolveDihedralConstraints(cm, kEqInvDt2, 0.60f, false);
                SolveDihedralConstraints(cm, kEqInvDt2, 0.60f, true);
            } else {
                SolveDihedralConstraints(cm, kEqInvDt2, 0.40f, false);
            }
            for (const auto s : cm.dynamic_indices) {
                const float comp = cm.anim_compliance[s];
                if (comp > 0.0f) {
                    const auto  r_star = cm.pos[s] - cm.skin_pos_curr[s];
                    const float w0_sq  = cm.inv_mass[s] / comp;
                    auto        r_next = r_star / (1.0f + w0_sq * kEqDt * kEqDt);
                    const float rlen   = r_next.norm();
                    if (rlen > cm.max_deviation[s]) r_next *= (cm.max_deviation[s] / rlen);
                    cm.pos[s] = cm.skin_pos_curr[s] + r_next;
                }
            }
            if (!cm.is_sleeve) {
                for (const auto& t : cm.lra_tethers) {
                    const auto& pa       = cm.pos[t.anchor];
                    auto&       pp       = cm.pos[t.particle];
                    const float skin_len = (cm.skin_pos_curr[t.particle] - cm.skin_pos_curr[t.anchor]).norm();
                    const float lim      = std::max(t.max_len * 1.10f, skin_len * 1.12f);
                    const auto  diff     = pp - pa;
                    const float d2       = math::dot(diff, diff);
                    if (d2 > lim * lim) pp = pa + diff * (lim / std::sqrt(d2));
                }
            }
            for (const auto s : cm.dynamic_indices) {
                auto        v   = (cm.pos[s] - cm.prev_pos[s]) / kEqDt;
                const float spd = v.norm();
                if (spd > 3.0f) v *= (3.0f / spd);
                cm.vel[s] = v;
            }
        }
        if ((it + 1) % 4 == 0 || it == 259) {
            for (auto& cm : m_Meshes) {
                if (cm.is_sleeve) SolveSleevePouchConstraints(cm, 0.30f);
            }
            SolveClothToCloth(0.65f);
        }
        for (auto& cm : m_Meshes) {
            const float p_rad = cm.is_sleeve ? 0.020f : 0.014f;
            const auto& cols  = cm.is_sleeve ? m_SleeveColliders : m_SkirtColliders;
            for (const auto s : cm.dynamic_indices) {
                for (const auto& col : cols) {
                    yachiyo_cloth_detail::ResolveParticleCollider(
                        cm.pos[s], cm.vel[s], p_rad, col.shape_type, col.inside_bounds,
                        col.radius, col.p0, col.p1, 0.70f, 0.30f);
                }
            }
        }
    }

    for (auto& cm : m_Meshes) {
        cm.prev_pos = cm.pos;
        cm.vel.assign(cm.sim_vcount, {0.0f, 0.0f, 0.0f});
        UpdateProxyNormals(cm);
        DeformCageAndUpload(cm);
    }
}

void YachiyoClothSim::SolveDistanceConstraints(ClothMesh& cm, std::vector<DistConstraint>& list,
                                               float inv_dt2, float rayleigh_gamma, bool blend_seam_rest, bool reverse_sweep) {
    auto*       pos  = cm.pos.data();
    const auto* prev = cm.prev_pos.data();
    const auto* skin = cm.skin_pos_curr.data();
    const auto* mask = cm.sim_mask.data();
    const auto* invm = cm.inv_mass.data();
    const std::size_t n = list.size();
    for (std::size_t idx = 0; idx < n; ++idx) {
        auto& c = list[reverse_sweep ? (n - 1u - idx) : idx];
        const float wi   = invm[c.i];
        const float wj   = invm[c.j];
        const float wsum = wi + wj;
        if (wsum <= 0.0f) continue;

        auto&       pi   = pos[c.i];
        auto&       pj   = pos[c.j];
        const auto  diff = pi - pj;
        const float len2 = math::dot(diff, diff);
        if (len2 < 1e-12f) continue;
        const float len   = std::sqrt(len2);
        const float inv_l = 1.0f / len;

        // Pose-consistent rest length ONLY on stretch edges immediately bordering the pinned arm/waist seam:
        // Never applied to bend constraints or free hanging fabric!
        float eff_rest = c.rest_len;
        if (blend_seam_rest) {
            const float avg_m = 0.5f * (mask[c.i] + mask[c.j]);
            if (avg_m < 0.45f) {
                const float skin_len = (skin[c.i] - skin[c.j]).norm();
                const float clamped  = std::clamp(skin_len, c.rest_len * 0.76f, c.rest_len * 1.26f);
                const float blend    = std::clamp((0.45f - avg_m) / 0.35f, 0.0f, 1.0f);
                eff_rest             = c.rest_len * (1.0f - blend) + clamped * blend;
            }
        }

        const float C      = len - eff_rest;
        const float alpha  = c.compliance * inv_dt2;
        // XPBD Rayleigh damping (Macklin et al. 2016 Eq. 18): damps ONLY relative constraint oscillation!
        const auto  rel_dp = (pi - prev[c.i]) - (pj - prev[c.j]);
        const float v_rel  = math::dot(diff, rel_dp) * inv_l;
        const float dlam   = (-C - alpha * c.lambda - rayleigh_gamma * v_rel) /
                             ((1.0f + rayleigh_gamma) * wsum + alpha);
        c.lambda += dlam;
        const auto corr = diff * (dlam * inv_l);
        if (wi > 0.0f) pi += corr * wi;
        if (wj > 0.0f) pj -= corr * wj;
    }
}

void YachiyoClothSim::SolveUnilateralStretch(ClothMesh& cm, const std::vector<DistConstraint>& list, bool reverse_sweep) {
    auto*       pos  = cm.pos.data();
    const auto* invm = cm.inv_mass.data();
    const std::size_t n = list.size();
    for (std::size_t idx = 0; idx < n; ++idx) {
        const auto& c    = list[reverse_sweep ? (n - 1u - idx) : idx];
        const float wi   = invm[c.i];
        const float wj   = invm[c.j];
        const float wsum = wi + wj;
        if (wsum <= 0.0f) continue;

        auto&       pi   = pos[c.i];
        auto&       pj   = pos[c.j];
        const auto  diff = pi - pj;
        const float len2 = math::dot(diff, diff);
        if (len2 <= c.rest_len * c.rest_len) continue;  // Strictly tension-only: 0% resistance to silk folding!
        const float len  = std::sqrt(len2);
        const auto  corr = diff * ((len - c.rest_len) / (len * wsum));
        if (wi > 0.0f) pi -= corr * wi;
        if (wj > 0.0f) pj += corr * wj;
    }
}

void YachiyoClothSim::SolveClothToCloth(float relax) {
    if (m_Meshes.size() < 2) return;

    ClothMesh* sleeve = nullptr;
    ClothMesh* skirt  = nullptr;
    for (auto& cm : m_Meshes) {
        if (cm.is_sleeve) sleeve = &cm;
        else skirt = &cm;
    }
    if (!sleeve || !skirt) return;

    // Recompute smoothed outward surface normals on skirt before signed-normal collision
    UpdateProxyNormals(*skirt);

    // 1. Build 3D Spatial Hash with ONLY Skirt OuterProxy particles (tag=1)
    m_Hash.cell_size = 0.052f;
    m_Hash.Clear(skirt->sim_vcount);
    for (std::uint32_t s = 0; s < skirt->sim_vcount; ++s) {
        m_Hash.Insert(skirt->pos[s], 1u, s);
    }

    // 2. Skirt Multi-Layer Smooth Weighted Contact Plane:
    // Uses normalized inverse-distance weights (C1-smooth across neighbors, zero hash-switching pops!)
    // + mask-ramped clearance so layers sewn together near the waist (mask < 0.7) NEVER fight the waist seam!
    constexpr float kLayerRadius  = 0.032f;
    constexpr float kLayerRadius2 = kLayerRadius * kLayerRadius;
    const auto      num_isl       = skirt->num_islands;

    for (const auto si : skirt->c2c_outer_indices) {
        const float mask = skirt->sim_mask[si];
        // Layers are sewn tightly near the waist; ramp clearance smoothly from 2mm to 6.5mm down the skirt
        const float layer_dist = 0.002f + 0.0045f * mask * mask;
        auto&       ps         = skirt->pos[si];
        const auto& ns         = skirt->sim_nrm[si];
        const auto  ia         = skirt->sim_island_id[si];
        const auto  cx         = static_cast<std::int32_t>(std::floor(ps.x / m_Hash.cell_size));
        const auto  cy         = static_cast<std::int32_t>(std::floor(ps.y / m_Hash.cell_size));
        const auto  cz         = static_cast<std::int32_t>(std::floor(ps.z / m_Hash.cell_size));

        math::vec3f avg_p{0.0f, 0.0f, 0.0f};
        math::vec3f avg_n{0.0f, 0.0f, 0.0f};
        float       w_tot = 0.0f;

        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dz = -1; dz <= 1; ++dz) {
                    const auto b = m_Hash.HashCoord(cx + dx, cy + dy, cz + dz);
                    for (std::uint32_t e = m_Hash.head[b]; e != 0xFFFFFFFFu; e = m_Hash.next[e]) {
                        const auto pj = m_Hash.part_id[e];
                        const auto ib = skirt->sim_island_id[pj];
                        if (ia == ib || !skirt->island_outside_matrix[static_cast<std::size_t>(ia) * num_isl + ib]) continue;
                        if (math::dot(ns, skirt->sim_nrm[pj]) < 0.30f) continue;
                        const auto  diff = ps - skirt->pos[pj];
                        const float d2   = math::dot(diff, diff);
                        if (d2 < kLayerRadius2) {
                            const float d = std::sqrt(d2);
                            const float t = 1.0f - d / kLayerRadius;
                            const float w = t * t;
                            avg_p += skirt->pos[pj] * w;
                            avg_n += skirt->sim_nrm[pj] * w;
                            w_tot += w;
                        }
                    }
                }
            }
        }

        if (w_tot > 1e-6f) {
            const auto  pk = avg_p / w_tot;
            const float nl = avg_n.norm();
            if (nl > 1e-5f) {
                const auto  nk = avg_n / nl;
                const float h  = math::dot(ps - pk, nk);
                if (h < layer_dist && h > -0.045f) {
                    const float pen = std::min(layer_dist - h, 0.008f) * (relax * 0.50f);
                    ps += nk * pen;
                    // Strictly inelastic velocity projection (zero rebound energy injection!)
                    auto&       vs = skirt->vel[si];
                    const float vn = math::dot(vs, nk);
                    if (vn < 0.0f) vs -= nk * vn;
                }
            }
        }
    }

    // 3. Sleeve <-> Live Skirt Smooth Gaussian-Weighted Signed-Normal Contact Plane!
    // Normalized weighted average eliminates single-neighbor switching pops & never traps sleeves inside skirt!
    constexpr float kSleeveRadius    = 0.052f;
    constexpr float kSleeveRadius2   = kSleeveRadius * kSleeveRadius;
    constexpr float kSleeveSkirtDist = 0.032f;
    constexpr float kClothFriction   = 0.22f;

    for (const auto si : sleeve->dynamic_indices) {
        auto&      ps = sleeve->pos[si];
        const auto cx = static_cast<std::int32_t>(std::floor(ps.x / m_Hash.cell_size));
        const auto cy = static_cast<std::int32_t>(std::floor(ps.y / m_Hash.cell_size));
        const auto cz = static_cast<std::int32_t>(std::floor(ps.z / m_Hash.cell_size));

        math::vec3f avg_p{0.0f, 0.0f, 0.0f};
        math::vec3f avg_n{0.0f, 0.0f, 0.0f};
        math::vec3f avg_v{0.0f, 0.0f, 0.0f};
        float       w_tot = 0.0f;

        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dz = -1; dz <= 1; ++dz) {
                    const auto b = m_Hash.HashCoord(cx + dx, cy + dy, cz + dz);
                    for (std::uint32_t e = m_Hash.head[b]; e != 0xFFFFFFFFu; e = m_Hash.next[e]) {
                        const auto  pj   = m_Hash.part_id[e];
                        const auto  diff = ps - skirt->pos[pj];
                        const float d2   = math::dot(diff, diff);
                        if (d2 < kSleeveRadius2) {
                            const float d = std::sqrt(d2);
                            const float t = 1.0f - d / kSleeveRadius;
                            const float w = t * t;
                            avg_p += skirt->pos[pj] * w;
                            avg_n += skirt->sim_nrm[pj] * w;
                            avg_v += skirt->vel[pj] * w;
                            w_tot += w;
                        }
                    }
                }
            }
        }

        if (w_tot > 1e-6f) {
            const auto  pk = avg_p / w_tot;
            const float nl = avg_n.norm();
            if (nl > 1e-5f) {
                const auto  nk = avg_n / nl;
                const auto  vk = avg_v / w_tot;
                const float h  = math::dot(ps - pk, nk);
                if (h < kSleeveSkirtDist && h > -0.065f) {
                    const float pen = std::min(kSleeveSkirtDist - h, 0.0028f) * relax;
                    ps += nk * pen;
                    // Strictly inelastic relative velocity projection + tangential cloth friction
                    auto&       vs   = sleeve->vel[si];
                    const auto  vrel = vs - vk;
                    const float vn   = math::dot(vrel, nk);
                    if (vn < 0.0f) vs -= nk * vn;
                    const auto vt = vrel - nk * math::dot(vrel, nk);
                    vs -= vt * (kClothFriction * relax);
                }
            }
        }
    }
}

void YachiyoClothSim::Step(const YachiyoRigAsset& rig, float dt) {
    if (!m_Initialized) return;
    const float clamped_dt = std::clamp(dt, 0.0f, 1.0f / 20.0f);
    if (clamped_dt <= 1e-5f) return;

    m_PrevColliders = m_CurrColliders;
    GatherBodyColliders(rig, m_CurrColliders);
    m_SubColliders.resize(m_CurrColliders.size());

    for (auto& cm : m_Meshes) {
        ComputeKinematicTargets(rig, cm, true);
    }

    // Offline High-Quality 600Hz Substepping (20 substeps @ 30fps, dt_sub = 1/600s):
    // Film-grade inextensibility + exact signed dihedral bending + zero jelly rebound!
    const int         kSubsteps = std::clamp(static_cast<int>(std::ceil(clamped_dt * 600.0f)), 8, 20);
    const float       dt_sub    = clamped_dt / static_cast<float>(kSubsteps);
    const float       inv_dt2   = 1.0f / (dt_sub * dt_sub);
    const math::vec3f gravity{0.0f, -9.81f, 0.0f};

    const auto record_stage = [&](std::size_t mi, std::size_t k, const std::vector<math::vec3f>& before) {
        if (!m_CollectStats) return;
        const auto& cm = m_Meshes[mi];
        auto&       st = m_JitterStats[mi];
        for (const auto s : cm.dynamic_indices) {
            const float d_mm = (cm.pos[s] - before[s]).norm() * 1000.0f;
            st.stage_sum2[k] += static_cast<double>(d_mm) * d_mm;
            st.stage_cnt[k]  += 1u;
            st.stage_max[k]   = std::max(st.stage_max[k], d_mm);
            st.v_stage_sum[s][k] += d_mm;
        }
    };

    std::size_t sleeve_mi = 0, skirt_mi = 1;
    for (std::size_t i = 0; i < m_Meshes.size(); ++i) {
        if (m_Meshes[i].is_sleeve) sleeve_mi = i;
        else skirt_mi = i;
    }

    for (int sub = 0; sub < kSubsteps; ++sub) {
        const float alpha_t   = static_cast<float>(sub + 1) / static_cast<float>(kSubsteps);
        const float col_relax = 0.45f;

        m_SleeveColliders.clear();
        m_SkirtColliders.clear();
        for (std::size_t ci = 0; ci < m_CurrColliders.size(); ++ci) {
            const auto& c0 = m_PrevColliders[ci];
            const auto& c1 = m_CurrColliders[ci];
            auto&       cs = m_SubColliders[ci];
            cs.shape_type    = c1.shape_type;
            cs.inside_bounds = c1.inside_bounds;
            cs.layer_mask    = c1.layer_mask;
            cs.radius        = c1.radius;
            cs.p0            = c0.p0 * (1.0f - alpha_t) + c1.p0 * alpha_t;
            cs.p1            = c0.p1 * (1.0f - alpha_t) + c1.p1 * alpha_t;
            if (cs.shape_type == 2) {
                const float nl = cs.p1.norm();
                if (nl > 1e-5f) cs.p1 /= nl;
            }
            if (cs.layer_mask & 1u) m_SleeveColliders.push_back(cs);
            if (cs.layer_mask & 2u) m_SkirtColliders.push_back(cs);
        }

        for (std::size_t mi = 0; mi < m_Meshes.size(); ++mi) {
            auto& cm = m_Meshes[mi];
            // (a) Anisotropic silk-in-air aerodynamics (normal air cushion + low tangential drag) + pure gravity!
            ApplyAerodynamicDrag(cm, dt_sub);
            const float g_scale = cm.is_sleeve ? 1.0f : 0.85f;

            for (std::uint32_t s = 0; s < cm.sim_vcount; ++s) {
                if (cm.inv_mass[s] == 0.0f) {
                    const auto kp  = cm.skin_pos_prev[s] * (1.0f - alpha_t) + cm.skin_pos_curr[s] * alpha_t;
                    cm.prev_pos[s] = cm.pos[s];
                    cm.pos[s]      = kp;
                    cm.vel[s]      = {0.0f, 0.0f, 0.0f};
                } else {
                    cm.prev_pos[s] = cm.pos[s];
                    cm.vel[s]     += gravity * (g_scale * dt_sub);
                    cm.pos[s]     += cm.vel[s] * dt_sub;
                }
            }

            // (b) Multi-iteration zero-compliance inextensible stretch + bamboo-scroll orthotropic bending!
            for (auto& c : cm.stretch_constraints) c.lambda = 0.0f;
            for (auto& c : cm.pouch_constraints) c.lambda = 0.0f;
            for (auto& ie : cm.interior_edges) ie.lambda = 0.0f;

            std::vector<math::vec3f> snap;
            if (m_CollectStats) snap = cm.pos;
            const int pre_stretch = cm.is_sleeve ? 6 : 4;
            for (int si = 0; si < pre_stretch; ++si) {
                SolveDistanceConstraints(cm, cm.stretch_constraints, inv_dt2, 0.0f, true, (si & 1) != 0);
            }
            if (!cm.bend_constraints.empty()) {
                SolveUnilateralStretch(cm, cm.bend_constraints, false);
                SolveUnilateralStretch(cm, cm.bend_constraints, true);
            }
            if (!cm.pouch_constraints.empty()) {
                SolveDistanceConstraints(cm, cm.pouch_constraints, inv_dt2, 0.45f, false, false);
                SolveDistanceConstraints(cm, cm.pouch_constraints, inv_dt2, 0.45f, false, true);
            }
            if (cm.is_sleeve) {
                SolveDistanceConstraints(cm, cm.stretch_constraints, inv_dt2, 0.0f, true, false);
                SolveDistanceConstraints(cm, cm.stretch_constraints, inv_dt2, 0.0f, true, true);
            }
            record_stage(mi, 0, snap);

            if (m_CollectStats) snap = cm.pos;
            if (cm.is_sleeve) {
                SolveDihedralConstraints(cm, inv_dt2, 0.60f, false);
                SolveDihedralConstraints(cm, inv_dt2, 0.60f, true);
            } else {
                SolveDihedralConstraints(cm, inv_dt2, 0.40f, false);
            }
            record_stage(mi, 1, snap);

            // (c) Strictly overdamped AnimDrive (0% jelly overshoot! Disabled on free hanging sleeve mask >= 0.45!)
            if (m_CollectStats) snap = cm.pos;
            const float prev_alpha_t = static_cast<float>(sub) / static_cast<float>(kSubsteps);
            const float kZeta        = cm.is_sleeve ? 1.25f : 1.35f;
            for (const auto s : cm.dynamic_indices) {
                const float comp = cm.anim_compliance[s];
                if (comp <= 0.0f) continue;  // Pure Newtonian gravity + inextensible weave + air drag on free silk!
                const auto  kp_prev = cm.skin_pos_prev[s] * (1.0f - prev_alpha_t) + cm.skin_pos_curr[s] * prev_alpha_t;
                const auto  kp_curr = cm.skin_pos_prev[s] * (1.0f - alpha_t) + cm.skin_pos_curr[s] * alpha_t;
                const auto  r_prev  = cm.prev_pos[s] - kp_prev;
                const auto  r_star  = cm.pos[s] - kp_curr;
                const float w0_sq   = cm.inv_mass[s] / comp;
                const float w0      = std::sqrt(w0_sq);
                const float damp_dt = 2.0f * kZeta * w0 * dt_sub;
                const float stiff_dt2 = w0_sq * dt_sub * dt_sub;
                auto        r_next  = (r_star + r_prev * damp_dt) / (1.0f + damp_dt + stiff_dt2);
                const float rlen    = r_next.norm();
                if (rlen > cm.max_deviation[s]) {
                    r_next *= (cm.max_deviation[s] / rlen);
                }
                cm.pos[s] = kp_curr + r_next;
            }
            record_stage(mi, 3, snap);

            // (d) Safety Long-Range Attachment (LRA) geodesic tethers (skirt only; sleeves use 120-pass inextensible stretch!)
            if (m_CollectStats) snap = cm.pos;
            if (!cm.is_sleeve) {
                for (const auto& t : cm.lra_tethers) {
                    const auto& pa       = cm.pos[t.anchor];
                    auto&       pp       = cm.pos[t.particle];
                    const float skin_len = (cm.skin_pos_curr[t.particle] - cm.skin_pos_curr[t.anchor]).norm();
                    const float lim      = std::max(t.max_len * 1.10f, skin_len * 1.12f);
                    const auto  diff     = pp - pa;
                    const float d2       = math::dot(diff, diff);
                    if (d2 > lim * lim) {
                        pp = pa + diff * (lim / std::sqrt(d2));
                    }
                }
            }
            record_stage(mi, 4, snap);

            // (e) Compute XPBD velocity strictly from internal cloth forces BEFORE collision stabilization!
            for (const auto s : cm.dynamic_indices) {
                auto        v   = (cm.pos[s] - cm.prev_pos[s]) / dt_sub;
                const float spd = v.norm();
                if (spd > 6.0f) v *= (6.0f / spd);
                cm.vel[s] = v;
            }
        }

        // (f) Velocity-Free Inelastic Sleeve Pouch (every 2nd + final substep) + Cloth-to-Cloth (every 4th + final)
        if ((sub + 1) % 2 == 0 || sub + 1 == kSubsteps) {
            if (sleeve_mi < m_Meshes.size() && m_Meshes[sleeve_mi].is_sleeve) {
                std::vector<math::vec3f> snap_p;
                if (m_CollectStats) snap_p = m_Meshes[sleeve_mi].pos;
                SolveSleevePouchConstraints(m_Meshes[sleeve_mi], 0.25f);
                record_stage(sleeve_mi, 2, snap_p);
            }
        }
        if ((sub + 1) % 4 == 0 || sub + 1 == kSubsteps) {
            std::vector<math::vec3f> snap_slv, snap_skt;
            if (m_CollectStats && m_Meshes.size() >= 2) {
                snap_slv = m_Meshes[sleeve_mi].pos;
                snap_skt = m_Meshes[skirt_mi].pos;
            }
            SolveClothToCloth(col_relax);
            if (m_CollectStats && m_Meshes.size() >= 2) {
                record_stage(skirt_mi, 5, snap_skt);
                record_stage(sleeve_mi, 6, snap_slv);
            }
        }

        // (g) Velocity-Free Inelastic Body Capsule/Sphere Collision Stabilization (pre-split per layer!)
        for (std::size_t mi = 0; mi < m_Meshes.size(); ++mi) {
            auto& cm = m_Meshes[mi];
            std::vector<math::vec3f> snap;
            if (m_CollectStats) snap = cm.pos;
            const float p_rad = cm.is_sleeve ? 0.020f : 0.014f;
            const auto& cols  = cm.is_sleeve ? m_SleeveColliders : m_SkirtColliders;
            for (const auto s : cm.dynamic_indices) {
                for (const auto& col : cols) {
                    yachiyo_cloth_detail::ResolveParticleCollider(
                        cm.pos[s], cm.vel[s], p_rad, col.shape_type, col.inside_bounds,
                        col.radius, col.p0, col.p1, col_relax, 0.28f);
                }
            }
            record_stage(mi, 7, snap);
        }
    }

    // Recompute smoothed outer normals, deform solidify inner linings, & upload to GPU!
    for (auto& cm : m_Meshes) {
        UpdateProxyNormals(cm);
        DeformCageAndUpload(cm);
    }

    if (m_CollectStats) {
        RecordJitterTelemetry();
    }
}

void YachiyoClothSim::RecordJitterTelemetry() {
    ++m_StatFrames;
    for (std::size_t mi = 0; mi < m_Meshes.size(); ++mi) {
        const auto& cm = m_Meshes[mi];
        auto&       st = m_JitterStats[mi];
        if (st.has_prev1 && st.has_prev2) {
            float f_max_skin = 0.0f, f_max_proxy = 0.0f, f_max_cage = 0.0f, f_max_nrm = 0.0f;
            std::uint32_t f_flips = 0;
            for (const auto s : cm.dynamic_indices) {
                const auto d2_p = (cm.pos[s] - st.prev1_pos[s] * 2.0f + st.prev2_pos[s]).norm() * 1000.0f;
                const auto d2_k = (cm.skin_pos_curr[s] - st.prev1_skin[s] * 2.0f + st.prev2_skin[s]).norm() * 1000.0f;
                const auto r0   = cm.pos[s] - cm.skin_pos_curr[s];
                const auto r1   = st.prev1_pos[s] - st.prev1_skin[s];
                const auto r2   = st.prev2_pos[s] - st.prev2_skin[s];
                const auto d2_r = (r0 - r1 * 2.0f + r2).norm() * 1000.0f;

                f_max_skin  = std::max(f_max_skin, d2_k);
                f_max_proxy = std::max(f_max_proxy, d2_r);

                st.all_d2_pos_mm.push_back(d2_p);
                st.all_d2_skin_mm.push_back(d2_k);
                st.all_d2_rel_mm.push_back(d2_r);
                st.v_d2_sum[s] += d2_r;

                // Nyquist velocity sign-flip check on relative displacement
                const auto dr_curr = r0 - r1;
                const auto dr_prev = r1 - r2;
                const float l0     = dr_curr.norm() * 1000.0f;
                const float l1     = dr_prev.norm() * 1000.0f;
                st.total_samples  += 1u;
                if (l0 > 1.5f && l1 > 1.5f) {
                    const float cos_t = math::dot(dr_curr, dr_prev) / ((l0 * l1) * 1e-6f);
                    if (cos_t < -0.5f) {
                        const float amp = std::min(l0, l1);
                        st.flip_events  += 1u;
                        st.flip_amp_sum += static_cast<double>(amp);
                        st.flip_amp_max  = std::max(st.flip_amp_max, amp);
                        st.v_flip_cnt[s] += 1u;
                        st.v_flip_sum[s] += amp;
                        ++f_flips;
                    }
                }

                // Normal angular 2nd-diff (degrees)
                const auto dn1 = cm.sim_nrm[s] - st.prev1_nrm[s];
                const auto dn2 = st.prev1_nrm[s] - st.prev2_nrm[s];
                const float dang_deg = (dn1 - dn2).norm() * (180.0f / std::numbers::pi_v<float>);
                f_max_nrm = std::max(f_max_nrm, dang_deg);
                st.all_dnrm_deg.push_back(dang_deg);
                st.v_dnrm_max[s] = std::max(st.v_dnrm_max[s], dang_deg);

                // Softness / Drape metrics on free fabric (mask > 0.5)
                if (cm.sim_mask[s] > 0.5f) {
                    st.all_drape_mm.push_back(r0.norm() * 1000.0f);
                    st.all_drop_y_mm.push_back(-r0.y * 1000.0f);
                }
                if (m_StatFrames >= 45 && cm.sim_mask[s] > 0.5f) {
                    st.late_vel_mm_s.push_back(l0 * 30.0f);
                    st.late_d2_rel_mm.push_back(d2_r);
                }
            }
            // Jelly diagnostics: free-fabric edge stretch strain (%) & non-sliver triangle area distortion (%)
            for (const auto& sc : cm.stretch_constraints) {
                const float avg_m = 0.5f * (cm.sim_mask[sc.i] + cm.sim_mask[sc.j]);
                if (sc.rest_len > 5.0e-3f && avg_m >= 0.45f) {
                    const float len = (cm.pos[sc.i] - cm.pos[sc.j]).norm();
                    st.all_edge_strain_pct.push_back(std::abs(len - sc.rest_len) / sc.rest_len * 100.0f);
                }
            }
            const std::size_t ntri = cm.sim_tri_bind_area.size();
            for (std::size_t t = 0; t < ntri; ++t) {
                const float ba = cm.sim_tri_bind_area[t];
                if (ba < 1.0e-4f) continue;  // skip < 1 cm^2 sub-mm UV slivers
                const auto a = cm.sim_tris[t * 3 + 0];
                const auto b = cm.sim_tris[t * 3 + 1];
                const auto c = cm.sim_tris[t * 3 + 2];
                if (cm.sim_mask[a] < 0.45f || cm.sim_mask[b] < 0.45f || cm.sim_mask[c] < 0.45f) continue;
                const float la = 0.5f * math::cross(cm.pos[b] - cm.pos[a], cm.pos[c] - cm.pos[a]).norm();
                st.all_area_strain_pct.push_back(std::abs(la - ba) / ba * 100.0f);
            }
            // Record r(t) trajectory for DFT spectral band decomposition (free hem vertices, mask > 0.7)
            {
                std::vector<math::vec3f> frame_r;
                const std::size_t stride = cm.is_sleeve ? 1u : 16u;
                for (std::size_t idx = 0; idx < cm.dynamic_indices.size(); idx += stride) {
                    const auto s = cm.dynamic_indices[idx];
                    if (cm.sim_mask[s] > 0.7f) frame_r.push_back(cm.pos[s] - cm.skin_pos_curr[s]);
                }
                st.traj_r.push_back(std::move(frame_r));
            }
            // Dihedral bend curvature delta (degrees) vs bind pose
            for (const auto& ie : cm.interior_edges) {
                const float live_dih = yachiyo_cloth_detail::ComputeDihedralAngle(
                    cm.pos[ie.a], cm.pos[ie.b], cm.pos[ie.opp0], cm.pos[ie.opp1]);
                float delta = std::abs(live_dih - ie.bind_dihedral);
                if (delta > std::numbers::pi_v<float>) delta = 2.0f * std::numbers::pi_v<float> - delta;
                st.all_bend_deg.push_back(delta * (180.0f / std::numbers::pi_v<float>));
            }
            for (std::size_t ci = 0; ci < cm.cage_bindings.size(); ++ci) {
                const auto& cb   = cm.cage_bindings[ci];
                const auto  rv   = cb.render_v;
                const auto  d2_c = (cm.out_pos[rv] - st.prev1_out[rv] * 2.0f + st.prev2_out[rv]).norm() * 1000.0f;
                f_max_cage       = std::max(f_max_cage, d2_c);
                st.all_d2_cage_mm.push_back(d2_c);
                st.v_cage_max[ci] = std::max(st.v_cage_max[ci], d2_c);
            }
            (void)f_max_skin; (void)f_max_proxy; (void)f_max_cage; (void)f_max_nrm; (void)f_flips;
        }
        if (st.has_prev1) {
            st.prev2_pos  = st.prev1_pos;
            st.prev2_skin = st.prev1_skin;
            st.prev2_out  = st.prev1_out;
            st.prev2_nrm  = st.prev1_nrm;
            st.has_prev2  = true;
        }
        st.prev1_pos  = cm.pos;
        st.prev1_skin = cm.skin_pos_curr;
        st.prev1_out  = cm.out_pos;
        st.prev1_nrm  = cm.sim_nrm;
        st.has_prev1  = true;
    }
}

void YachiyoClothSim::DeformCageAndUpload(ClothMesh& cm) {
    // 1. Write live OuterProxy vertex positions & smooth normals
    for (std::uint32_t v = 0; v < cm.render_vcount; ++v) {
        if (cm.render_role[v] != 1u) continue;
        const auto s = cm.render_to_sim[v];
        if (cm.inv_mass[s] > 0.0f) {
            cm.out_pos[v] = cm.pos[s];
            cm.out_nrm[v] = cm.sim_nrm[s];
        }
    }

    // 2. Reconstruct ALL BoundInner & Single-Sheet Mid-Surface Sleeve vertices
    // via C0-continuous Smooth Barycentric Triangle Frame + Curvature-Adaptive Anti-Caustic Thickness Compression + Arm Skin Blend!
    const auto* pos   = cm.pos.data();
    const auto* nrm   = cm.sim_nrm.data();
    const auto* kappa = cm.sim_kappa.data();
    const bool  has_k = (cm.is_sleeve && cm.sim_kappa.size() == cm.sim_vcount);
    for (const auto& cb : cm.cage_bindings) {
        const auto& pa = pos[cb.sim_a];
        const auto& pb = pos[cb.sim_b];
        const auto& pc = pos[cb.sim_c];
        math::vec3f T, B, N;
        math::vec3f op, on;
        const auto  base = pa * cb.bary_u + pb * cb.bary_v + pc * cb.bary_w;
        if (yachiyo_cloth_detail::BuildSmoothTriFrame(
                pa, pb, pc, nrm[cb.sim_a], nrm[cb.sim_b], nrm[cb.sim_c],
                cb.bary_u, cb.bary_v, cb.bary_w, T, B, N)) {
            const float k_val       = has_k ? (kappa[cb.sim_a] * cb.bary_u + kappa[cb.sim_b] * cb.bary_v + kappa[cb.sim_c] * cb.bary_w) : 0.0f;
            const float thick_scale = has_k ? std::clamp(1.0f / (1.0f + std::abs(cb.off_n) * k_val * 2.2f), 0.25f, 1.0f) : 1.0f;
            op                      = base + T * cb.off_t + B * cb.off_b + N * (cb.off_n * thick_scale);
            const auto  n           = T * cb.nrm_t + B * cb.nrm_b + N * cb.nrm_n;
            const float nl          = n.norm();
            on                      = nl > 1e-5f ? (n / nl) : (-N);
        } else {
            op = base;
            on = nrm[cb.sim_a];
        }
        if (cb.skin_blend < 0.999f) {
            const auto& sp = cm.out_pos[cb.render_v];
            const auto& sn = cm.out_nrm[cb.render_v];
            op             = sp * (1.0f - cb.skin_blend) + op * cb.skin_blend;
            const auto  bn = sn * (1.0f - cb.skin_blend) + on * cb.skin_blend;
            const float bl = bn.norm();
            on             = bl > 1e-5f ? (bn / bl) : on;
        }
        cm.out_pos[cb.render_v] = op;
        cm.out_nrm[cb.render_v] = on;
    }

    // 2b. Apply zero-lever-arm cloth displacement to 3D braided UnderSleeveRibbon tassels!
    // (out_pos[rv] already holds exact skinned tassel pose from ComputeKinematicTargets)
    for (const auto& tb : cm.tassel_bindings) {
        const auto delta = cm.pos[tb.anchor_sim] - cm.skin_pos_curr[tb.anchor_sim];
        cm.out_pos[tb.render_v] += delta;
    }

    // 3. Upload to persistent MapWrite GPU vertex buffers
    if (cm.gpu_pos) {
        if (auto* p = cm.gpu_pos->Map()) {
            std::memcpy(p, cm.out_pos.data(), cm.out_pos.size() * sizeof(math::vec3f));
            cm.gpu_pos->UnMap();
        }
    }
    if (cm.gpu_nrm) {
        if (auto* p = cm.gpu_nrm->Map()) {
            std::memcpy(p, cm.out_nrm.data(), cm.out_nrm.size() * sizeof(math::vec3f));
            cm.gpu_nrm->UnMap();
        }
    }
}

auto YachiyoClothSim::HasClothBuffers(std::size_t mesh_index) const noexcept -> bool {
    for (const auto& cm : m_Meshes) {
        if (cm.mesh_index == mesh_index) {
            return m_UseGpu ? static_cast<bool>(cm.gpu_sim_pos) : (cm.gpu_pos && cm.gpu_nrm);
        }
    }
    return false;
}

auto YachiyoClothSim::GetPositionBuffer(std::size_t mesh_index) const noexcept -> const std::shared_ptr<gfx::GPUBuffer>& {
    static const std::shared_ptr<gfx::GPUBuffer> kEmpty;
    for (const auto& cm : m_Meshes) {
        if (cm.mesh_index == mesh_index) return cm.gpu_pos;
    }
    return kEmpty;
}

auto YachiyoClothSim::GetNormalBuffer(std::size_t mesh_index) const noexcept -> const std::shared_ptr<gfx::GPUBuffer>& {
    static const std::shared_ptr<gfx::GPUBuffer> kEmpty;
    for (const auto& cm : m_Meshes) {
        if (cm.mesh_index == mesh_index) return cm.gpu_nrm;
    }
    return kEmpty;
}

auto YachiyoClothSim::GetFramePositionHandle(std::size_t mesh_index) const noexcept -> rg::GPUBufferHandle {
    for (const auto& cm : m_Meshes) {
        if (cm.mesh_index == mesh_index) return cm.frame_out_pos;
    }
    return {};
}

auto YachiyoClothSim::GetFrameNormalHandle(std::size_t mesh_index) const noexcept -> rg::GPUBufferHandle {
    for (const auto& cm : m_Meshes) {
        if (cm.mesh_index == mesh_index) return cm.frame_out_nrm;
    }
    return {};
}

auto YachiyoClothSim::HasOutlineIndexBuffer(std::size_t mesh_index) const noexcept -> bool {
    for (const auto& cm : m_Meshes) {
        if (cm.mesh_index == mesh_index && cm.gpu_outline_indices) return true;
    }
    return false;
}

auto YachiyoClothSim::GetOutlineIndexBuffer(std::size_t mesh_index) const noexcept -> const std::shared_ptr<gfx::GPUBuffer>& {
    static const std::shared_ptr<gfx::GPUBuffer> kEmpty;
    for (const auto& cm : m_Meshes) {
        if (cm.mesh_index == mesh_index) return cm.gpu_outline_indices;
    }
    return kEmpty;
}

auto YachiyoClothSim::GetOutlineSubmeshRange(std::size_t mesh_index, std::size_t submesh_index) const noexcept
    -> std::pair<std::size_t, std::size_t> {
    for (const auto& cm : m_Meshes) {
        if (cm.mesh_index == mesh_index && submesh_index < cm.outline_submesh_ranges.size()) {
            return cm.outline_submesh_ranges[submesh_index];
        }
    }
    return {0u, 0u};
}

void YachiyoClothSim::BuildGpuClothResources(ClothMesh& cm, const asset::ResourceLoadContext& resources) {
    using namespace yachiyo_cloth_detail;
    auto& dev = resources.device;
    const std::string tag = cm.is_sleeve ? "cloth1" : "cloth2";

    // 1. Greedy graph coloring for conflict-free parallel XPBD batches (zero atomics!)
    GreedyGraphColor(cm.stretch_constraints, cm.sim_vcount, cm.inv_mass, cm.stretch_batches,
                     [](const DistConstraint& c) { return std::array<std::uint32_t, 2>{c.i, c.j}; });
    GreedyGraphColor(cm.bend_constraints, cm.sim_vcount, cm.inv_mass, cm.bend_batches,
                     [](const DistConstraint& c) { return std::array<std::uint32_t, 2>{c.i, c.j}; });
    GreedyGraphColor(cm.pouch_constraints, cm.sim_vcount, cm.inv_mass, cm.slat_batches,
                     [](const DistConstraint& c) { return std::array<std::uint32_t, 2>{c.i, c.j}; });
    GreedyGraphColor(cm.interior_edges, cm.sim_vcount, cm.inv_mass, cm.dihedral_batches,
                     [](const InteriorEdge& e) { return std::array<std::uint32_t, 4>{e.a, e.b, e.opp0, e.opp1}; });
    GreedyGraphColor(cm.pouch_pairs, cm.sim_vcount, cm.inv_mass, cm.pouch_batches,
                     [](const PouchPair& p) { return std::array<std::uint32_t, 2>{p.front_idx, p.back_idx}; });

    std::cout << "[GPU XPBD Graph Coloring] " << tag
              << ": stretch_colors=" << cm.stretch_batches.size()
              << " bend_colors=" << cm.bend_batches.size()
              << " slat_colors=" << cm.slat_batches.size()
              << " dihedral_colors=" << cm.dihedral_batches.size()
              << " pouch_colors=" << cm.pouch_batches.size() << "\n";

    // 2. Pack incident-triangle CSR for deterministic zero-atomic vertex normals
    const std::uint32_t ntri = static_cast<std::uint32_t>(cm.sim_tris.size() / 3);
    std::vector<math::vec4u> gpu_tris(ntri);
    std::vector<std::vector<std::uint32_t>> vert_tris(cm.sim_vcount);
    for (std::uint32_t t = 0; t < ntri; ++t) {
        const auto a = cm.sim_tris[t * 3 + 0];
        const auto b = cm.sim_tris[t * 3 + 1];
        const auto c = cm.sim_tris[t * 3 + 2];
        gpu_tris[t] = {a, b, c, 0u};
        if (a < cm.sim_vcount) vert_tris[a].push_back(t);
        if (b < cm.sim_vcount) vert_tris[b].push_back(t);
        if (c < cm.sim_vcount) vert_tris[c].push_back(t);
    }
    std::vector<std::uint32_t> incident_tris;
    incident_tris.reserve(ntri * 3);

    std::vector<GpuSimParticle> sim_meta(cm.sim_vcount);
    for (std::uint32_t s = 0; s < cm.sim_vcount; ++s) {
        sim_meta[s] = {
            .rep_render      = cm.sim_rep_render[s],
            .island_id       = cm.sim_island_id[s],
            .inv_mass        = cm.inv_mass[s],
            .sim_mask        = cm.sim_mask[s],
            .anim_compliance = cm.anim_compliance[s],
            .max_deviation   = cm.max_deviation[s],
            .tri_offset      = static_cast<std::uint32_t>(incident_tris.size()),
            .tri_count       = static_cast<std::uint32_t>(vert_tris[s].size()),
            .lra_anchor      = 0xFFFFFFFFu,
            .lra_max_len     = 0.0f,
        };
        for (const auto t : vert_tris[s]) incident_tris.push_back(t);
    }
    for (const auto& t : cm.lra_tethers) {
        if (t.particle < cm.sim_vcount) {
            sim_meta[t.particle].lra_anchor  = t.anchor;
            sim_meta[t.particle].lra_max_len = t.max_len;
        }
    }

    // 3. Pack 1-ring adjacency CSR for Laplacian normal smoothing
    std::vector<math::vec2u>   adj_ranges(cm.sim_vcount, {0u, 0u});
    std::vector<std::uint32_t> adj_indices;
    adj_indices.reserve(cm.sim_vcount * 6);
    for (std::uint32_t s = 0; s < cm.sim_vcount; ++s) {
        adj_ranges[s].x = static_cast<std::uint32_t>(adj_indices.size());
        if (s < cm.sim_adj.size()) {
            adj_ranges[s].y = static_cast<std::uint32_t>(cm.sim_adj[s].size());
            for (const auto nb : cm.sim_adj[s]) adj_indices.push_back(nb);
        }
    }

    // 4. Pack render vertex metadata, constraints, cage/tassel bindings, & skirt island matrix
    std::vector<GpuRenderVertMeta> render_meta(cm.render_vcount);
    for (std::uint32_t v = 0; v < cm.render_vcount; ++v) {
        render_meta[v] = {.role = cm.render_role[v], .render_to_sim = cm.render_to_sim[v]};
    }

    const auto pack_dist = [](const std::vector<DistConstraint>& src) {
        std::vector<GpuDistConstraint> out(src.size());
        for (std::size_t k = 0; k < src.size(); ++k) {
            out[k] = {.i = src[k].i, .j = src[k].j, .rest_len = src[k].rest_len, .compliance = src[k].compliance};
        }
        return out;
    };
    const auto gpu_stretch = pack_dist(cm.stretch_constraints);
    const auto gpu_bend    = pack_dist(cm.bend_constraints);
    const auto gpu_slat    = pack_dist(cm.pouch_constraints);

    std::vector<GpuDihedralEdge> gpu_dih(cm.interior_edges.size());
    for (std::size_t k = 0; k < cm.interior_edges.size(); ++k) {
        const auto& e = cm.interior_edges[k];
        gpu_dih[k] = {
            .a             = e.a,
            .b             = e.b,
            .opp0          = e.opp0,
            .opp1          = e.opp1,
            .bind_dihedral = e.bind_dihedral,
            .compliance    = e.compliance,
        };
    }

    std::vector<GpuPouchPair> gpu_pouch(cm.pouch_pairs.size());
    for (std::size_t k = 0; k < cm.pouch_pairs.size(); ++k) {
        gpu_pouch[k] = {
            .front_idx = cm.pouch_pairs[k].front_idx,
            .back_idx  = cm.pouch_pairs[k].back_idx,
            .min_dist  = cm.pouch_pairs[k].min_dist,
            .max_dist  = cm.pouch_pairs[k].max_dist,
        };
    }

    std::vector<GpuCageBinding> gpu_cage(cm.cage_bindings.size());
    for (std::size_t k = 0; k < cm.cage_bindings.size(); ++k) {
        const auto& c = cm.cage_bindings[k];
        gpu_cage[k] = {
            .render_v   = c.render_v,
            .sim_a      = c.sim_a,
            .sim_b      = c.sim_b,
            .sim_c      = c.sim_c,
            .bary_u     = c.bary_u,
            .bary_v     = c.bary_v,
            .bary_w     = c.bary_w,
            .off_t      = c.off_t,
            .off_b      = c.off_b,
            .off_n      = c.off_n,
            .nrm_t      = c.nrm_t,
            .nrm_b      = c.nrm_b,
            .nrm_n      = c.nrm_n,
            .skin_blend = c.skin_blend,
        };
    }

    std::vector<math::vec4f> gpu_sim_bind(cm.sim_vcount);
    for (std::uint32_t s = 0; s < cm.sim_vcount; ++s) {
        const auto& bp  = cm.sim_bind_pos[s];
        gpu_sim_bind[s] = {bp.x, bp.y, bp.z, 0.0f};
    }

    std::vector<GpuTasselBinding> gpu_tassel(cm.tassel_bindings.size());
    for (std::size_t k = 0; k < cm.tassel_bindings.size(); ++k) {
        gpu_tassel[k] = {.render_v = cm.tassel_bindings[k].render_v, .anchor_sim = cm.tassel_bindings[k].anchor_sim};
    }

    std::vector<std::uint32_t> gpu_island_out(cm.island_outside_matrix.size());
    for (std::size_t k = 0; k < cm.island_outside_matrix.size(); ++k) {
        gpu_island_out[k] = cm.island_outside_matrix[k] ? 1u : 0u;
    }

    // 5. Upload static VRAM buffers via GPU_UPLOAD heap (ReBAR)
    cm.gpu_bind_pos            = CreateStaticStorageBuffer<math::vec3f>(dev, tag + "_bind_pos", cm.bind_pos);
    cm.gpu_bind_nrm            = CreateStaticStorageBuffer<math::vec3f>(dev, tag + "_bind_nrm", cm.bind_nrm);
    cm.gpu_blend_idx           = CreateStaticStorageBuffer<math::vec4u>(dev, tag + "_blend_idx", cm.blend_idx);
    cm.gpu_blend_wgt           = CreateStaticStorageBuffer<math::vec4f>(dev, tag + "_blend_wgt", cm.blend_wgt);
    cm.gpu_render_meta         = CreateStaticStorageBuffer<GpuRenderVertMeta>(dev, tag + "_render_meta", render_meta);
    cm.gpu_sim_meta            = CreateStaticStorageBuffer<GpuSimParticle>(dev, tag + "_sim_meta", sim_meta);
    cm.gpu_sim_bind_pos        = CreateStaticStorageBuffer<math::vec4f>(dev, tag + "_sim_bind_pos", gpu_sim_bind);
    cm.gpu_sim_tris            = CreateStaticStorageBuffer<math::vec4u>(dev, tag + "_sim_tris", gpu_tris);
    cm.gpu_incident_tris       = CreateStaticStorageBuffer<std::uint32_t>(dev, tag + "_inc_tris", incident_tris);
    cm.gpu_sim_adj_ranges      = CreateStaticStorageBuffer<math::vec2u>(dev, tag + "_adj_ranges", adj_ranges);
    cm.gpu_sim_adj_indices     = CreateStaticStorageBuffer<std::uint32_t>(dev, tag + "_adj_idx", adj_indices);
    cm.gpu_stretch_constraints = CreateStaticStorageBuffer<GpuDistConstraint>(dev, tag + "_stretch", gpu_stretch);
    cm.gpu_bend_constraints    = CreateStaticStorageBuffer<GpuDistConstraint>(dev, tag + "_bend", gpu_bend);
    cm.gpu_slat_constraints    = CreateStaticStorageBuffer<GpuDistConstraint>(dev, tag + "_slat", gpu_slat);
    cm.gpu_dihedral_edges      = CreateStaticStorageBuffer<GpuDihedralEdge>(dev, tag + "_dihedral", gpu_dih);
    cm.gpu_pouch_pairs         = CreateStaticStorageBuffer<GpuPouchPair>(dev, tag + "_pouch", gpu_pouch);
    cm.gpu_cage_bindings       = CreateStaticStorageBuffer<GpuCageBinding>(dev, tag + "_cage", gpu_cage);
    cm.gpu_tassel_bindings     = CreateStaticStorageBuffer<GpuTasselBinding>(dev, tag + "_tassel", gpu_tassel);
    cm.gpu_c2c_outer_indices   = CreateStaticStorageBuffer<std::uint32_t>(dev, tag + "_c2c_outer", cm.c2c_outer_indices);
    cm.gpu_island_outside      = CreateStaticStorageBuffer<std::uint32_t>(dev, tag + "_isl_out", gpu_island_out);

    // 6. Persistent RW GPU simulation state buffers (VRAM UAV)
    const std::size_t vec4_bytes = static_cast<std::size_t>(cm.sim_vcount) * sizeof(math::vec4f);
    cm.gpu_sim_pos         = CreateRWStorageBuffer(dev, tag + "_sim_pos", vec4_bytes);
    cm.gpu_sim_prev_pos    = CreateRWStorageBuffer(dev, tag + "_sim_prev_pos", vec4_bytes);
    cm.gpu_sim_vel         = CreateRWStorageBuffer(dev, tag + "_sim_vel", vec4_bytes);
    cm.gpu_skin_pos_prev   = CreateRWStorageBuffer(dev, tag + "_skin_prev", vec4_bytes);
    cm.gpu_skin_pos_curr   = CreateRWStorageBuffer(dev, tag + "_skin_curr", vec4_bytes);
    cm.gpu_skin_nrm_curr   = CreateRWStorageBuffer(dev, tag + "_skin_nrm", vec4_bytes);
    cm.gpu_sim_nrm         = CreateRWStorageBuffer(dev, tag + "_sim_nrm", vec4_bytes);
    cm.gpu_sim_nrm_tmp     = CreateRWStorageBuffer(dev, tag + "_sim_nrm_tmp", vec4_bytes);
    cm.gpu_stretch_lambda  = CreateRWStorageBuffer(dev, tag + "_stretch_lam", cm.stretch_constraints.size() * sizeof(float));
    cm.gpu_slat_lambda     = CreateRWStorageBuffer(dev, tag + "_slat_lam", cm.pouch_constraints.size() * sizeof(float));
    cm.gpu_dihedral_lambda = CreateRWStorageBuffer(dev, tag + "_dih_lam", cm.interior_edges.size() * sizeof(float));
}

void YachiyoClothSim::EnsureGpuPipelines(const asset::ResourceLoadContext& resources) {
    if (m_GpuPipelines[0]) return;
    for (std::size_t k = 0; k < kGpuKernelCount; ++k) {
        const auto* entry = yachiyo_cloth_detail::kGpuKernelEntries[k];
        auto shader = gfx::Shader::Create(resources.device, resources.shader_compiler, {
            .name    = std::pmr::string(std::format("YachiyoCloth.{}", entry)),
            .type    = gfx::ShaderType::Compute,
            .entry   = std::pmr::string(entry),
            .program = {.modules = {{.name = "yachiyo_cloth", .path = "game://shaders/yachiyo_cloth.slang"}}},
        });
        if (!shader) throw std::runtime_error(std::format("Failed to compile yachiyo_cloth shader entry {}", entry));
        m_GpuPipelines[k] = gfx::ComputePipeline::Create(
            resources.device, resources.bindings,
            {.name = std::pmr::string(std::format("YachiyoCloth.{}", entry))}, shader);
    }
}

void YachiyoClothSim::ComputeJointPalette(const YachiyoRigAsset& rig, ClothMesh& cm) const {
    const auto& mb      = rig.meshes[cm.mesh_index];
    const auto& sm      = mb.entity.Get<asset::SkinnedMesh>();
    const auto& mesh_wm = mb.entity.Get<asset::Transform>().world_matrix;
    const auto  w2m     = math::inverse(mesh_wm);
    const auto  ibms    = sm.skin->GetInverseBindMatrices();
    const auto  jcount  = sm.joints.size();
    cm.frame_palette.resize(jcount);
    for (std::size_t j = 0; j < jcount; ++j) {
        cm.frame_palette[j] = w2m * sm.joints[j].Get<asset::Transform>().world_matrix * ibms[j];
    }
}

void YachiyoClothSim::PrepareGpuStep(const YachiyoRigAsset& rig, float dt) {
    if (!m_Initialized || !m_UseGpu) return;
    m_PrevColliders = m_CurrColliders;
    GatherBodyColliders(rig, m_CurrColliders);
    if (m_PrevColliders.size() != m_CurrColliders.size()) m_PrevColliders = m_CurrColliders;
    for (auto& cm : m_Meshes) ComputeJointPalette(rig, cm);
    m_PendingDt    = std::clamp(dt, 0.0f, 1.0f / 20.0f);
    m_GpuStepReady = true;
}

void YachiyoClothSim::PrepareGpuReset(const YachiyoRigAsset& rig, double anim_time) {
    if (!m_Initialized || !m_UseGpu) return;
    GatherBodyColliders(rig, m_CurrColliders);
    m_PrevColliders = m_CurrColliders;
    for (auto& cm : m_Meshes) ComputeJointPalette(rig, cm);
    if (std::abs(anim_time - m_LastResetTime) > 1e-6) {
        m_GpuResetPending = true;
        m_LastResetTime   = anim_time;
    }
    m_PendingDt    = 0.0f;
    m_GpuStepReady = true;
}

void YachiyoClothSim::BuildComputePass(rg::RenderGraph& graph, const asset::ResourceLoadContext& resources) {
    using namespace yachiyo_cloth_detail;
    if (!m_Initialized || !m_UseGpu || !m_GpuStepReady || m_Meshes.empty()) return;
    EnsureGpuPipelines(resources);

    const auto storage_req = gfx::GPUBuffer::GetStorageViewRequirements(resources.device);
    const auto align_sz    = std::max<std::size_t>(storage_req.size_alignment, 16u);
    const auto groups_of   = [](std::uint32_t count) -> std::uint32_t { return (count + 63u) / 64u; };

    struct GpuCmd {
        std::uint8_t      kernel        = 0;
        std::uint32_t     groups        = 1;
        bool              barrier_after = false;
        GpuDispatchParams params{};
    };

    const std::size_t nm       = m_Meshes.size();
    const bool        has_both = (nm >= 2 && m_SleeveMeshIdx < nm && m_SkirtMeshIdx < nm && m_SleeveMeshIdx != m_SkirtMeshIdx);
    const auto        col_cnt  = static_cast<std::uint32_t>(m_CurrColliders.size());

    std::vector<GpuCmd> cmds;
    cmds.reserve(m_GpuResetPending ? 26000u : 1200u);

    const auto emit = [&](std::uint8_t kernel, std::uint32_t count, const GpuDispatchParams& dp, bool barrier_after) {
        if (count == 0u) return;
        cmds.push_back({.kernel = kernel, .groups = groups_of(count), .barrier_after = barrier_after, .params = dp});
    };

    // Helper: emit paired color-batched constraint iterations across all meshes (shares UAV barriers!)
    const auto emit_stretch_bend_dihedral = [&](float inv_dt2) {
        // Stretch (pre-pass): 6 iters on sleeves, 4 iters on skirt (rayleigh_gamma = 0.0, blend_seam_rest = 1)
        const int max_s_iters = 6;
        for (int si = 0; si < max_s_iters; ++si) {
            const bool rev = (si & 1) != 0;
            std::size_t max_c = 0;
            for (std::size_t m = 0; m < nm; ++m) {
                const int iters = m_Meshes[m].is_sleeve ? 6 : 4;
                if (si < iters) max_c = std::max(max_c, m_Meshes[m].stretch_batches.size());
            }
            for (std::size_t k = 0; k < max_c; ++k) {
                bool emitted_any = false;
                for (std::size_t m = 0; m < nm; ++m) {
                    const auto& cm = m_Meshes[m];
                    const int iters = cm.is_sleeve ? 6 : 4;
                    if (si >= iters || k >= cm.stretch_batches.size()) continue;
                    const auto& b = cm.stretch_batches[rev ? (cm.stretch_batches.size() - 1u - k) : k];
                    emit(kSolveDistanceBatch, b.count, {
                        .mesh_id      = static_cast<std::uint32_t>(m),
                        .batch_offset = b.offset,
                        .batch_count  = b.count,
                        .flags        = (si == 0 ? 1u : 0u) | 2u, // first_iter | blend_seam_rest
                        .inv_dt2      = inv_dt2,
                        .param0       = 0.0f,
                    }, false);
                    emitted_any = true;
                }
                if (emitted_any) cmds.back().barrier_after = true;
            }
        }

        // Unilateral 2/4-hop skip bend_constraints: 2 SSOR passes
        for (int bi = 0; bi < 2; ++bi) {
            const bool rev = (bi == 1);
            std::size_t max_c = 0;
            for (std::size_t m = 0; m < nm; ++m) max_c = std::max(max_c, m_Meshes[m].bend_batches.size());
            for (std::size_t k = 0; k < max_c; ++k) {
                bool emitted_any = false;
                for (std::size_t m = 0; m < nm; ++m) {
                    const auto& cm = m_Meshes[m];
                    if (k >= cm.bend_batches.size()) continue;
                    const auto& b = cm.bend_batches[rev ? (cm.bend_batches.size() - 1u - k) : k];
                    emit(kSolveUnilateralBatch, b.count, {
                        .mesh_id      = static_cast<std::uint32_t>(m),
                        .batch_offset = b.offset,
                        .batch_count  = b.count,
                    }, false);
                    emitted_any = true;
                }
                if (emitted_any) cmds.back().barrier_after = true;
            }
        }

        // Horizontal bamboo-slats + 1-to-1 Front<->Back air-cushion spacers (cm.pouch_constraints): 2 SSOR passes, gamma=0.35
        for (int pi = 0; pi < 2; ++pi) {
            const bool rev = (pi == 1);
            std::size_t max_c = 0;
            for (std::size_t m = 0; m < nm; ++m) max_c = std::max(max_c, m_Meshes[m].slat_batches.size());
            for (std::size_t k = 0; k < max_c; ++k) {
                bool emitted_any = false;
                for (std::size_t m = 0; m < nm; ++m) {
                    const auto& cm = m_Meshes[m];
                    if (k >= cm.slat_batches.size()) continue;
                    const auto& b = cm.slat_batches[rev ? (cm.slat_batches.size() - 1u - k) : k];
                    emit(kSolveDistanceBatch, b.count, {
                        .mesh_id      = static_cast<std::uint32_t>(m),
                        .batch_offset = b.offset,
                        .batch_count  = b.count,
                        .flags        = (pi == 0 ? 1u : 0u) | 4u, // first_iter | is_slat
                        .inv_dt2      = inv_dt2,
                        .param0       = 0.45f,
                    }, false);
                    emitted_any = true;
                }
                if (emitted_any) cmds.back().barrier_after = true;
            }
        }

        // Trailing 2 inextensible stretch passes on sleeves to restore 0% edge strain after pouch/slat spacers!
        for (int si = 0; si < 2; ++si) {
            const bool rev = (si == 1);
            for (std::size_t m = 0; m < nm; ++m) {
                const auto& cm = m_Meshes[m];
                if (!cm.is_sleeve) continue;
                for (std::size_t k = 0; k < cm.stretch_batches.size(); ++k) {
                    const auto& b = cm.stretch_batches[rev ? (cm.stretch_batches.size() - 1u - k) : k];
                    emit(kSolveDistanceBatch, b.count, {
                        .mesh_id      = static_cast<std::uint32_t>(m),
                        .batch_offset = b.offset,
                        .batch_count  = b.count,
                        .flags        = 2u, // blend_seam_rest (continue lambda!)
                        .inv_dt2      = inv_dt2,
                        .param0       = 0.0f,
                    }, true);
                }
            }
        }

        // Dihedral orthotropic bending: 2 SSOR passes on sleeves (gamma=0.60), 1 pass on skirt (gamma=0.40)
        for (int di = 0; di < 2; ++di) {
            const bool rev = (di == 1);
            std::size_t max_c = 0;
            for (std::size_t m = 0; m < nm; ++m) {
                const int iters = m_Meshes[m].is_sleeve ? 2 : 1;
                if (di < iters) max_c = std::max(max_c, m_Meshes[m].dihedral_batches.size());
            }
            for (std::size_t k = 0; k < max_c; ++k) {
                bool emitted_any = false;
                for (std::size_t m = 0; m < nm; ++m) {
                    const auto& cm = m_Meshes[m];
                    const int iters = cm.is_sleeve ? 2 : 1;
                    if (di >= iters || k >= cm.dihedral_batches.size()) continue;
                    const auto& b = cm.dihedral_batches[rev ? (cm.dihedral_batches.size() - 1u - k) : k];
                    emit(kSolveDihedralBatch, b.count, {
                        .mesh_id      = static_cast<std::uint32_t>(m),
                        .batch_offset = b.offset,
                        .batch_count  = b.count,
                        .flags        = (di == 0 ? 1u : 0u),
                        .inv_dt2      = inv_dt2,
                        .param0       = cm.is_sleeve ? 0.60f : 0.40f,
                    }, false);
                    emitted_any = true;
                }
                if (emitted_any) cmds.back().barrier_after = true;
            }
        }
    };

    const auto emit_pouch_and_c2c = [&](bool do_pouch, bool do_c2c, float pouch_relax, float c2c_relax) {
        const bool run_pouch = do_pouch && m_SleeveMeshIdx < nm && !m_Meshes[m_SleeveMeshIdx].pouch_batches.empty();
        const bool run_c2c   = do_c2c && has_both;
        if (!run_pouch && !run_c2c) return;

        // Area normals: raw on sleeve (for pouch), normalized on skirt (for C2C) — parallel!
        if (run_pouch) {
            emit(kComputeAreaNormals, m_Meshes[m_SleeveMeshIdx].sim_vcount, {
                .mesh_id = static_cast<std::uint32_t>(m_SleeveMeshIdx), .flags = 0u,
            }, false);
        }
        if (run_c2c) {
            emit(kComputeAreaNormals, m_Meshes[m_SkirtMeshIdx].sim_vcount, {
                .mesh_id = static_cast<std::uint32_t>(m_SkirtMeshIdx), .flags = 1u,
            }, false);
        }
        cmds.back().barrier_after = true;

        if (run_pouch) {
            const auto& slv = m_Meshes[m_SleeveMeshIdx];
            for (std::size_t k = 0; k < slv.pouch_batches.size(); ++k) {
                const auto& b = slv.pouch_batches[k];
                emit(kSolveSleevePouchBatch, b.count, {
                    .mesh_id      = static_cast<std::uint32_t>(m_SleeveMeshIdx),
                    .batch_offset = b.offset,
                    .batch_count  = b.count,
                    .param0       = pouch_relax,
                }, false);
                // Overlap skirt normal smooth + hash clear with first pouch batch!
                if (k == 0 && run_c2c) {
                    emit(kSmoothNormals, m_Meshes[m_SkirtMeshIdx].sim_vcount, {
                        .mesh_id = static_cast<std::uint32_t>(m_SkirtMeshIdx), .flags = 0u,
                    }, false);
                    emit(kHashClear, SpatialHash::kTableSize, {
                        .mesh_id = static_cast<std::uint32_t>(m_SkirtMeshIdx),
                    }, false);
                }
                cmds.back().barrier_after = true;
            }
        } else if (run_c2c) {
            emit(kSmoothNormals, m_Meshes[m_SkirtMeshIdx].sim_vcount, {
                .mesh_id = static_cast<std::uint32_t>(m_SkirtMeshIdx), .flags = 0u,
            }, false);
            emit(kHashClear, SpatialHash::kTableSize, {
                .mesh_id = static_cast<std::uint32_t>(m_SkirtMeshIdx),
            }, true);
        }

        if (run_c2c) {
            const auto& skt = m_Meshes[m_SkirtMeshIdx];
            const auto& slv = m_Meshes[m_SleeveMeshIdx];
            emit(kHashBuild, skt.sim_vcount, {.mesh_id = static_cast<std::uint32_t>(m_SkirtMeshIdx)}, true);
            if (!skt.c2c_outer_indices.empty()) {
                emit(kC2CSkirt, static_cast<std::uint32_t>(skt.c2c_outer_indices.size()), {
                    .mesh_id = static_cast<std::uint32_t>(m_SkirtMeshIdx),
                    .param0  = c2c_relax,
                }, true);
            }
            emit(kC2CSleeve, slv.sim_vcount, {
                .mesh_id       = static_cast<std::uint32_t>(m_SleeveMeshIdx),
                .other_mesh_id = static_cast<std::uint32_t>(m_SkirtMeshIdx),
                .param0        = c2c_relax,
            }, true);
        }
    };

    if (m_GpuResetPending) {
        // Case A: 260-step two-phase static-equilibrium settle @ 240Hz on GPU (~50ms!)
        for (std::size_t m = 0; m < nm; ++m) {
            emit(kSkinProxy, m_Meshes[m].sim_vcount, {.mesh_id = static_cast<std::uint32_t>(m), .flags = 0u}, false);
            emit(kSkinRenderStatic, m_Meshes[m].render_vcount, {.mesh_id = static_cast<std::uint32_t>(m)}, false);
        }
        cmds.back().barrier_after = true;

        constexpr float kEqDt     = 1.0f / 240.0f;
        constexpr float kEqInvDt2 = 1.0f / (kEqDt * kEqDt);

        for (int it = 0; it < 260; ++it) {
            const float vel_damp = (it < 200) ? 0.965f : 0.80f;
            for (std::size_t m = 0; m < nm; ++m) {
                emit(kPredictAndAero, m_Meshes[m].sim_vcount, {
                    .mesh_id = static_cast<std::uint32_t>(m),
                    .flags   = 8u, // is_reset
                    .dt_sub  = kEqDt,
                    .param0  = vel_damp,
                }, false);
            }
            cmds.back().barrier_after = true;

            emit_stretch_bend_dihedral(kEqInvDt2);

            for (std::size_t m = 0; m < nm; ++m) {
                emit(kAnimDriveLraVel, m_Meshes[m].sim_vcount, {
                    .mesh_id = static_cast<std::uint32_t>(m),
                    .flags   = 8u, // is_reset
                    .dt_sub  = kEqDt,
                    .param1  = 3.0f,
                }, false);
            }
            cmds.back().barrier_after = true;

            if ((it + 1) % 4 == 0 || it == 259) {
                emit_pouch_and_c2c(true, true, 0.30f, 0.65f);
            }

            if (col_cnt > 0u) {
                for (std::size_t m = 0; m < nm; ++m) {
                    emit(kBodyCollide, m_Meshes[m].sim_vcount, {
                        .mesh_id        = static_cast<std::uint32_t>(m),
                        .flags          = 8u,
                        .param0         = 0.70f,
                        .param1         = 0.30f,
                        .collider_count = col_cnt,
                    }, false);
                }
                cmds.back().barrier_after = true;
            }
        }

        // Sync prev_pos = pos & zero vel at end of Reset
        for (std::size_t m = 0; m < nm; ++m) {
            emit(kPredictAndAero, m_Meshes[m].sim_vcount, {
                .mesh_id = static_cast<std::uint32_t>(m), .flags = 16u,
            }, false);
        }
        cmds.back().barrier_after = true;

        m_GpuResetPending = false;
        m_TotalSubsteps   = 0;
    } else if (m_PendingDt > 1e-5f) {
        // Case B: Real-time 600 Hz substepped GPU XPBD!
        for (std::size_t m = 0; m < nm; ++m) {
            emit(kSkinProxy, m_Meshes[m].sim_vcount, {.mesh_id = static_cast<std::uint32_t>(m), .flags = 1u}, false);
            emit(kSkinRenderStatic, m_Meshes[m].render_vcount, {.mesh_id = static_cast<std::uint32_t>(m)}, false);
        }
        cmds.back().barrier_after = true;

        const int   kSubsteps = std::clamp(static_cast<int>(std::ceil(m_PendingDt * 600.0f)), 1, 20);
        const float dt_sub    = m_PendingDt / static_cast<float>(kSubsteps);
        const float inv_dt2   = 1.0f / (dt_sub * dt_sub);

        for (int sub = 0; sub < kSubsteps; ++sub) {
            const float alpha_t      = static_cast<float>(sub + 1) / static_cast<float>(kSubsteps);
            const float prev_alpha_t = static_cast<float>(sub) / static_cast<float>(kSubsteps);

            for (std::size_t m = 0; m < nm; ++m) {
                emit(kComputeAreaNormals, m_Meshes[m].sim_vcount, {
                    .mesh_id = static_cast<std::uint32_t>(m), .flags = 0u,
                }, false);
            }
            cmds.back().barrier_after = true;

            for (std::size_t m = 0; m < nm; ++m) {
                emit(kPredictAndAero, m_Meshes[m].sim_vcount, {
                    .mesh_id = static_cast<std::uint32_t>(m),
                    .flags   = 0u,
                    .dt_sub  = dt_sub,
                    .alpha_t = alpha_t,
                }, false);
            }
            cmds.back().barrier_after = true;

            emit_stretch_bend_dihedral(inv_dt2);

            for (std::size_t m = 0; m < nm; ++m) {
                emit(kAnimDriveLraVel, m_Meshes[m].sim_vcount, {
                    .mesh_id      = static_cast<std::uint32_t>(m),
                    .flags        = 0u,
                    .dt_sub       = dt_sub,
                    .alpha_t      = alpha_t,
                    .prev_alpha_t = prev_alpha_t,
                    .param1       = 6.0f,
                }, false);
            }
            cmds.back().barrier_after = true;

            ++m_TotalSubsteps;
            const bool do_pouch = (kSubsteps >= 2) ? (((sub + 1) % 2 == 0) || (sub + 1 == kSubsteps))
                                                   : ((m_TotalSubsteps % 2u) == 0u);
            const bool do_c2c   = (kSubsteps >= 4) ? (((sub + 1) % 4 == 0) || (sub + 1 == kSubsteps))
                                                   : ((m_TotalSubsteps % 4u) == 0u);
            emit_pouch_and_c2c(do_pouch, do_c2c, 0.25f, 0.45f);

            if (col_cnt > 0u) {
                for (std::size_t m = 0; m < nm; ++m) {
                    emit(kBodyCollide, m_Meshes[m].sim_vcount, {
                        .mesh_id        = static_cast<std::uint32_t>(m),
                        .flags          = 0u,
                        .alpha_t        = alpha_t,
                        .param0         = 0.45f,
                        .param1         = 0.28f,
                        .collider_count = col_cnt,
                    }, false);
                }
                cmds.back().barrier_after = true;
            }
        }
    } else {
        // Case C: Paused & already settled -> refresh static/pinned/tassel vertices into fresh transient output buffers
        for (std::size_t m = 0; m < nm; ++m) {
            emit(kSkinRenderStatic, m_Meshes[m].render_vcount, {.mesh_id = static_cast<std::uint32_t>(m)}, false);
        }
        cmds.back().barrier_after = true;
    }

    // Final Stage (ALWAYS): smooth outer proxy normals (3 passes cloth1, 1 pass cloth2 -> lands in sim_nrm_tmp)
    // + write dynamic proxy verts, cage-bound inner linings, and zero-lever tassels directly into Vertex buffers!
    for (std::size_t m = 0; m < nm; ++m) {
        emit(kComputeAreaNormals, m_Meshes[m].sim_vcount, {
            .mesh_id = static_cast<std::uint32_t>(m), .flags = 1u,
        }, false);
    }
    cmds.back().barrier_after = true;

    // Pass 0 smoothing on all meshes (sim_nrm -> sim_nrm_tmp)
    for (std::size_t m = 0; m < nm; ++m) {
        emit(kSmoothNormals, m_Meshes[m].sim_vcount, {
            .mesh_id = static_cast<std::uint32_t>(m), .flags = 0u,
        }, false);
    }
    cmds.back().barrier_after = true;

    // Passes 1..8 smoothing on single-sheet sleeves (9 total passes -> C^2 smooth cage normals in sim_nrm_tmp!)
    for (int sp = 1; sp <= 8; ++sp) {
        bool emitted_any = false;
        for (std::size_t m = 0; m < nm; ++m) {
            if (!m_Meshes[m].is_sleeve) continue;
            emit(kSmoothNormals, m_Meshes[m].sim_vcount, {
                .mesh_id = static_cast<std::uint32_t>(m), .flags = static_cast<std::uint32_t>(sp & 1),
            }, false);
            emitted_any = true;
        }
        if (emitted_any) cmds.back().barrier_after = true;
    }

    // Compute local 1-ring directional normal curvature kappa -> sim_nrm_tmp[s].w for anti-caustic sleeve extrusion!
    {
        bool emitted_any = false;
        for (std::size_t m = 0; m < nm; ++m) {
            if (!m_Meshes[m].is_sleeve) continue;
            emit(kComputeCurvature, m_Meshes[m].sim_vcount, {
                .mesh_id = static_cast<std::uint32_t>(m),
            }, false);
            emitted_any = true;
        }
        if (emitted_any) cmds.back().barrier_after = true;
    }

    // Disjoint vertex writes (role 1 dynamic, role 2 cage, role 3 tassels) — no intra-group barrier needed!
    for (std::size_t m = 0; m < nm; ++m) {
        const auto& cm = m_Meshes[m];
        emit(kWriteProxyOut, cm.render_vcount, {.mesh_id = static_cast<std::uint32_t>(m)}, false);
        emit(kDeformCage, static_cast<std::uint32_t>(cm.cage_bindings.size()), {.mesh_id = static_cast<std::uint32_t>(m)}, false);
        emit(kDeformTassels, static_cast<std::uint32_t>(cm.tassel_bindings.size()), {.mesh_id = static_cast<std::uint32_t>(m)}, false);
    }

    // Allocate transient RenderGraph buffers & declare all resource edges
    const auto mesh_table_bytes = utils::align(nm * sizeof(GpuMeshBuffers), align_sz);
    const auto dp_bytes         = utils::align(std::max<std::size_t>(cmds.size(), 1u) * sizeof(GpuDispatchParams), align_sz);
    const auto col_bytes        = utils::align(std::max<std::size_t>(m_CurrColliders.size(), 1u) * sizeof(GpuColliderPair), align_sz);

    const auto mesh_table_buf = graph.Create({
        .name   = "YachiyoClothMeshTable",
        .size   = mesh_table_bytes,
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
    });
    const auto dp_buf = graph.Create({
        .name   = "YachiyoClothDispatchParams",
        .size   = dp_bytes,
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
    });
    const auto col_buf = graph.Create({
        .name   = "YachiyoClothColliders",
        .size   = col_bytes,
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
    });

    rg::ComputePassBuilder builder(graph);
    builder.SetName("YachiyoClothXPBD");

    const auto read_raw = [&](const std::shared_ptr<gfx::GPUBuffer>& buf) {
        return builder.Read(graph.Import(buf), {.element_size = 4, .element_count = buf->Size() / 4});
    };
    const auto write_raw = [&](const std::shared_ptr<gfx::GPUBuffer>& buf) {
        return builder.Write(graph.Import(buf), {.element_size = 4, .element_count = buf->Size() / 4});
    };

    const auto mesh_table_edge = builder.Read(mesh_table_buf, {.element_size = sizeof(GpuMeshBuffers), .element_count = nm});
    const auto dp_edge         = builder.Read(dp_buf, {.element_size = sizeof(GpuDispatchParams), .element_count = std::max<std::size_t>(cmds.size(), 1u)});
    const auto col_edge        = builder.Read(col_buf, {.element_size = sizeof(GpuColliderPair), .element_count = std::max<std::size_t>(m_CurrColliders.size(), 1u)});

    const auto hash_head_edge  = write_raw(m_GpuHashHead);
    const auto hash_next_edge  = write_raw(m_GpuHashNext);
    const auto c2c_snap_edge   = write_raw(m_GpuC2CPosSnap);

    struct MeshEdges {
        rg::GPUBufferEdgeHandle bind_pos, bind_nrm, blend_idx, blend_wgt;
        rg::GPUBufferEdgeHandle render_meta, sim_meta, sim_bind_pos, sim_tris, incident_tris;
        rg::GPUBufferEdgeHandle sim_adj_ranges, sim_adj_indices;
        rg::GPUBufferEdgeHandle stretch_constraints, bend_constraints, slat_constraints;
        rg::GPUBufferEdgeHandle dihedral_edges, pouch_pairs, cage_bindings, tassel_bindings;
        rg::GPUBufferEdgeHandle c2c_outer_indices, island_outside, palette;

        rg::GPUBufferEdgeHandle pos, prev_pos, vel;
        rg::GPUBufferEdgeHandle skin_pos_prev, skin_pos_curr, skin_nrm_curr;
        rg::GPUBufferEdgeHandle sim_nrm, sim_nrm_tmp;
        rg::GPUBufferEdgeHandle stretch_lambda, slat_lambda, dihedral_lambda;
        rg::GPUBufferEdgeHandle out_pos, out_nrm;

        std::uint32_t            render_vcount   = 0;
        std::uint32_t            sim_vcount      = 0;
        std::uint32_t            is_sleeve       = 0;
        std::uint32_t            num_islands     = 0;
        std::uint32_t            cage_count      = 0;
        std::uint32_t            tassel_count    = 0;
        std::uint32_t            c2c_outer_count = 0;
        std::vector<math::mat4f> palette_data;
    };

    std::vector<MeshEdges> mesh_edges(nm);
    for (std::size_t m = 0; m < nm; ++m) {
        auto& cm = m_Meshes[m];
        auto& me = mesh_edges[m];

        const auto pal_bytes = utils::align(std::max<std::size_t>(cm.frame_palette.size(), 1u) * sizeof(math::mat4f), align_sz);
        const auto pal_buf   = graph.Create({
            .name   = std::pmr::string(std::format("YachiyoClothPalette_{}", m)),
            .size   = pal_bytes,
            .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
        });
        const auto v_bytes = utils::align(static_cast<std::size_t>(cm.render_vcount) * sizeof(math::vec3f), align_sz);
        cm.frame_out_pos   = graph.Create({
            .name   = std::pmr::string(std::format("YachiyoClothOutPos_{}", m)),
            .size   = v_bytes,
            .usages = gfx::GPUBufferUsageFlags::StorageWrite | gfx::GPUBufferUsageFlags::Vertex,
        });
        cm.frame_out_nrm   = graph.Create({
            .name   = std::pmr::string(std::format("YachiyoClothOutNrm_{}", m)),
            .size   = v_bytes,
            .usages = gfx::GPUBufferUsageFlags::StorageWrite | gfx::GPUBufferUsageFlags::Vertex,
        });

        me.bind_pos            = read_raw(cm.gpu_bind_pos);
        me.bind_nrm            = read_raw(cm.gpu_bind_nrm);
        me.blend_idx           = read_raw(cm.gpu_blend_idx);
        me.blend_wgt           = read_raw(cm.gpu_blend_wgt);
        me.render_meta         = read_raw(cm.gpu_render_meta);
        me.sim_meta            = read_raw(cm.gpu_sim_meta);
        me.sim_bind_pos        = read_raw(cm.gpu_sim_bind_pos);
        me.sim_tris            = read_raw(cm.gpu_sim_tris);
        me.incident_tris       = read_raw(cm.gpu_incident_tris);
        me.sim_adj_ranges      = read_raw(cm.gpu_sim_adj_ranges);
        me.sim_adj_indices     = read_raw(cm.gpu_sim_adj_indices);
        me.stretch_constraints = read_raw(cm.gpu_stretch_constraints);
        me.bend_constraints    = read_raw(cm.gpu_bend_constraints);
        me.slat_constraints    = read_raw(cm.gpu_slat_constraints);
        me.dihedral_edges      = read_raw(cm.gpu_dihedral_edges);
        me.pouch_pairs         = read_raw(cm.gpu_pouch_pairs);
        me.cage_bindings       = read_raw(cm.gpu_cage_bindings);
        me.tassel_bindings     = read_raw(cm.gpu_tassel_bindings);
        me.c2c_outer_indices   = read_raw(cm.gpu_c2c_outer_indices);
        me.island_outside      = read_raw(cm.gpu_island_outside);
        me.palette             = builder.Read(pal_buf, {.element_size = sizeof(math::mat4f), .element_count = std::max<std::size_t>(cm.frame_palette.size(), 1u)});

        me.pos             = write_raw(cm.gpu_sim_pos);
        me.prev_pos        = write_raw(cm.gpu_sim_prev_pos);
        me.vel             = write_raw(cm.gpu_sim_vel);
        me.skin_pos_prev   = write_raw(cm.gpu_skin_pos_prev);
        me.skin_pos_curr   = write_raw(cm.gpu_skin_pos_curr);
        me.skin_nrm_curr   = write_raw(cm.gpu_skin_nrm_curr);
        me.sim_nrm         = write_raw(cm.gpu_sim_nrm);
        me.sim_nrm_tmp     = write_raw(cm.gpu_sim_nrm_tmp);
        me.stretch_lambda  = write_raw(cm.gpu_stretch_lambda);
        me.slat_lambda     = write_raw(cm.gpu_slat_lambda);
        me.dihedral_lambda = write_raw(cm.gpu_dihedral_lambda);
        me.out_pos         = builder.Write(cm.frame_out_pos, {.element_size = 4, .element_count = v_bytes / 4});
        me.out_nrm         = builder.Write(cm.frame_out_nrm, {.element_size = 4, .element_count = v_bytes / 4});

        me.render_vcount   = cm.render_vcount;
        me.sim_vcount      = cm.sim_vcount;
        me.is_sleeve       = cm.is_sleeve ? 1u : 0u;
        me.num_islands     = cm.num_islands;
        me.cage_count      = static_cast<std::uint32_t>(cm.cage_bindings.size());
        me.tassel_count    = static_cast<std::uint32_t>(cm.tassel_bindings.size());
        me.c2c_outer_count = static_cast<std::uint32_t>(cm.c2c_outer_indices.size());
        me.palette_data    = cm.frame_palette;
    }

    // Pack collider pair upload snapshot
    std::vector<GpuColliderPair> col_upload(m_CurrColliders.size());
    for (std::size_t ci = 0; ci < m_CurrColliders.size(); ++ci) {
        const auto& c0 = m_PrevColliders[ci];
        const auto& c1 = m_CurrColliders[ci];
        col_upload[ci] = {
            .p0_prev_rad  = {c0.p0.x, c0.p0.y, c0.p0.z, c1.radius},
            .p1_prev_type = {c0.p1.x, c0.p1.y, c0.p1.z, std::bit_cast<float>(c1.shape_type)},
            .p0_curr_mask = {c1.p0.x, c1.p0.y, c1.p0.z, std::bit_cast<float>(static_cast<std::uint32_t>(c1.layer_mask))},
            .p1_curr_in   = {c1.p1.x, c1.p1.y, c1.p1.z, std::bit_cast<float>(c1.inside_bounds ? 1u : 0u)},
        };
    }

    builder.SetExecutor([pipelines       = m_GpuPipelines,
                         mesh_table_edge,
                         dp_edge,
                         col_edge,
                         hash_head_edge,
                         hash_next_edge,
                         c2c_snap_edge,
                         mesh_edges      = std::move(mesh_edges),
                         col_upload      = std::move(col_upload),
                         cmds            = std::move(cmds)](const rg::RenderGraph&, const rg::ComputePassNode& pass) {
        // 1. Upload colliders
        if (!col_upload.empty()) {
            auto mapped_col = pass.Resolve(col_edge).GetMappedSpan<GpuColliderPair>();
            std::memcpy(mapped_col.data(), col_upload.data(), col_upload.size() * sizeof(GpuColliderPair));
        }

        // 2. Upload palettes & assemble MeshBuffers table
        const auto col_handle       = pass.Resolve(col_edge).GetBindlessHandle();
        const auto hash_head_handle = pass.Resolve(hash_head_edge).GetBindlessHandle();
        const auto hash_next_handle = pass.Resolve(hash_next_edge).GetBindlessHandle();
        const auto c2c_snap_handle  = pass.Resolve(c2c_snap_edge).GetBindlessHandle();

        {
            auto mapped_mt = pass.Resolve(mesh_table_edge).GetMappedSpan<GpuMeshBuffers>();
            for (std::size_t m = 0; m < mesh_edges.size(); ++m) {
                const auto& me = mesh_edges[m];
                if (!me.palette_data.empty()) {
                    auto mapped_pal = pass.Resolve(me.palette).GetMappedSpan<math::mat4f>();
                    std::memcpy(mapped_pal.data(), me.palette_data.data(), me.palette_data.size() * sizeof(math::mat4f));
                }
                mapped_mt[m] = {
                    .bind_pos            = pass.Resolve(me.bind_pos).GetBindlessHandle(),
                    .bind_nrm            = pass.Resolve(me.bind_nrm).GetBindlessHandle(),
                    .blend_idx           = pass.Resolve(me.blend_idx).GetBindlessHandle(),
                    .blend_wgt           = pass.Resolve(me.blend_wgt).GetBindlessHandle(),
                    .render_meta         = pass.Resolve(me.render_meta).GetBindlessHandle(),
                    .sim_meta            = pass.Resolve(me.sim_meta).GetBindlessHandle(),
                    .sim_bind_pos        = pass.Resolve(me.sim_bind_pos).GetBindlessHandle(),
                    .sim_tris            = pass.Resolve(me.sim_tris).GetBindlessHandle(),
                    .incident_tris       = pass.Resolve(me.incident_tris).GetBindlessHandle(),
                    .sim_adj_ranges      = pass.Resolve(me.sim_adj_ranges).GetBindlessHandle(),
                    .sim_adj_indices     = pass.Resolve(me.sim_adj_indices).GetBindlessHandle(),
                    .stretch_constraints = pass.Resolve(me.stretch_constraints).GetBindlessHandle(),
                    .bend_constraints    = pass.Resolve(me.bend_constraints).GetBindlessHandle(),
                    .slat_constraints    = pass.Resolve(me.slat_constraints).GetBindlessHandle(),
                    .dihedral_edges      = pass.Resolve(me.dihedral_edges).GetBindlessHandle(),
                    .pouch_pairs         = pass.Resolve(me.pouch_pairs).GetBindlessHandle(),
                    .cage_bindings       = pass.Resolve(me.cage_bindings).GetBindlessHandle(),
                    .tassel_bindings     = pass.Resolve(me.tassel_bindings).GetBindlessHandle(),
                    .c2c_outer_indices   = pass.Resolve(me.c2c_outer_indices).GetBindlessHandle(),
                    .island_outside      = pass.Resolve(me.island_outside).GetBindlessHandle(),
                    .palette             = pass.Resolve(me.palette).GetBindlessHandle(),
                    .colliders           = col_handle,
                    .pos                 = pass.Resolve(me.pos).GetBindlessHandle(),
                    .prev_pos            = pass.Resolve(me.prev_pos).GetBindlessHandle(),
                    .vel                 = pass.Resolve(me.vel).GetBindlessHandle(),
                    .skin_pos_prev       = pass.Resolve(me.skin_pos_prev).GetBindlessHandle(),
                    .skin_pos_curr       = pass.Resolve(me.skin_pos_curr).GetBindlessHandle(),
                    .skin_nrm_curr       = pass.Resolve(me.skin_nrm_curr).GetBindlessHandle(),
                    .sim_nrm             = pass.Resolve(me.sim_nrm).GetBindlessHandle(),
                    .sim_nrm_tmp         = pass.Resolve(me.sim_nrm_tmp).GetBindlessHandle(),
                    .stretch_lambda      = pass.Resolve(me.stretch_lambda).GetBindlessHandle(),
                    .slat_lambda         = pass.Resolve(me.slat_lambda).GetBindlessHandle(),
                    .dihedral_lambda     = pass.Resolve(me.dihedral_lambda).GetBindlessHandle(),
                    .out_pos             = pass.Resolve(me.out_pos).GetBindlessHandle(),
                    .out_nrm             = pass.Resolve(me.out_nrm).GetBindlessHandle(),
                    .hash_head           = hash_head_handle,
                    .hash_next           = hash_next_handle,
                    .c2c_pos_snap        = c2c_snap_handle,
                    .render_vcount       = me.render_vcount,
                    .sim_vcount          = me.sim_vcount,
                    .is_sleeve           = me.is_sleeve,
                    .num_islands         = me.num_islands,
                    .cage_count          = me.cage_count,
                    .tassel_count        = me.tassel_count,
                    .c2c_outer_count     = me.c2c_outer_count,
                };
            }
        }

        // 3. Upload DispatchParams table
        const auto mesh_table_handle = pass.Resolve(mesh_table_edge).GetBindlessHandle();
        {
            auto mapped_dp = pass.Resolve(dp_edge).GetMappedSpan<GpuDispatchParams>();
            for (std::size_t idx = 0; idx < cmds.size(); ++idx) {
                auto dp       = cmds[idx].params;
                dp.mesh_table = mesh_table_handle;
                mapped_dp[idx] = dp;
            }
        }

        // 4. Record GPU Compute dispatches + intra-pass DX12 Enhanced UAV barriers
        auto&      cmd       = pass.GetCmd();
        const auto dp_handle = pass.Resolve(dp_edge).GetBindlessHandle();
        constexpr gfx::GlobalBarrier kUavBarrier{
            .src_access = gfx::BarrierAccess::ShaderWrite,
            .dst_access = gfx::BarrierAccess::ShaderRead | gfx::BarrierAccess::ShaderWrite,
            .src_stage  = gfx::PipelineStage::ComputeShader,
            .dst_stage  = gfx::PipelineStage::ComputeShader,
        };
        const std::span<const gfx::GlobalBarrier> barrier_span{&kUavBarrier, 1};

        for (std::size_t idx = 0; idx < cmds.size(); ++idx) {
            const auto& c = cmds[idx];
            cmd.SetPipeline(*pipelines[c.kernel]);
            cmd.PushBindlessMetaInfo({
                .handle        = dp_handle,
                .record_index  = static_cast<std::uint32_t>(idx),
                .record_stride = sizeof(GpuDispatchParams),
            });
            cmd.Dispatch({c.groups, 1u, 1u});
            if (c.barrier_after) {
                cmd.ResourceBarrier(barrier_span);
            }
        }
    });
    builder.Finish();
}

}  // namespace hitagi::examples::yachiyo
