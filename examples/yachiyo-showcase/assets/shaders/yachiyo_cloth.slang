import bindless;

static const float kPi    = 3.14159265358979323846;
static const float kTwoPi = 6.28318530717958647692;
static const uint  kHashTableSize = 4096u;
static const float kHashCellSize  = 0.052;

struct JointMatrix {
    row_major float4x4 value;
};

struct GpuSimParticle {
    uint  rep_render;      // 0
    uint  island_id;       // 4
    float inv_mass;        // 8
    float sim_mask;        // 12
    float anim_compliance; // 16
    float max_deviation;   // 20
    uint  tri_offset;      // 24
    uint  tri_count;       // 28
    uint  lra_anchor;      // 32 (0xFFFFFFFF if none)
    float lra_max_len;     // 36
    uint  _pad0;           // 40
    uint  _pad1;           // 44
}; // 48 bytes

struct GpuRenderVertMeta {
    uint role;          // 0: 0=rigid, 1=outer proxy, 2=cage inner, 3=tassel
    uint render_to_sim; // 4: valid when role==1
}; // 8 bytes

struct GpuDistConstraint {
    uint  i;          // 0
    uint  j;          // 4
    float rest_len;   // 8
    float compliance; // 12
}; // 16 bytes

struct GpuDihedralEdge {
    uint  a;             // 0
    uint  b;             // 4
    uint  opp0;          // 8
    uint  opp1;          // 12
    float bind_dihedral; // 16
    float compliance;    // 20
    uint  _pad0;         // 24
    uint  _pad1;         // 28
}; // 32 bytes

struct GpuPouchPair {
    uint  front_idx; // 0
    uint  back_idx;  // 4
    float min_dist;  // 8
    float max_dist;  // 12
}; // 16 bytes

struct GpuCageBinding {
    uint  render_v;   // 0
    uint  sim_a;      // 4
    uint  sim_b;      // 8
    uint  sim_c;      // 12
    float bary_u;     // 16
    float bary_v;     // 20
    float bary_w;     // 24
    float off_t;      // 28
    float off_b;      // 32
    float off_n;      // 36
    float nrm_t;      // 40
    float nrm_b;      // 44
    float nrm_n;      // 48
    float skin_blend; // 52: 0=exact skinned arm/cuff, 1=100% single-sheet cage cloth
    uint  _pad1;      // 56
    uint  _pad2;      // 60
}; // 64 bytes

struct GpuTasselBinding {
    uint render_v;   // 0
    uint anchor_sim; // 4
}; // 8 bytes

struct GpuColliderPair {
    float4 p0_prev_rad;  // xyz = p0_prev, w = radius
    float4 p1_prev_type; // xyz = p1_prev, w = asfloat(shape_type)
    float4 p0_curr_mask; // xyz = p0_curr, w = asfloat(layer_mask)
    float4 p1_curr_in;   // xyz = p1_curr, w = asfloat(inside_bounds)
}; // 64 bytes

struct MeshBuffers {
    // Static / per-frame read-only buffers (22 x 16 = 352 bytes)
    hitagi::SimpleBuffer bind_pos;
    hitagi::SimpleBuffer bind_nrm;
    hitagi::SimpleBuffer blend_idx;
    hitagi::SimpleBuffer blend_wgt;
    hitagi::SimpleBuffer render_meta;
    hitagi::SimpleBuffer sim_meta;
    hitagi::SimpleBuffer sim_bind_pos;
    hitagi::SimpleBuffer sim_tris;
    hitagi::SimpleBuffer incident_tris;
    hitagi::SimpleBuffer sim_adj_ranges;
    hitagi::SimpleBuffer sim_adj_indices;
    hitagi::SimpleBuffer stretch_constraints;
    hitagi::SimpleBuffer bend_constraints;
    hitagi::SimpleBuffer slat_constraints;
    hitagi::SimpleBuffer dihedral_edges;
    hitagi::SimpleBuffer pouch_pairs;
    hitagi::SimpleBuffer cage_bindings;
    hitagi::SimpleBuffer tassel_bindings;
    hitagi::SimpleBuffer c2c_outer_indices;
    hitagi::SimpleBuffer island_outside;
    hitagi::SimpleBuffer palette;
    hitagi::SimpleBuffer colliders;

    // Persistent / frame RW state buffers (16 x 16 = 256 bytes)
    hitagi::RWSimpleBuffer pos;
    hitagi::RWSimpleBuffer prev_pos;
    hitagi::RWSimpleBuffer vel;
    hitagi::RWSimpleBuffer skin_pos_prev;
    hitagi::RWSimpleBuffer skin_pos_curr;
    hitagi::RWSimpleBuffer skin_nrm_curr;
    hitagi::RWSimpleBuffer sim_nrm;
    hitagi::RWSimpleBuffer sim_nrm_tmp;
    hitagi::RWSimpleBuffer stretch_lambda;
    hitagi::RWSimpleBuffer slat_lambda;
    hitagi::RWSimpleBuffer dihedral_lambda;
    hitagi::RWSimpleBuffer out_pos;
    hitagi::RWSimpleBuffer out_nrm;
    hitagi::RWSimpleBuffer hash_head;
    hitagi::RWSimpleBuffer hash_next;
    hitagi::RWSimpleBuffer c2c_pos_snap;

    // Scalar counts (32 bytes)
    uint render_vcount;
    uint sim_vcount;
    uint is_sleeve;
    uint num_islands;
    uint cage_count;
    uint tassel_count;
    uint c2c_outer_count;
    uint _pad_counts;
}; // 640 bytes (16-byte aligned)

static const uint kMeshBuffersStride = 640u;

struct DispatchParams {
    hitagi::SimpleBuffer mesh_table; // 0..15
    uint  mesh_id;                   // 16
    uint  other_mesh_id;             // 20
    uint  batch_offset;              // 24
    uint  batch_count;               // 28
    uint  flags;                     // 32
    float dt_sub;                    // 36
    float inv_dt2;                   // 40
    float alpha_t;                   // 44
    float prev_alpha_t;              // 48
    float param0;                    // 52
    float param1;                    // 56
    uint  collider_count;            // 60
}; // 64 bytes

uint atomic_exchange_u32(hitagi::RWSimpleBuffer buf, uint byte_offset, uint value) {
    DescriptorHandle<RWByteAddressBuffer> raw = DescriptorHandle<RWByteAddressBuffer>(uint2(buf.handle.index, 0));
    uint prev = 0u;
    raw.InterlockedExchange(byte_offset, value, prev);
    return prev;
}

