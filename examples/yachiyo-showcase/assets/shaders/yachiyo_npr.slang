import bindless;

// Faithful Slang port of the Tsukuyomi VRChat Yachiyo shader family:
//   - GurukunShader/NPR (ID 439): dual painted lit/shadow maps, fwidth AA shadow step,
//     warm shadow border tint, face SDF (R/G left-right + B blend), hair MatCap + mask + RimLight,
//     distance-attenuated normal-extruded masked Outline pass.
//   - GurukunShader/NoOutline/NPR_Eye (ID 443): alpha-blended eye highlight/gradient overlay.
//   - GurukunShader/NoOutline/NPR_Eyebrow (ID 419): normal forward + optional through-hair overlay.
//   - GurukunShader/NPR_FakeShadow (ID 399): screen-offset bangs shadow with DstColor Zero & Stencil.

struct FrameConstant {
    row_major float4x4 view;
    row_major float4x4 projection;
    row_major float4x4 proj_view;
    float4 camera_pos;       // xyz = world camera pos
    float4 light_dir_world;  // xyz = normalized world direction TOWARD light
    float4 light_color;      // rgb = color, w = intensity
    float4 head_right;       // xyz = live animated Head bone world right axis
    float4 head_forward;     // xyz = live animated Head bone world forward axis
    float4 viewport;         // xy = width, height; zw = 1/width, 1/height
    float4 bg_top_color;     // rgb = backdrop top color
    float4 bg_bottom_color;  // rgb = backdrop bottom color
    uint   flags;            // bit0=sdf, bit1=matcap, bit2=rim, bit3=outline, bit4=fake_shadow, bit5=eyebrow_overlay
    float  eyebrow_alpha;
    float  outline_scale;
    float  ambient_boost;
};

struct InstanceConstant {
    row_major float4x4 model;
    row_major float4x4 normal_matrix;
};

struct MaterialConstant {
    float4 base_color;
    float4 shade_color;
    float4 shadow_border_color;
    float4 outline_color;
    float4 matcap_color;
    float4 rim_color;
    float4 fake_shadow_color;
    float4 fake_shadow_vec;      // xyz = local shadow vector, w = world shift magnitude

    float  shadow_border;
    float  shadow_blur;
    float  shadow_strength;
    float  shadow_border_range;

    float  outline_width;
    float  nearest_dist;
    float  farthest_dist;
    float  matcap_rotate;

    float  matcap_blur;
    float  rim_power;
    float  rim_inside_mask;
    float  rim_feather_off;

    uint   is_sdf;
    uint   use_matcap;
    uint   use_rim;
    uint   shader_kind;          // 0=NPR, 1=NPR_Eye, 2=NPR_Eyebrow, 3=NPR_FakeShadow
};

struct DrawBindings {
    hitagi::SimpleBuffer frame_constant;
    hitagi::SimpleBuffer instance_constant;
    hitagi::SimpleBuffer material_constant;
    hitagi::Texture      main_tex;
    hitagi::Texture      shade_tex;
    hitagi::Texture      sdf_tex;
    hitagi::Texture      outline_mask_tex;
    hitagi::Texture      matcap_tex;
    hitagi::Texture      matcap_mask_tex;
    hitagi::Sampler      sampler;
};

struct ResolveBindings {
    hitagi::Texture color;
};

struct VSInput {
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float2 uv       : TEXCOORD;
};

struct PSInput {
    float4 position       : SV_POSITION;
    float3 world_pos      : POSITION0;
    float3 world_normal   : NORMAL0;
    float3 view_normal    : NORMAL1;
    float2 uv             : TEXCOORD0;
};

static const float kPi = 3.14159265359;

// ---------------------------------------------------------------------------
// Backdrop Pass (Fullscreen Triangle)
// ---------------------------------------------------------------------------
struct BackdropVSOut {
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
};

BackdropVSOut VSBackdrop(uint id : SV_VertexID) {
    BackdropVSOut o;
    float2 pos = float2(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0);
    o.position = float4(pos, 1.0, 1.0);
    o.uv = pos * 0.5 + 0.5;
    return o;
}

