import bindless;

struct UiPrimitive {
    float4 bounds;
    float4 clip_rect;
    float4 clip_radius;
    float4 corner_radius;
    float4 fill_color;
    float4 fill_color_end;
    float4 border_color;
    float4 shadow_color;
    float4 uv_rect;
    float4 style_params;
    float4 extra_params;
    uint kind;
    uint texture_index;
    uint sampler_nearest;
    uint _pad;
};
struct GpuUiPrimitive {
    UiPrimitive primitive;
    hitagi::Texture texture;
    hitagi::Sampler sampler;
    float4 texture_size;
};
struct UiFrameConstant {
    float4 display; // origin.xy, extent.zw, all in display pixels
};
struct UiBindlessInfo {
    hitagi::SimpleBuffer frame_constant;
    hitagi::SimpleBuffer primitives;
    uint primitive_offset;
    uint _pad;
};
struct UiVertex {
    float4 position : SV_Position;
    float2 pixel : TEXCOORD0;
    float2 uv : TEXCOORD1;
    nointerpolation uint instance : TEXCOORD2;
    nointerpolation uint fast_mode : TEXCOORD3;
};

UiVertex VSMain(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
    UiBindlessInfo bindings = hitagi::load_bindless<UiBindlessInfo>();
    UiFrameConstant frame = bindings.frame_constant.load<UiFrameConstant>();
    uint idx = bindings.primitive_offset + instance_id;
    GpuUiPrimitive gpu = bindings.primitives.load<GpuUiPrimitive>(idx * sizeof(GpuUiPrimitive));
    UiPrimitive p = gpu.primitive;
    const float2 corners[6] = {float2(0,0), float2(1,0), float2(1,1), float2(0,0), float2(1,1), float2(0,1)};
    const bool has_clip = p.clip_rect.z > p.clip_rect.x && p.clip_rect.w > p.clip_rect.y;
    const bool unrounded = all(p.corner_radius <= 0);
    const bool pixel_aligned = all(frac(p.bounds) == 0);
    uint fast_mode = 0;
    if (pixel_aligned && !has_clip && unrounded && p.bounds.z > 0 && p.bounds.w > 0) {
        if (p.kind == 2 && gpu.texture_size.y > 1) {
            fast_mode = 1; // Plain axis-aligned 2D image (e.g. 3D viewport)
        } else if (p.kind == 0 && p.style_params.x <= 0 && p.shadow_color.a <= 0 && p.extra_params.x == 0 && p.extra_params.y <= 0) {
            fast_mode = 2; // Flat axis-aligned rectangle
        }
    }
    float2 expand = fast_mode != 0 ? float2(0, 0) : float2(1, 1); // preserve the outer half of the antialiasing footprint
    if (p.kind == 0 && fast_mode == 0) {
        expand.x += abs(p.extra_params.x) * p.bounds.w * 0.5;
        if (p.shadow_color.a > 0)
            expand += max(p.style_params.y, 0) + abs(p.style_params.zw);
    }
    float2 corner = corners[vertex_id];
    float2 pixel = p.bounds.xy - expand + corner * (p.bounds.zw + 2 * expand);
    UiVertex output;
    output.position = float4((pixel - frame.display.xy) / frame.display.zw * float2(2,-2) + float2(-1,1), 0, 1);
    output.pixel = pixel;
    output.uv = lerp(p.uv_rect.xy, p.uv_rect.zw, corner);
    output.instance = idx;
    output.fast_mode = fast_mode;
    return output;
}

float roundedRect(float2 local, float2 size, float4 radii) {
    float2 centered = local - size * 0.5;
    float radius = centered.y < 0 ? (centered.x < 0 ? radii.x : radii.y)
                                  : (centered.x < 0 ? radii.w : radii.z);
    radius = clamp(radius, 0, max(0, min(size.x, size.y) * 0.5));
    float2 q = abs(centered) - size * 0.5 + radius;
    return length(max(q, 0)) + min(max(q.x, q.y), 0) - radius;
}
float coverage(float distance) {
    return saturate(0.5 - distance / max(fwidth(distance), 0.0001));
}
float rectDistance(UiPrimitive p, float2 pixel) {
    float2 local = pixel - p.bounds.xy;
    if (p.kind == 0) local.x -= p.extra_params.x * (local.y - p.bounds.w * 0.5);
    return roundedRect(local, p.bounds.zw, p.corner_radius);
}
float sliceCoordinate(float pixel, float extent, float sourceExtent, float before, float after) {
    before = max(before, 0);
    after = max(after, 0);
    float sourceScale = min(1.0, sourceExtent / max(before + after, 0.0001));
    before *= sourceScale;
    after *= sourceScale;
    float destScale = min(1.0, extent / max(before + after, 0.0001));
    float lo = before * destScale, hi = after * destScale;
    if (pixel < lo) return pixel / max(lo, 0.0001) * before / sourceExtent;
    if (pixel > extent - hi) return 1 - (extent - pixel) / max(hi, 0.0001) * after / sourceExtent;
    return (before + (pixel - lo) / max(extent - lo - hi, 0.0001) * (sourceExtent - before - after)) / sourceExtent;
}
float4 sampleUi(GpuUiPrimitive gpu, float2 uv) {
    // Draw batches are grouped by (texture, sampler), so descriptor indices are
    // dynamically uniform across every draw call (no NonUniformEXT waterfalling).
    if (gpu.texture_size.y == 1) {
        float x = saturate(uv.x) * gpu.texture_size.x - 0.5;
        int lo = int(floor(x)), end = int(gpu.texture_size.x) - 1;
        if (gpu.primitive.sampler_nearest != 0)
            return gpu.texture.load<float4>(uint(clamp(int(floor(x + 0.5)), 0, end)));
        return lerp(gpu.texture.load<float4>(uint(clamp(lo, 0, end))),
                    gpu.texture.load<float4>(uint(clamp(lo + 1, 0, end))), frac(x));
    }
    return gpu.texture.sample_level<float4>(gpu.sampler.load(), uv, 0);
}
float radialCoverage(float2 local, float2 size, float4 params) {
    const float tau = 6.28318530718;
    float2 center = local - size * 0.5;
    float radius = min(size.x, size.y) * 0.5;
    float radial = length(center);
    float mask = coverage(radial - radius);
    if (params.z > 0) mask *= coverage(clamp(params.z, 0, 1) * radius - radial);
    float sweep = abs(params.y);
    if (sweep >= tau) return mask;
    if (sweep <= 0) return 0;
    // Signed distance to the nearer angular boundary, including reflex sectors.
    float angle = atan2(center.y, center.x);
    float delta = (angle - params.x) * (params.y < 0 ? -1 : 1);
    delta = delta - floor(delta / tau) * tau;
    float edge = delta <= sweep ? -min(delta, sweep - delta) : min(delta - sweep, tau - delta);
    return mask * coverage(sin(clamp(edge, -1.5707963, 1.5707963)) * radial);
}