uint hash_coord(int3 c) {
    uint h = (asuint(c.x) * 73856093u) ^ (asuint(c.y) * 19349663u) ^ (asuint(c.z) * 83492791u);
    return h & (kHashTableSize - 1u);
}

void skin_point(MeshBuffers mb, uint rv, float3 bp, float3 bn, out float3 out_p, out float3 out_n) {
    uint4  bi = mb.blend_idx.load<uint4>(rv * 16u);
    float4 bw = mb.blend_wgt.load<float4>(rv * 16u);

    float3 p = float3(0.0, 0.0, 0.0);
    float3 n = float3(0.0, 0.0, 0.0);
    float  wsum = 0.0;
    [unroll]
    for (uint k = 0u; k < 4u; ++k) {
        float w = bw[k];
        if (w <= 1e-6) continue;
        float4x4 M = mb.palette.load<JointMatrix>(bi[k] * 64u).value;
        p += mul(M, float4(bp, 1.0)).xyz * w;
        n += mul(M, float4(bn, 0.0)).xyz * w;
        wsum += w;
    }
    if (wsum > 1e-6) {
        p /= wsum;
        float nl = length(n);
        n = (nl > 1e-5) ? (n / nl) : bn;
    } else {
        p = bp;
        n = bn;
    }
    out_p = p;
    out_n = n;
}

void skin_vertex(MeshBuffers mb, uint rv, out float3 out_p, out float3 out_n) {
    float3 bp = mb.bind_pos.load<float3>(rv * 12u);
    float3 bn = mb.bind_nrm.load<float3>(rv * 12u);
    skin_point(mb, rv, bp, bn, out_p, out_n);
}

bool build_smooth_tri_frame(
    float3 a, float3 b, float3 c,
    float3 na, float3 nb, float3 nc,
    float u, float v, float w,
    out float3 T, out float3 B, out float3 N)
{
    float3 e1 = b - a;
    float3 e2 = c - a;
    float3 n  = na * u + nb * v + nc * w;
    float  nl = length(n);
    if (nl < 1e-6) {
        n  = cross(e1, e2);
        nl = length(n);
        if (nl < 1e-8) {
            T = float3(1, 0, 0); B = float3(0, 1, 0); N = float3(0, 0, 1);
            return false;
        }
    }
    N = n / nl;

    float3 t_raw = e1 - N * dot(e1, N);
    float  tl    = length(t_raw);
    if (tl < 1e-6) {
        t_raw = e2 - N * dot(e2, N);
        tl    = length(t_raw);
        if (tl < 1e-6) {
            T = float3(1, 0, 0); B = float3(0, 1, 0);
            return false;
        }
    }
    T = t_raw / tl;
    B = cross(N, T);
    return true;
}

// 1. Skin proxy representative vertices (flags & 1: copy_to_prev; else Reset init)
[numthreads(64, 1, 1)]
void CSSkinProxy(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    uint s = tid.x;
    if (s >= mb.sim_vcount) return;

    GpuSimParticle meta = mb.sim_meta.load<GpuSimParticle>(s * 48u);
    float3 sbp = mb.sim_bind_pos.load<float4>(s * 16u).xyz;
    float3 sbn = mb.bind_nrm.load<float3>(meta.rep_render * 12u);
    float3 p, n;
    skin_point(mb, meta.rep_render, sbp, sbn, p, n);

    if ((dp.flags & 1u) != 0u) {
        float4 old_curr = mb.skin_pos_curr.load<float4>(s * 16u);
        mb.skin_pos_prev.store<float4>(old_curr, s * 16u);
        mb.skin_pos_curr.store<float4>(float4(p, 0.0), s * 16u);
        mb.skin_nrm_curr.store<float4>(float4(n, 0.0), s * 16u);
    } else {
        float4 pf = float4(p, 0.0);
        mb.skin_pos_prev.store<float4>(pf, s * 16u);
        mb.skin_pos_curr.store<float4>(pf, s * 16u);
        mb.skin_nrm_curr.store<float4>(float4(n, 0.0), s * 16u);
        mb.pos.store<float4>(pf, s * 16u);
        mb.prev_pos.store<float4>(pf, s * 16u);
        mb.vel.store<float4>(float4(0.0, 0.0, 0.0, 0.0), s * 16u);
    }
}

// 2. Skin rigid (role==0), tassel (role==3), and pinned outer proxy (role==1 & inv_mass==0) render vertices
[numthreads(64, 1, 1)]
void CSSkinRenderStatic(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    uint v = tid.x;
    if (v >= mb.render_vcount) return;

    GpuRenderVertMeta rm = mb.render_meta.load<GpuRenderVertMeta>(v * 8u);
    bool should_skin = (rm.role == 0u || rm.role == 3u || (rm.role == 2u && mb.is_sleeve != 0u));
    if (!should_skin && rm.role == 1u) {
        GpuSimParticle sm = mb.sim_meta.load<GpuSimParticle>(rm.render_to_sim * 48u);
        if (sm.inv_mass == 0.0) should_skin = true;
    }
    if (!should_skin) return;

    float3 p, n;
    skin_vertex(mb, v, p, n);
    mb.out_pos.store<float3>(p, v * 12u);
    mb.out_nrm.store<float3>(n, v * 12u);
}

// 3. Deterministic area-weighted vertex normals via incident-triangle CSR (zero atomics!)
// flags & 1: normalize with fallback to skin_nrm_curr; else store raw area-weighted sum
[numthreads(64, 1, 1)]
void CSComputeAreaNormals(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    uint s = tid.x;
    if (s >= mb.sim_vcount) return;

    GpuSimParticle meta = mb.sim_meta.load<GpuSimParticle>(s * 48u);
    float3 acc = float3(0.0, 0.0, 0.0);
    for (uint k = 0u; k < meta.tri_count; ++k) {
        uint  t   = mb.incident_tris.load<uint>((meta.tri_offset + k) * 4u);
        uint4 tri = mb.sim_tris.load<uint4>(t * 16u);
        float3 pa = mb.pos.load<float4>(tri.x * 16u).xyz;
        float3 pb = mb.pos.load<float4>(tri.y * 16u).xyz;
        float3 pc = mb.pos.load<float4>(tri.z * 16u).xyz;
        acc += cross(pb - pa, pc - pa);
    }

    if ((dp.flags & 1u) != 0u) {
        float nl = length(acc);
        float3 n = (nl > 1e-6) ? (acc / nl) : mb.skin_nrm_curr.load<float4>(s * 16u).xyz;
        mb.sim_nrm.store<float4>(float4(n, 0.0), s * 16u);
    } else {
        mb.sim_nrm.store<float4>(float4(acc, 0.0), s * 16u);
    }
}