float4 PSBackdrop(BackdropVSOut input) : SV_TARGET {
    const DrawBindings r = hitagi::load_bindless<DrawBindings>();
    const FrameConstant frame = r.frame_constant.load<FrameConstant>();
    float t = saturate(input.uv.y);
    float radial = 1.0 - saturate(length((input.uv - float2(0.5, 0.45)) * float2(1.4, 1.0)));
    float3 base_grad = lerp(frame.bg_bottom_color.rgb, frame.bg_top_color.rgb, pow(t, 0.85));
    // Subtle soft Tsukuyomi moonlight halo behind Yachiyo
    float3 halo = float3(0.10, 0.08, 0.16) * (radial * radial);
    return float4(saturate(base_grad + halo), 1.0);
}

// ---------------------------------------------------------------------------
// Shared Vertex Helper
// ---------------------------------------------------------------------------
PSInput TransformVertex(FrameConstant frame, InstanceConstant inst, VSInput input) {
    PSInput o;
    float4 wp = mul(inst.model, float4(input.position, 1.0));
    o.position     = mul(frame.proj_view, wp);
    o.world_pos    = wp.xyz;
    o.world_normal = normalize(mul(inst.normal_matrix, float4(input.normal, 0.0)).xyz);
    o.view_normal  = normalize(mul(frame.view, float4(o.world_normal, 0.0)).xyz);
    o.uv           = input.uv;
    return o;
}

// ---------------------------------------------------------------------------
// GurukunShader/NPR Forward Pass (439) & NPR_Eyebrow Forward Pass (419)
// ---------------------------------------------------------------------------
PSInput VSForward(VSInput input) {
    const DrawBindings r = hitagi::load_bindless<DrawBindings>();
    const FrameConstant frame = r.frame_constant.load<FrameConstant>();
    const InstanceConstant inst = r.instance_constant.load<InstanceConstant>();
    return TransformVertex(frame, inst, input);
}