float4 PSMain(UiVertex input) : SV_Target {
    UiBindlessInfo bindings = hitagi::load_bindless<UiBindlessInfo>();
    if (input.fast_mode == 1) {
        GpuUiPrimitive gpu = bindings.primitives.load<GpuUiPrimitive>(input.instance * sizeof(GpuUiPrimitive));
        return gpu.primitive.fill_color * gpu.texture.sample_level<float4>(gpu.sampler.load(), input.uv, 0);
    }
    if (input.fast_mode == 2) {
        UiPrimitive p = bindings.primitives.load<UiPrimitive>(input.instance * sizeof(GpuUiPrimitive));
        float4 c = p.fill_color;
        c.a *= p.extra_params.z > 0 ? saturate(p.extra_params.z) : 1;
        return c;
    }
    GpuUiPrimitive gpu = bindings.primitives.load<GpuUiPrimitive>(input.instance * sizeof(GpuUiPrimitive));
    UiPrimitive p = gpu.primitive;
    if (p.bounds.z <= 0 || p.bounds.w <= 0) return 0;
    float clip = 1;
    if (p.clip_rect.z > p.clip_rect.x && p.clip_rect.w > p.clip_rect.y)
        clip = coverage(roundedRect(input.pixel - p.clip_rect.xy, p.clip_rect.zw - p.clip_rect.xy, p.clip_radius));
    float distance = p.kind == 1 ? 0.0 : rectDistance(p, input.pixel);
    float outer = p.kind == 1 ? 1.0 : coverage(distance);
    float2 local = input.pixel - p.bounds.xy;
    float4 color = p.fill_color;
    if (p.kind == 0) {
        if (p.extra_params.y > 0) color = lerp(color, p.fill_color_end, saturate(local.y / p.bounds.w));
        float inner = p.style_params.x > 0 ? coverage(distance + p.style_params.x) : outer;
        float border = max(outer - inner, 0);
        float alpha = color.a * inner + p.border_color.a * border;
        float3 rgb = color.rgb * color.a * inner + p.border_color.rgb * p.border_color.a * border;
        if (p.shadow_color.a > 0) {
            float shadowDistance = rectDistance(p, input.pixel - p.style_params.zw);
            float blur = max(p.style_params.y, 0);
            float shadow = blur > 0 ? 1 - smoothstep(-blur, blur, shadowDistance) : coverage(shadowDistance);
            float shadowAlpha = shadow * p.shadow_color.a * (1 - alpha);
            rgb += p.shadow_color.rgb * shadowAlpha;
            alpha += shadowAlpha;
        }
        color = float4(alpha > 0 ? rgb / alpha : float3(0), alpha);
        color.a *= p.extra_params.z > 0 ? saturate(p.extra_params.z) : 1;
    } else {
        if (p.kind == 1 || p.kind == 2 || p.kind == 3) {
            float2 unit = local / p.bounds.zw;
            if (p.kind == 3) {
                float2 source = max(abs(p.uv_rect.zw - p.uv_rect.xy) * gpu.texture_size.xy, 0.0001);
                unit.x = sliceCoordinate(local.x, p.bounds.z, source.x, p.extra_params.x, p.extra_params.z);
                unit.y = sliceCoordinate(local.y, p.bounds.w, source.y, p.extra_params.y, p.extra_params.w);
            }
            // Glyph coverage already includes its outline antialiasing. Sample the
            // zero-padded atlas outside the quad, without clamping edge texels or
            // multiplying by a second rounded-rectangle AA mask at its corners.
            float4 texel = sampleUi(gpu, lerp(p.uv_rect.xy, p.uv_rect.zw, p.kind == 1 ? unit : saturate(unit)));
            if (p.kind == 1) outer = 1;
            if (p.kind == 1) color.a *= texel.r;
            else color *= texel;
        } else if (p.kind == 4) {
            outer *= radialCoverage(local, p.bounds.zw, p.extra_params);
        }
        color.a *= outer;
    }
    color.a *= clip;
    return color;
}