// 4. Anisotropic silk aerodynamics + gravity prediction + kinematic interpolation
// flags & 8: Reset equilibrium mode (vel_damp = param0); flags & 16: Zero vel & sync prev_pos
[numthreads(64, 1, 1)]
void CSPredictAndAero(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    uint s = tid.x;
    if (s >= mb.sim_vcount) return;

    float3 p = mb.pos.load<float4>(s * 16u).xyz;
    if ((dp.flags & 16u) != 0u) {
        mb.prev_pos.store<float4>(float4(p, 0.0), s * 16u);
        mb.vel.store<float4>(float4(0.0, 0.0, 0.0, 0.0), s * 16u);
        return;
    }

    GpuSimParticle meta = mb.sim_meta.load<GpuSimParticle>(s * 48u);
    bool is_reset = (dp.flags & 8u) != 0u;

    if (meta.inv_mass == 0.0) {
        if (!is_reset) {
            float3 sp0 = mb.skin_pos_prev.load<float4>(s * 16u).xyz;
            float3 sp1 = mb.skin_pos_curr.load<float4>(s * 16u).xyz;
            float3 kp  = lerp(sp0, sp1, dp.alpha_t);
            mb.prev_pos.store<float4>(float4(p, 0.0), s * 16u);
            mb.pos.store<float4>(float4(kp, 0.0), s * 16u);
            mb.vel.store<float4>(float4(0.0, 0.0, 0.0, 0.0), s * 16u);
        }
        return;
    }

    float3 v = mb.vel.load<float4>(s * 16u).xyz;
    float  g_scale = (mb.is_sleeve != 0u) ? 1.0 : 0.85;
    float3 gravity = float3(0.0, -9.81 * g_scale, 0.0);

    if (is_reset) {
        float vel_damp = dp.param0;
        mb.prev_pos.store<float4>(float4(p, 0.0), s * 16u);
        v = (v + gravity * dp.dt_sub) * vel_damp;
        p += v * dp.dt_sub;
        mb.pos.store<float4>(float4(p, 0.0), s * 16u);
        mb.vel.store<float4>(float4(v, 0.0), s * 16u);
    } else {
        float k_quad = (mb.is_sleeve != 0u) ? 15.0 : 12.0;
        float k_lin  = (mb.is_sleeve != 0u) ? 6.8  : 4.5;
        float k_tan  = (mb.is_sleeve != 0u) ? 1.75 : 1.60;
        float damp_t = exp(-k_tan * dp.dt_sub);

        float3 rn = mb.sim_nrm.load<float4>(s * 16u).xyz;
        float  nl = length(rn);
        if (nl < 1e-7) {
            v *= damp_t;
        } else {
            float3 n      = rn / nl;
            float  vn     = dot(v, n);
            float3 v_tan  = v - n * vn;
            float  damp_n = exp(-(k_quad * abs(vn) + k_lin) * dp.dt_sub);
            v = v_tan * damp_t + n * (vn * damp_n);
        }

        mb.prev_pos.store<float4>(float4(p, 0.0), s * 16u);
        v += gravity * dp.dt_sub;
        p += v * dp.dt_sub;
        mb.pos.store<float4>(float4(p, 0.0), s * 16u);
        mb.vel.store<float4>(float4(v, 0.0), s * 16u);
    }
}

// 5. Graph-colored XPBD Distance Constraints (stretch & horizontal bamboo slats)
// flags & 1: first_iter (zero input lambda); flags & 2: blend_seam_rest; flags & 4: use slat_constraints/slat_lambda
[numthreads(64, 1, 1)]
void CSSolveDistanceBatch(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    if (tid.x >= dp.batch_count) return;
    MeshBuffers mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);

    uint idx = dp.batch_offset + tid.x;
    bool first_iter = (dp.flags & 1u) != 0u;
    bool blend_seam = (dp.flags & 2u) != 0u;
    bool is_slat    = (dp.flags & 4u) != 0u;

    GpuDistConstraint      c       = is_slat ? mb.slat_constraints.load<GpuDistConstraint>(idx * 16u)
                                             : mb.stretch_constraints.load<GpuDistConstraint>(idx * 16u);
    hitagi::RWSimpleBuffer lam_buf = is_slat ? mb.slat_lambda : mb.stretch_lambda;

    GpuSimParticle mi = mb.sim_meta.load<GpuSimParticle>(c.i * 48u);
    GpuSimParticle mj = mb.sim_meta.load<GpuSimParticle>(c.j * 48u);
    float wi   = mi.inv_mass;
    float wj   = mj.inv_mass;
    float wsum = wi + wj;
    if (wsum <= 0.0) {
        if (first_iter) lam_buf.store<float>(0.0, idx * 4u);
        return;
    }

    float3 pi   = mb.pos.load<float4>(c.i * 16u).xyz;
    float3 pj   = mb.pos.load<float4>(c.j * 16u).xyz;
    float3 diff = pi - pj;
    float  len2 = dot(diff, diff);
    if (len2 < 1e-12) {
        if (first_iter) lam_buf.store<float>(0.0, idx * 4u);
        return;
    }

    float len   = sqrt(len2);
    float inv_l = 1.0 / len;

    float eff_rest = c.rest_len;
    if (blend_seam) {
        float avg_m = 0.5 * (mi.sim_mask + mj.sim_mask);
        if (avg_m < 0.45) {
            float3 si = mb.skin_pos_curr.load<float4>(c.i * 16u).xyz;
            float3 sj = mb.skin_pos_curr.load<float4>(c.j * 16u).xyz;
            float  skin_len = length(si - sj);
            float  clamped  = clamp(skin_len, c.rest_len * 0.76, c.rest_len * 1.26);
            float  blend    = clamp((0.45 - avg_m) / 0.35, 0.0, 1.0);
            eff_rest = c.rest_len * (1.0 - blend) + clamped * blend;
        }
    }

    float lam   = first_iter ? 0.0 : lam_buf.load<float>(idx * 4u);
    float C     = len - eff_rest;
    float alpha = c.compliance * dp.inv_dt2;
    float gamma = dp.param0;

    float3 previ  = mb.prev_pos.load<float4>(c.i * 16u).xyz;
    float3 prevj  = mb.prev_pos.load<float4>(c.j * 16u).xyz;
    float3 rel_dp = (pi - previ) - (pj - prevj);
    float  v_rel  = dot(diff, rel_dp) * inv_l;

    float dlam = (-C - alpha * lam - gamma * v_rel) / ((1.0 + gamma) * wsum + alpha);
    lam_buf.store<float>(lam + dlam, idx * 4u);

    float3 corr = diff * (dlam * inv_l);
    if (wi > 0.0) mb.pos.store<float4>(float4(pi + corr * wi, 0.0), c.i * 16u);
    if (wj > 0.0) mb.pos.store<float4>(float4(pj - corr * wj, 0.0), c.j * 16u);
}