float3 EvaluateGurukunNpr(DrawBindings r, FrameConstant frame, MaterialConstant mat, PSInput input, bool front) {
    SamplerState smp = r.sampler.load();
    float3 N = normalize(input.world_normal) * (front ? 1.0 : -1.0);
    float3 Nv = normalize(input.view_normal) * (front ? 1.0 : -1.0);
    float3 L = normalize(frame.light_dir_world.xyz);
    float3 V = normalize(frame.camera_pos.xyz - input.world_pos);

    float4 base_sample = hitagi::valid(r.main_tex.handle)
        ? r.main_tex.sample<float4>(smp, input.uv)
        : float4(1.0, 1.0, 1.0, 1.0);
    float4 shade_sample = hitagi::valid(r.shade_tex.handle)
        ? r.shade_tex.sample<float4>(smp, input.uv)
        : base_sample;

    float3 base_col  = base_sample.rgb * mat.base_color.rgb;
    float3 shade_col = shade_sample.rgb * mat.shade_color.rgb;

    // 1. Half-Lambert base lighting
    float half_lambert = saturate(dot(N, L) * 0.5 + 0.5);
    float lit_factor = half_lambert;

    // 2. Face SDF shadow (exact 439/310.asm lines 151-173)
    const bool enable_sdf = ((frame.flags & 1u) != 0u) && (mat.is_sdf != 0u) && hitagi::valid(r.sdf_tex.handle);
    if (enable_sdf) {
        float4 sdf = r.sdf_tex.sample<float4>(smp, input.uv);
        float2 hr_xz = frame.head_right.xz;
        float2 hf_xz = frame.head_forward.xz;
        float2 l_xz  = L.xz;
        float hf_len = length(hf_xz);
        float l_len  = length(l_xz);
        float2 hf_dir = hf_len > 1e-5 ? (hf_xz / hf_len) : float2(0.0, 1.0);
        float2 l_dir  = l_len  > 1e-5 ? (l_xz  / l_len)  : float2(0.0, 1.0);

        bool is_left = dot(l_xz, -hr_xz) < 0.0;
        float sdf_val = is_left ? sdf.g : sdf.r;
        float fwd_dot = dot(l_dir, hf_dir);
        float sdf_lit = saturate(fwd_dot * 0.5 + sdf_val * 0.5 + 0.25);
        lit_factor = lerp(sdf_lit, half_lambert, sdf.b);
    }

    // 3. Antialiased shadow step with ddx/ddy (exact 439/310.asm lines 174-190)
    float lo = saturate(mat.shadow_border - mat.shadow_blur * 0.5);
    float hi = saturate(mat.shadow_border + mat.shadow_blur * 0.5);
    float aa = abs(ddx(lit_factor)) + abs(ddy(lit_factor));
    float band = saturate((lit_factor - lo) / max(saturate(hi - lo + aa), 1e-5));
    float lit_weight = lerp(1.0, band, mat.shadow_strength);

    // 4. Warm shadow terminator border tint (skin / face subsurface line)
    float3 shaded = min(base_col, shade_col);
    if (mat.shadow_border_range > 1e-5) {
        float border_lo = saturate(lo - mat.shadow_border_range);
        float border_t = saturate((lit_factor - border_lo) / max(saturate(hi - border_lo + aa), 1e-5));
        shaded = lerp(shaded, base_col, border_t * mat.shadow_border_color.rgb);
    }

    // Light tint: preserve authored anime palette with subtle directional tint
    float3 light_tint = lerp(float3(1.0, 1.0, 1.0), frame.light_color.rgb, 0.35) * frame.light_color.w;
    float3 color = lerp(shaded, base_col, lit_weight) * light_tint;

    // 5. Hair MatCap (exact 439/313.asm lines 423-455: gold hairpins masked by tex_ycy_hair_hcm)
    const bool enable_matcap = ((frame.flags & 2u) != 0u) && (mat.use_matcap != 0u) && hitagi::valid(r.matcap_tex.handle);
    if (enable_matcap) {
        float2 mc_uv = Nv.xy * 0.5 + 0.5;
        float ang = mat.matcap_rotate * kPi;
        float s, c;
        sincos(ang, s, c);
        float2 centered = mc_uv - 0.5;
        float2 rot_uv = float2(centered.x * c - centered.y * s, centered.x * s + centered.y * c) + 0.5;
        float3 mc_sample = r.matcap_tex.sample_level<float4>(smp, rot_uv, mat.matcap_blur * 3.0).rgb;
        float mc_mask = hitagi::valid(r.matcap_mask_tex.handle)
            ? r.matcap_mask_tex.sample<float4>(smp, input.uv).g
            : 1.0;
        color += mc_sample * mat.matcap_color.rgb * light_tint * mc_mask;
    }

    // 6. Hair RimLight (subtle anime edge highlight)
    const bool enable_rim = ((frame.flags & 4u) != 0u) && (mat.use_rim != 0u);
    if (enable_rim) {
        float ndv = saturate(dot(N, V));
        float rim_exp = exp2(lerp(3.0, 0.0, mat.rim_power));
        float rim_raw = pow(1.0 - ndv, rim_exp);
        // Material 97 has _RimLight_InsideMask=1.0, _RimLight_FeatherOff=1.0 -> very restrained crisp grazing rim
        float rim_thresh = min(mat.rim_inside_mask, 0.86);
        float rim_w = smoothstep(rim_thresh - 0.04, rim_thresh + 0.04, rim_raw) * 0.18;
        color += mat.rim_color.rgb * light_tint * rim_w * lit_weight;
    }

    return saturate(color + base_col * frame.ambient_boost);
}

float4 PSForward(PSInput input, bool front : SV_IsFrontFace) : SV_TARGET {
    const DrawBindings r = hitagi::load_bindless<DrawBindings>();
    const FrameConstant frame = r.frame_constant.load<FrameConstant>();
    const MaterialConstant mat = r.material_constant.load<MaterialConstant>();
    return float4(EvaluateGurukunNpr(r, frame, mat, input, front), 1.0);
}

