import bindless;
struct ShadowSampleBindings { hitagi::Texture atlas; hitagi::SimpleBuffer parameters; };
struct ShadowParameters {
    float4x4 matrices[4];
    float4 far_splits;
    uint count;
    uint resolution;
};
// Bias is expressed in shadow depth [0,1]. Outside the camera/light frustum is lit.
float directionalShadowPCF(hitagi::Texture atlas, ShadowParameters params, float3 world, float view_distance, float bias = 0.001) {
    uint cascade = 0;
    while (cascade < params.count && view_distance > params.far_splits[cascade]) ++cascade;
    if (cascade >= params.count) return 1;
    float4 projected = mul(params.matrices[cascade], float4(world, 1));
    float3 p = projected.xyz / projected.w;
    if (any(abs(p.xy) > 1) || p.z < 0 || p.z > 1) return 1;
    float2 uv = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    int2 pixel = int2(uv * params.resolution);
    float sum = 0;
    [unroll] for (int y = -1; y <= 1; ++y) [unroll] for (int x = -1; x <= 1; ++x) {
        int2 tap = clamp(pixel + int2(x,y), int2(0), int2(params.resolution - 1));
        tap.x += cascade * params.resolution;
        sum += p.z - bias <= atlas.load<float>(uint2(tap)) ? 1.0 : 0.0;
    }
    return sum / 9;
}