// 6. Graph-colored Unilateral Tension-Only 2/4-Hop Skip Constraints (0% resistance to vertical folding)
[numthreads(64, 1, 1)]
void CSSolveUnilateralBatch(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    if (tid.x >= dp.batch_count) return;
    MeshBuffers mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);

    uint idx = dp.batch_offset + tid.x;
    GpuDistConstraint c = mb.bend_constraints.load<GpuDistConstraint>(idx * 16u);

    float wi   = mb.sim_meta.load<GpuSimParticle>(c.i * 48u).inv_mass;
    float wj   = mb.sim_meta.load<GpuSimParticle>(c.j * 48u).inv_mass;
    float wsum = wi + wj;
    if (wsum <= 0.0) return;

    float3 pi   = mb.pos.load<float4>(c.i * 16u).xyz;
    float3 pj   = mb.pos.load<float4>(c.j * 16u).xyz;
    float3 diff = pi - pj;
    float  len2 = dot(diff, diff);
    if (len2 <= c.rest_len * c.rest_len) return;

    float  len  = sqrt(len2);
    float3 corr = diff * ((len - c.rest_len) / (len * wsum));
    if (wi > 0.0) mb.pos.store<float4>(float4(pi - corr * wi, 0.0), c.i * 16u);
    if (wj > 0.0) mb.pos.store<float4>(float4(pj + corr * wj, 0.0), c.j * 16u);
}

// 7. Graph-colored Bridson/Macklin Orthotropic Signed Dihedral Bending with Rayleigh Angular Damping
// flags & 1: first_iter (zero input lambda); param0: rayleigh_gamma
[numthreads(64, 1, 1)]
void CSSolveDihedralBatch(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    if (tid.x >= dp.batch_count) return;
    MeshBuffers mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);

    uint idx = dp.batch_offset + tid.x;
    bool first_iter = (dp.flags & 1u) != 0u;
    GpuDihedralEdge ie = mb.dihedral_edges.load<GpuDihedralEdge>(idx * 32u);

    float w1 = mb.sim_meta.load<GpuSimParticle>(ie.a * 48u).inv_mass;
    float w2 = mb.sim_meta.load<GpuSimParticle>(ie.b * 48u).inv_mass;
    float w3 = mb.sim_meta.load<GpuSimParticle>(ie.opp0 * 48u).inv_mass;
    float w4 = mb.sim_meta.load<GpuSimParticle>(ie.opp1 * 48u).inv_mass;
    if (w1 + w2 + w3 + w4 <= 0.0) {
        if (first_iter) mb.dihedral_lambda.store<float>(0.0, idx * 4u);
        return;
    }

    float3 p1 = mb.pos.load<float4>(ie.a * 16u).xyz;
    float3 p2 = mb.pos.load<float4>(ie.b * 16u).xyz;
    float3 p3 = mb.pos.load<float4>(ie.opp0 * 16u).xyz;
    float3 p4 = mb.pos.load<float4>(ie.opp1 * 16u).xyz;

    float3 e  = p2 - p1;
    float  e2 = dot(e, e);
    if (e2 < 1.6e-5) {
        if (first_iter) mb.dihedral_lambda.store<float>(0.0, idx * 4u);
        return;
    }
    float el = sqrt(e2);

    float3 n1 = cross(e, p3 - p1);
    float3 n2 = cross(p4 - p1, e);
    float  a1 = length(n1);
    float  a2 = length(n2);
    if (a1 < 2.0e-5 || a2 < 2.0e-5) {
        if (first_iter) mb.dihedral_lambda.store<float>(0.0, idx * 4u);
        return;
    }

    float h13 = dot(p3 - p1, e) / e2;
    float h14 = dot(p4 - p1, e) / e2;
    if (abs(h13) > 2.2 || abs(h14) > 2.2) {
        if (first_iter) mb.dihedral_lambda.store<float>(0.0, idx * 4u);
        return;
    }

    float3 u1   = n1 / a1;
    float3 u2   = n2 / a2;
    float  c_th = clamp(dot(u1, u2), -1.0, 1.0);
    float  s_th = dot(cross(u1, u2), e / el);
    float  th   = atan2(s_th, c_th);

    float C = th - ie.bind_dihedral;
    if (C > kPi) C -= kTwoPi;
    else if (C < -kPi) C += kTwoPi;

    float k1  = el / a1;
    float k2  = el / a2;
    float h23 = 1.0 - h13;
    float h24 = 1.0 - h14;

    float3 g3 = u1 * (-k1);
    float3 g4 = u2 * (-k2);
    float3 g1 = u1 * (h23 * k1) + u2 * (h24 * k2);
    float3 g2 = u1 * (h13 * k1) + u2 * (h14 * k2);

    float S = w1 * dot(g1, g1) + w2 * dot(g2, g2) + w3 * dot(g3, g3) + w4 * dot(g4, g4);
    if (S < 1e-9) {
        if (first_iter) mb.dihedral_lambda.store<float>(0.0, idx * 4u);
        return;
    }

    float3 prev1 = mb.prev_pos.load<float4>(ie.a * 16u).xyz;
    float3 prev2 = mb.prev_pos.load<float4>(ie.b * 16u).xyz;
    float3 prev3 = mb.prev_pos.load<float4>(ie.opp0 * 16u).xyz;
    float3 prev4 = mb.prev_pos.load<float4>(ie.opp1 * 16u).xyz;

    float dth   = dot(g1, p1 - prev1) + dot(g2, p2 - prev2) + dot(g3, p3 - prev3) + dot(g4, p4 - prev4);
    float lam   = first_iter ? 0.0 : mb.dihedral_lambda.load<float>(idx * 4u);
    float alpha = ie.compliance * dp.inv_dt2;
    float gamma = dp.param0;
    float dlam  = (-C - alpha * lam - gamma * dth) / ((1.0 + gamma) * S + alpha);

    mb.dihedral_lambda.store<float>(lam + dlam, idx * 4u);
    if (w1 > 0.0) mb.pos.store<float4>(float4(p1 + g1 * (w1 * dlam), 0.0), ie.a * 16u);
    if (w2 > 0.0) mb.pos.store<float4>(float4(p2 + g2 * (w2 * dlam), 0.0), ie.b * 16u);
    if (w3 > 0.0) mb.pos.store<float4>(float4(p3 + g3 * (w3 * dlam), 0.0), ie.opp0 * 16u);
    if (w4 > 0.0) mb.pos.store<float4>(float4(p4 + g4 * (w4 * dlam), 0.0), ie.opp1 * 16u);
}