// ---------------------------------------------------------------------------
// GurukunShader/NPR Outline Pass (439 Pass 0, exact 439/18.asm)
// ---------------------------------------------------------------------------
PSInput VSOutline(VSInput input) {
    const DrawBindings r = hitagi::load_bindless<DrawBindings>();
    const FrameConstant frame = r.frame_constant.load<FrameConstant>();
    const InstanceConstant inst = r.instance_constant.load<InstanceConstant>();
    const MaterialConstant mat = r.material_constant.load<MaterialConstant>();

    float3 obj_origin = float3(inst.model[0][3], inst.model[1][3], inst.model[2][3]);
    float dist = length(frame.camera_pos.xyz - obj_origin);
    // UTS2 / GurukunShader smoothstep(_Farthest_Distance, _Nearest_Distance, dist)
    float denom = max(abs(mat.farthest_dist - mat.nearest_dist), 1e-4);
    float t = saturate((mat.farthest_dist - dist) / denom);
    float dist_factor = t * t * (3.0 - 2.0 * t);

    float mask = 1.0;
    if (hitagi::valid(r.outline_mask_tex.handle)) {
        SamplerState smp = r.sampler.load();
        mask = r.outline_mask_tex.sample_level<float4>(smp, input.uv, 0.0).r;
    }

    float width = ((frame.flags & 8u) != 0u)
        ? (mat.outline_width * 0.001 * dist_factor * mask * frame.outline_scale)
        : 0.0;

    // Slight distance-adaptive floor so silhouette stays legible when zoomed out
    float adaptive = max(1.0, dist * 0.45);
    float3 extruded = input.position + normalize(input.normal) * (width * adaptive);

    VSInput mod_in = input;
    mod_in.position = extruded;
    PSInput o = TransformVertex(frame, inst, mod_in);
    // Standard UTS2 / GurukunShader _Offset_Z depth bias away from camera (9mm):
    // Keeps outer silhouettes crisp while preventing thin concave cloth folds from punching dark outline blocks!
    float3 view_away = normalize(o.world_pos - frame.camera_pos.xyz);
    o.world_pos += view_away * 0.009;
    o.position = mul(frame.proj_view, float4(o.world_pos, 1.0));
    return o;
}

float4 PSOutline(PSInput input) : SV_TARGET {
    const DrawBindings r = hitagi::load_bindless<DrawBindings>();
    const FrameConstant frame = r.frame_constant.load<FrameConstant>();
    const MaterialConstant mat = r.material_constant.load<MaterialConstant>();
    if ((frame.flags & 8u) == 0u || mat.outline_width <= 0.0) discard;
    if (hitagi::valid(r.outline_mask_tex.handle)) {
        SamplerState smp = r.sampler.load();
        float mask = r.outline_mask_tex.sample<float4>(smp, input.uv).r;
        if (mask < 0.02) discard;
    }
    float3 light_tint = lerp(float3(1.0, 1.0, 1.0), frame.light_color.rgb, 0.35) * frame.light_color.w;
    return float4(saturate(mat.outline_color.rgb * light_tint), 1.0);
}

// ---------------------------------------------------------------------------
// GurukunShader/NoOutline/NPR_Eye Pass (443, exact 443/12.asm)
// ---------------------------------------------------------------------------
float4 PSEye(PSInput input) : SV_TARGET {
    const DrawBindings r = hitagi::load_bindless<DrawBindings>();
    const FrameConstant frame = r.frame_constant.load<FrameConstant>();
    SamplerState smp = r.sampler.load();
    float4 eye = r.main_tex.sample<float4>(smp, input.uv);
    float3 light_tint = lerp(float3(1.0, 1.0, 1.0), frame.light_color.rgb, 0.35) * frame.light_color.w;
    return float4(saturate(eye.rgb * light_tint), eye.a);
}