// 8. Combined Overdamped AnimDrive + Skirt LRA Geodesic Tether + XPBD Velocity Update
// flags & 8: is_reset; param1: max_speed (3.0 reset, 6.0 step)
[numthreads(64, 1, 1)]
void CSAnimDriveLraVel(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    uint s = tid.x;
    if (s >= mb.sim_vcount) return;

    GpuSimParticle meta = mb.sim_meta.load<GpuSimParticle>(s * 48u);
    if (meta.inv_mass == 0.0) return;

    float3 p    = mb.pos.load<float4>(s * 16u).xyz;
    float3 prev = mb.prev_pos.load<float4>(s * 16u).xyz;
    bool   is_reset = (dp.flags & 8u) != 0u;

    // (c) Overdamped AnimDrive
    if (meta.anim_compliance > 0.0) {
        if (is_reset) {
            float3 kp     = mb.skin_pos_curr.load<float4>(s * 16u).xyz;
            float3 r_star = p - kp;
            float  w0_sq  = meta.inv_mass / meta.anim_compliance;
            float3 r_next = r_star / (1.0 + w0_sq * dp.dt_sub * dp.dt_sub);
            float  rlen   = length(r_next);
            if (rlen > meta.max_deviation) r_next *= (meta.max_deviation / rlen);
            p = kp + r_next;
        } else {
            float  kZeta   = (mb.is_sleeve != 0u) ? 1.25 : 1.35;
            float3 sp0     = mb.skin_pos_prev.load<float4>(s * 16u).xyz;
            float3 sp1     = mb.skin_pos_curr.load<float4>(s * 16u).xyz;
            float3 kp_prev = lerp(sp0, sp1, dp.prev_alpha_t);
            float3 kp_curr = lerp(sp0, sp1, dp.alpha_t);
            float3 r_prev  = prev - kp_prev;
            float3 r_star  = p - kp_curr;
            float  w0_sq   = meta.inv_mass / meta.anim_compliance;
            float  w0      = sqrt(w0_sq);
            float  damp_dt   = 2.0 * kZeta * w0 * dp.dt_sub;
            float  stiff_dt2 = w0_sq * dp.dt_sub * dp.dt_sub;
            float3 r_next    = (r_star + r_prev * damp_dt) / (1.0 + damp_dt + stiff_dt2);
            float  rlen      = length(r_next);
            if (rlen > meta.max_deviation) r_next *= (meta.max_deviation / rlen);
            p = kp_curr + r_next;
        }
    }

    // (d) Skirt LRA Geodesic Tether (anchor is pinned inv_mass==0, read-only!)
    if (mb.is_sleeve == 0u && meta.lra_anchor != 0xFFFFFFFFu) {
        float3 pa       = mb.pos.load<float4>(meta.lra_anchor * 16u).xyz;
        float3 sk_p     = mb.skin_pos_curr.load<float4>(s * 16u).xyz;
        float3 sk_a     = mb.skin_pos_curr.load<float4>(meta.lra_anchor * 16u).xyz;
        float  skin_len = length(sk_p - sk_a);
        float  lim      = max(meta.lra_max_len * 1.10, skin_len * 1.12);
        float3 diff     = p - pa;
        float  d2       = dot(diff, diff);
        if (d2 > lim * lim) {
            p = pa + diff * (lim / sqrt(d2));
        }
    }

    // (e) XPBD Velocity update BEFORE collision stabilization
    float3 v   = (p - prev) / dp.dt_sub;
    float  spd = length(v);
    float  max_spd = dp.param1;
    if (spd > max_spd) v *= (max_spd / spd);

    mb.pos.store<float4>(float4(p, 0.0), s * 16u);
    mb.vel.store<float4>(float4(v, 0.0), s * 16u);
}

// 9. Graph-colored Velocity-Free Inelastic Front <-> Back Sleeve Pouch Stabilization
// param0: relax (0.45 reset, 0.42 step)
[numthreads(64, 1, 1)]
void CSSolveSleevePouchBatch(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    if (tid.x >= dp.batch_count) return;
    MeshBuffers mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);

    uint idx = dp.batch_offset + tid.x;
    GpuPouchPair pp = mb.pouch_pairs.load<GpuPouchPair>(idx * 16u);

    float wf   = mb.sim_meta.load<GpuSimParticle>(pp.front_idx * 48u).inv_mass;
    float wb   = mb.sim_meta.load<GpuSimParticle>(pp.back_idx * 48u).inv_mass;
    float wsum = wf + wb;
    if (wsum <= 0.0) return;

    float3 pf = mb.pos.load<float4>(pp.front_idx * 16u).xyz;
    float3 pb = mb.pos.load<float4>(pp.back_idx * 16u).xyz;
    float3 vf = mb.vel.load<float4>(pp.front_idx * 16u).xyz;
    float3 vb = mb.vel.load<float4>(pp.back_idx * 16u).xyz;

    float3 nf_raw = mb.sim_nrm.load<float4>(pp.front_idx * 16u).xyz;
    float3 nb_raw = mb.sim_nrm.load<float4>(pp.back_idx * 16u).xyz;
    float  lf = length(nf_raw);
    float  lb = length(nb_raw);
    float3 ns = (lf > 1e-7 ? (nf_raw / lf) : float3(0.0, 0.0, 1.0)) -
                (lb > 1e-7 ? (nb_raw / lb) : float3(0.0, 0.0, -1.0));
    float lns = length(ns);
    float relax = dp.param0;

    if (lns > 1e-5) {
        ns /= lns;
        float h = dot(pf - pb, ns);
        if (h < pp.min_dist) {
            // Strictly 1-to-1 gentle unilateral anti-crossing guard (cohesion handled smoothly inside XPBD solver!)
            float push = min((pp.min_dist - h) * relax, 0.0012);
            if (wf > 0.0) pf += ns * (push * (wf / wsum));
            if (wb > 0.0) pb -= ns * (push * (wb / wsum));
            float vn = dot(vf - vb, ns);
            if (vn < 0.0) {
                if (wf > 0.0) vf -= ns * (vn * (wf / wsum));
                if (wb > 0.0) vb += ns * (vn * (wb / wsum));
            }
        }
    }

    if (wf > 0.0) {
        mb.pos.store<float4>(float4(pf, 0.0), pp.front_idx * 16u);
        mb.vel.store<float4>(float4(vf, 0.0), pp.front_idx * 16u);
    }
    if (wb > 0.0) {
        mb.pos.store<float4>(float4(pb, 0.0), pp.back_idx * 16u);
        mb.vel.store<float4>(float4(vb, 0.0), pp.back_idx * 16u);
    }
}

// 10. Clear GPU Spatial Hash Table (4096 buckets)
[numthreads(64, 1, 1)]
void CSHashClear(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= kHashTableSize) return;
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    mb.hash_head.store<uint>(0xFFFFFFFFu, tid.x * 4u);
}

// 11. Build GPU Spatial Hash for Skirt Proxy Particles + Snapshot pos for race-free CSC2CSkirt
[numthreads(64, 1, 1)]
void CSHashBuild(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp  = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    skt = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    uint s = tid.x;
    if (s >= skt.sim_vcount) return;

    float4 pf = skt.pos.load<float4>(s * 16u);
    skt.c2c_pos_snap.store<float4>(pf, s * 16u);

    int3 cell = int3(floor(pf.xyz / kHashCellSize));
    uint b    = hash_coord(cell);
    uint old_head = atomic_exchange_u32(skt.hash_head, b * 4u, s);
    skt.hash_next.store<uint>(old_head, s * 4u);
}

// 12. Skirt Multi-Layer Smooth Weighted Contact Plane (reads c2c_pos_snap & sim_nrm_tmp -> 100% race-free!)
// param0: relax (0.65 reset, 0.45 step)
[numthreads(64, 1, 1)]
void CSC2CSkirt(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp  = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    skt = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    if (tid.x >= skt.c2c_outer_count) return;

    uint           si   = skt.c2c_outer_indices.load<uint>(tid.x * 4u);
    GpuSimParticle meta = skt.sim_meta.load<GpuSimParticle>(si * 48u);
    float  mask       = meta.sim_mask;
    float  layer_dist = 0.002 + 0.0045 * mask * mask;
    float3 ps         = skt.c2c_pos_snap.load<float4>(si * 16u).xyz;
    float3 ns         = skt.sim_nrm_tmp.load<float4>(si * 16u).xyz;
    uint   ia         = meta.island_id;
    uint   num_isl    = skt.num_islands;

    int3 c0 = int3(floor(ps / kHashCellSize));
    static const float kLayerRadius  = 0.032;
    static const float kLayerRadius2 = kLayerRadius * kLayerRadius;

    float3 avg_p = float3(0.0, 0.0, 0.0);
    float3 avg_n = float3(0.0, 0.0, 0.0);
    float  w_tot = 0.0;

    for (int dx = -1; dx <= 1; ++dx) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dz = -1; dz <= 1; ++dz) {
                uint b = hash_coord(c0 + int3(dx, dy, dz));
                uint e = skt.hash_head.load<uint>(b * 4u);
                uint guard = 0u;
                while (e != 0xFFFFFFFFu && guard < 128u) {
                    ++guard;
                    uint ib = skt.sim_meta.load<GpuSimParticle>(e * 48u).island_id;
                    if (ia != ib && skt.island_outside.load<uint>((ia * num_isl + ib) * 4u) != 0u) {
                        float3 nj = skt.sim_nrm_tmp.load<float4>(e * 16u).xyz;
                        if (dot(ns, nj) >= 0.30) {
                            float3 pj   = skt.c2c_pos_snap.load<float4>(e * 16u).xyz;
                            float3 diff = ps - pj;
                            float  d2   = dot(diff, diff);
                            if (d2 < kLayerRadius2) {
                                float d = sqrt(d2);
                                float t = 1.0 - d / kLayerRadius;
                                float w = t * t;
                                avg_p += pj * w;
                                avg_n += nj * w;
                                w_tot += w;
                            }
                        }
                    }
                    e = skt.hash_next.load<uint>(e * 4u);
                }
            }
        }
    }

    if (w_tot > 1e-6) {
        float3 pk = avg_p / w_tot;
        float  nl = length(avg_n);
        if (nl > 1e-5) {
            float3 nk = avg_n / nl;
            float  h  = dot(ps - pk, nk);
            if (h < layer_dist && h > -0.045) {
                float pen = min(layer_dist - h, 0.008) * (dp.param0 * 0.50);
                ps += nk * pen;
                float3 vs = skt.vel.load<float4>(si * 16u).xyz;
                float  vn = dot(vs, nk);
                if (vn < 0.0) vs -= nk * vn;
                skt.pos.store<float4>(float4(ps, 0.0), si * 16u);
                skt.vel.store<float4>(float4(vs, 0.0), si * 16u);
            }
        }
    }
}