// ---------------------------------------------------------------------------
// GurukunShader/NoOutline/NPR_Eyebrow Through-Hair Overlay Pass (419 Pass 0)
// ---------------------------------------------------------------------------
float4 PSEyebrowOverlay(PSInput input, bool front : SV_IsFrontFace) : SV_TARGET {
    const DrawBindings r = hitagi::load_bindless<DrawBindings>();
    const FrameConstant frame = r.frame_constant.load<FrameConstant>();
    const MaterialConstant mat = r.material_constant.load<MaterialConstant>();
    if ((frame.flags & 32u) == 0u) discard;
    float3 col = EvaluateGurukunNpr(r, frame, mat, input, front);
    return float4(col, frame.eyebrow_alpha);
}

// ---------------------------------------------------------------------------
// GurukunShader/NPR_FakeShadow Pass (399, exact 399/1.asm & 399/30.asm)
// ---------------------------------------------------------------------------
PSInput VSFakeShadow(VSInput input) {
    const DrawBindings r = hitagi::load_bindless<DrawBindings>();
    const FrameConstant frame = r.frame_constant.load<FrameConstant>();
    const InstanceConstant inst = r.instance_constant.load<InstanceConstant>();
    const MaterialConstant mat = r.material_constant.load<MaterialConstant>();

    PSInput o = TransformVertex(frame, inst, input);

    // Transform _FakeShadowVector.xyz by model rotation + blend with light direction
    // Unity fake_shadow_vec = (-1.4, -3.0, 0.5, 0.005); convert X sign for RH
    float3 local_vec = float3(-mat.fake_shadow_vec.x, mat.fake_shadow_vec.y, mat.fake_shadow_vec.z);
    float3 world_vec = mul(inst.model, float4(local_vec, 0.0)).xyz;
    float wv_len = length(world_vec);
    float lv_len = length(local_vec);
    if (wv_len > 1e-5) world_vec = (world_vec / wv_len) * lv_len;

    float3 light_dir = normalize(frame.light_dir_world.xyz);
    // Offset shadow slightly opposite horizontal light direction + downward bangs bias
    float3 combined = world_vec + float3(light_dir.x, 0.0, light_dir.z);
    float c_len = length(combined);
    float3 world_shift = (c_len > 1e-5 ? (combined / c_len) : float3(0.0, -1.0, 0.0)) * mat.fake_shadow_vec.w;

    // Project world shift into clip XY and subtract (exact 399/1.asm: add o0.xy, -r0.xy, r1.xy)
    float2 clip_shift = mul(frame.proj_view, float4(world_shift, 0.0)).xy;
    o.position.xy -= clip_shift;
    return o;
}

float4 PSFakeShadow(PSInput input) : SV_TARGET {
    const DrawBindings r = hitagi::load_bindless<DrawBindings>();
    const FrameConstant frame = r.frame_constant.load<FrameConstant>();
    const MaterialConstant mat = r.material_constant.load<MaterialConstant>();
    if ((frame.flags & 16u) == 0u) discard;
    return mat.fake_shadow_color;
}

// ---------------------------------------------------------------------------
// 2x Supersampling Box Resolve Pass
// ---------------------------------------------------------------------------
struct ResolveVSOut {
    float4 position : SV_POSITION;
};

ResolveVSOut VSResolve(uint id : SV_VertexID) {
    ResolveVSOut o;
    o.position = float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0.0, 1.0);
    return o;
}

float4 PSResolve(ResolveVSOut input) : SV_TARGET {
    const ResolveBindings r = hitagi::load_bindless<ResolveBindings>();
    const uint2 origin = uint2(input.position.xy) * 2;
    float4 acc = float4(0.0, 0.0, 0.0, 0.0);
    [unroll] for (uint y = 0; y < 2; ++y) {
        [unroll] for (uint x = 0; x < 2; ++x) {
            acc += r.color.load<float4>(origin + uint2(x, y)) * 0.25;
        }
    }
    return acc;
}