// 13. Sleeve <-> Live Skirt Smooth Gaussian-Weighted Signed-Normal Contact Plane
// mesh_id = sleeve, other_mesh_id = skirt, param0 = relax
[numthreads(64, 1, 1)]
void CSC2CSleeve(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp  = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    slv = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    MeshBuffers    skt = dp.mesh_table.load<MeshBuffers>(dp.other_mesh_id * kMeshBuffersStride);
    uint si = tid.x;
    if (si >= slv.sim_vcount) return;

    if (slv.sim_meta.load<GpuSimParticle>(si * 48u).inv_mass == 0.0) return;

    float3 ps = slv.pos.load<float4>(si * 16u).xyz;
    int3   c0 = int3(floor(ps / kHashCellSize));

    static const float kSleeveRadius    = 0.052;
    static const float kSleeveRadius2   = kSleeveRadius * kSleeveRadius;
    static const float kSleeveSkirtDist = 0.032;
    static const float kClothFriction   = 0.22;

    float3 avg_p = float3(0.0, 0.0, 0.0);
    float3 avg_n = float3(0.0, 0.0, 0.0);
    float3 avg_v = float3(0.0, 0.0, 0.0);
    float  w_tot = 0.0;

    for (int dx = -1; dx <= 1; ++dx) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dz = -1; dz <= 1; ++dz) {
                uint b = hash_coord(c0 + int3(dx, dy, dz));
                uint e = skt.hash_head.load<uint>(b * 4u);
                uint guard = 0u;
                while (e != 0xFFFFFFFFu && guard < 128u) {
                    ++guard;
                    float3 pj   = skt.pos.load<float4>(e * 16u).xyz;
                    float3 diff = ps - pj;
                    float  d2   = dot(diff, diff);
                    if (d2 < kSleeveRadius2) {
                        float d = sqrt(d2);
                        float t = 1.0 - d / kSleeveRadius;
                        float w = t * t;
                        avg_p += pj * w;
                        avg_n += skt.sim_nrm_tmp.load<float4>(e * 16u).xyz * w;
                        avg_v += skt.vel.load<float4>(e * 16u).xyz * w;
                        w_tot += w;
                    }
                    e = skt.hash_next.load<uint>(e * 4u);
                }
            }
        }
    }

    if (w_tot > 1e-6) {
        float3 pk = avg_p / w_tot;
        float  nl = length(avg_n);
        if (nl > 1e-5) {
            float3 nk = avg_n / nl;
            float3 vk = avg_v / w_tot;
            float  h  = dot(ps - pk, nk);
            if (h < kSleeveSkirtDist && h > -0.065) {
                float relax = dp.param0;
                float pen   = min(kSleeveSkirtDist - h, 0.0028) * relax;
                ps += nk * pen;
                float3 vs   = slv.vel.load<float4>(si * 16u).xyz;
                float3 vrel = vs - vk;
                float  vn   = dot(vrel, nk);
                if (vn < 0.0) vs -= nk * vn;
                float3 vt = vrel - nk * dot(vrel, nk);
                vs -= vt * (kClothFriction * relax);
                slv.pos.store<float4>(float4(ps, 0.0), si * 16u);
                slv.vel.store<float4>(float4(vs, 0.0), si * 16u);
            }
        }
    }
}

// 14. Velocity-Free Inelastic Interpolated Body Capsule/Sphere Collision Stabilization
// param0: relax (0.70 reset, 0.45 step); param1: friction (0.30 reset, 0.28 step)
[numthreads(64, 1, 1)]
void CSBodyCollide(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    uint s = tid.x;
    if (s >= mb.sim_vcount) return;

    if (mb.sim_meta.load<GpuSimParticle>(s * 48u).inv_mass == 0.0) return;

    float3 p = mb.pos.load<float4>(s * 16u).xyz;
    float3 v = mb.vel.load<float4>(s * 16u).xyz;

    uint  my_bit   = (mb.is_sleeve != 0u) ? 1u : 2u;
    float p_rad    = (mb.is_sleeve != 0u) ? 0.020 : 0.014;
    float relax    = dp.param0;
    float friction = clamp(dp.param1, 0.0, 0.85);
    bool  is_reset = (dp.flags & 8u) != 0u;
    float alpha_t  = is_reset ? 1.0 : dp.alpha_t;

    for (uint ci = 0u; ci < dp.collider_count; ++ci) {
        GpuColliderPair c = mb.colliders.load<GpuColliderPair>(ci * 64u);
        uint layer_mask = asuint(c.p0_curr_mask.w);
        if ((layer_mask & my_bit) == 0u) continue;
        if (asuint(c.p1_curr_in.w) != 0u) continue; // inside_bounds

        uint   shape_type = asuint(c.p1_prev_type.w);
        float  col_radius = c.p0_prev_rad.w;
        float3 p0         = lerp(c.p0_prev_rad.xyz, c.p0_curr_mask.xyz, alpha_t);
        float3 p1         = lerp(c.p1_prev_type.xyz, c.p1_curr_in.xyz, alpha_t);

        float3 normal = float3(0.0, 1.0, 0.0);
        float  pen    = 0.0;
        float  min_d  = col_radius + p_rad;

        if (shape_type == 0u) {
            float3 diff  = p - p0;
            float  dist2 = dot(diff, diff);
            if (dist2 < min_d * min_d) {
                float dist = sqrt(max(dist2, 1e-12));
                normal = (dist > 1e-5) ? (diff / dist) : float3(0.0, 1.0, 0.0);
                pen    = min_d - dist;
            }
        } else if (shape_type == 1u) {
            float3 seg   = p1 - p0;
            float  seg2  = dot(seg, seg);
            float  t     = (seg2 > 1e-8) ? clamp(dot(p - p0, seg) / seg2, 0.0, 1.0) : 0.0;
            float3 close = p0 + seg * t;
            float3 diff  = p - close;
            float  dist2 = dot(diff, diff);
            if (dist2 < min_d * min_d) {
                float dist = sqrt(max(dist2, 1e-12));
                normal = (dist > 1e-5) ? (diff / dist) : float3(0.0, 1.0, 0.0);
                pen    = min_d - dist;
            }
        }

        if (pen > 0.0) {
            float max_push = is_reset ? 0.012 : 0.005;
            p += normal * min(pen * relax, max_push);
            float vn = dot(v, normal);
            if (vn < 0.0) v -= normal * vn;
            float3 vt = v - normal * dot(v, normal);
            v -= vt * friction;
        }
    }

    mb.pos.store<float4>(float4(p, 0.0), s * 16u);
    mb.vel.store<float4>(float4(v, 0.0), s * 16u);
}

// 15. 1-Ring Laplacian Normal Smoothing (ping-pong: flags & 1 == 0 reads sim_nrm -> writes sim_nrm_tmp; else reverse)
[numthreads(64, 1, 1)]
void CSSmoothNormals(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    uint s = tid.x;
    if (s >= mb.sim_vcount) return;

    bool src_is_tmp = (dp.flags & 1u) != 0u;
    hitagi::RWSimpleBuffer src = src_is_tmp ? mb.sim_nrm_tmp : mb.sim_nrm;
    hitagi::RWSimpleBuffer dst = src_is_tmp ? mb.sim_nrm : mb.sim_nrm_tmp;

    float3 n0  = src.load<float4>(s * 16u).xyz;
    float3 acc = (mb.is_sleeve != 0u) ? (n0 * 0.5) : (n0 * 1.5);
    uint2  rng = mb.sim_adj_ranges.load<uint2>(s * 8u);
    for (uint k = 0u; k < rng.y; ++k) {
        uint   nb = mb.sim_adj_indices.load<uint>((rng.x + k) * 4u);
        float3 nn = src.load<float4>(nb * 16u).xyz;
        if (mb.is_sleeve != 0u || dot(n0, nn) > 0.0) acc += nn;
    }
    float  nl  = length(acc);
    float3 res = (nl > 1e-6) ? (acc / nl) : n0;
    dst.store<float4>(float4(res, 0.0), s * 16u);
}

// 16. Write live OuterProxy dynamic vertices directly into out_pos & out_nrm (reads sim_nrm_tmp)
[numthreads(64, 1, 1)]
void CSWriteProxyOut(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    uint v = tid.x;
    if (v >= mb.render_vcount) return;

    GpuRenderVertMeta rm = mb.render_meta.load<GpuRenderVertMeta>(v * 8u);
    if (rm.role != 1u) return;
    uint s = rm.render_to_sim;
    if (mb.sim_meta.load<GpuSimParticle>(s * 48u).inv_mass <= 0.0) return;

    mb.out_pos.store<float3>(mb.pos.load<float4>(s * 16u).xyz, v * 12u);
    mb.out_nrm.store<float3>(mb.sim_nrm_tmp.load<float4>(s * 16u).xyz, v * 12u);
}

// 17. Reconstruct ALL BoundInner & Single-Sheet Mid-Surface Sleeve vertices via Smooth Barycentric Triangle Frame
// + Curvature-Adaptive Anti-Caustic Thickness Compression + Seamless Arm Skin Blend!
[numthreads(64, 1, 1)]
void CSDeformCage(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    if (tid.x >= mb.cage_count) return;

    GpuCageBinding cb = mb.cage_bindings.load<GpuCageBinding>(tid.x * 64u);
    float3 pa = mb.pos.load<float4>(cb.sim_a * 16u).xyz;
    float3 pb = mb.pos.load<float4>(cb.sim_b * 16u).xyz;
    float3 pc = mb.pos.load<float4>(cb.sim_c * 16u).xyz;
    float4 na4 = mb.sim_nrm_tmp.load<float4>(cb.sim_a * 16u);
    float4 nb4 = mb.sim_nrm_tmp.load<float4>(cb.sim_b * 16u);
    float4 nc4 = mb.sim_nrm_tmp.load<float4>(cb.sim_c * 16u);

    float3 T, B, N;
    float3 base = pa * cb.bary_u + pb * cb.bary_v + pc * cb.bary_w;
    float3 op, on;
    if (build_smooth_tri_frame(pa, pb, pc, na4.xyz, nb4.xyz, nc4.xyz, cb.bary_u, cb.bary_v, cb.bary_w, T, B, N)) {
        float kappa       = na4.w * cb.bary_u + nb4.w * cb.bary_v + nc4.w * cb.bary_w;
        float thick_scale = (mb.is_sleeve != 0u) ? clamp(1.0 / (1.0 + abs(cb.off_n) * kappa * 2.2), 0.25, 1.0) : 1.0;
        op = base + T * cb.off_t + B * cb.off_b + N * (cb.off_n * thick_scale);
        float3 n  = T * cb.nrm_t + B * cb.nrm_b + N * cb.nrm_n;
        float  nl = length(n);
        on = (nl > 1e-5) ? (n / nl) : (-N);
    } else {
        op = base;
        on = na4.xyz;
    }

    if (cb.skin_blend < 0.999) {
        float3 sp = mb.out_pos.load<float3>(cb.render_v * 12u);
        float3 sn = mb.out_nrm.load<float3>(cb.render_v * 12u);
        op = lerp(sp, op, cb.skin_blend);
        float3 bn = lerp(sn, on, cb.skin_blend);
        float  bl = length(bn);
        on = (bl > 1e-5) ? (bn / bl) : on;
    }
    mb.out_pos.store<float3>(op, cb.render_v * 12u);
    mb.out_nrm.store<float3>(on, cb.render_v * 12u);
}

// 18. Apply zero-lever-arm cloth displacement to 3D braided UnderSleeveRibbon tassels
[numthreads(64, 1, 1)]
void CSDeformTassels(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    if (tid.x >= mb.tassel_count) return;

    GpuTasselBinding tb = mb.tassel_bindings.load<GpuTasselBinding>(tid.x * 8u);
    float3 delta = mb.pos.load<float4>(tb.anchor_sim * 16u).xyz -
                   mb.skin_pos_curr.load<float4>(tb.anchor_sim * 16u).xyz;
    float3 cur   = mb.out_pos.load<float3>(tb.render_v * 12u);
    mb.out_pos.store<float3>(cur + delta, tb.render_v * 12u);
}

// 19. Compute local 1-ring normal curvature kappa -> stored in sim_nrm_tmp[s].w for anti-caustic thickness compression
[numthreads(64, 1, 1)]
void CSComputeCurvature(uint3 tid : SV_DispatchThreadID) {
    DispatchParams dp = hitagi::load_bindless<DispatchParams>();
    MeshBuffers    mb = dp.mesh_table.load<MeshBuffers>(dp.mesh_id * kMeshBuffersStride);
    uint s = tid.x;
    if (s >= mb.sim_vcount) return;

    float3 p0  = mb.pos.load<float4>(s * 16u).xyz;
    float3 n0  = mb.sim_nrm_tmp.load<float4>(s * 16u).xyz;
    uint2  rng = mb.sim_adj_ranges.load<uint2>(s * 8u);
    float  k_max = 0.0;
    for (uint k = 0u; k < rng.y; ++k) {
        uint   nb = mb.sim_adj_indices.load<uint>((rng.x + k) * 4u);
        float3 dp_v = mb.pos.load<float4>(nb * 16u).xyz - p0;
        float  d2   = dot(dp_v, dp_v);
        if (d2 > 1e-6) {
            float3 n1 = mb.sim_nrm_tmp.load<float4>(nb * 16u).xyz;
            float  kn = abs(dot(n1 - n0, dp_v)) / d2;
            k_max = max(k_max, kn);
        }
    }
    mb.sim_nrm_tmp.store<float>(k_max, s * 16u + 12u);
}
