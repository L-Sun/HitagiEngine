import bindless;
struct PostProcessBindings {
    hitagi::Texture color;
    hitagi::Texture bloom;
    float4 source_size;
    float4 settings;
    uint operation;
    uint tonemapping;
    uint encode_srgb;
};
float4 VSMain(uint id : SV_VertexID) : SV_Position {
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0, 1);
}
float4 readColor(hitagi::Texture tex, int2 p, int2 size) {
    // TextureDesc infers native 1D textures when height is one, including the
    // last bloom level. Match that view dimension instead of issuing a 2D load.
    if (size.y == 1) return tex.load<float4>(uint(clamp(p.x, 0, size.x - 1)));
    return tex.load<float4>(uint2(clamp(p, int2(0), size - 1)));
}
float4 linearColor(hitagi::Texture tex, float2 p, int2 size) {
    int2 base = int2(floor(p));
    float2 f = frac(p);
    return lerp(lerp(readColor(tex, base, size), readColor(tex, base + int2(1,0), size), f.x),
                lerp(readColor(tex, base + int2(0,1), size), readColor(tex, base + 1, size), f.x), f.y);
}
float luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float3 displayEncode(float3 c) {
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(max(c, 0), 1.0 / 2.4) - 0.055);
}
float4 PSMain(float4 position : SV_Position) : SV_Target {
    PostProcessBindings b = hitagi::load_bindless<PostProcessBindings>();
    int2 size = int2(b.source_size.xy), p = int2(position.xy);
    if (b.operation == 0) {
        float3 sum = 0;
        [unroll] for (int y = 0; y < 2; ++y) [unroll] for (int x = 0; x < 2; ++x) {
            float3 c = max(readColor(b.color, p * 2 + int2(x,y), size).rgb, 0);
            float bright = max(c.r, max(c.g, c.b));
            sum += c * max(bright - b.settings.x, 0) / max(bright, 0.00001);
        }
        return float4(sum * 0.25, 1);
    }
    if (b.operation == 1 || b.operation == 2) {
        float4 sum = 0;
        const float weights[5] = {0.0625, 0.25, 0.375, 0.25, 0.0625};
        [unroll] for (int i = -2; i <= 2; ++i)
            sum += readColor(b.color, p + (b.operation == 1 ? int2(i,0) : int2(0,i)), size) * weights[i+2];
        return sum;
    }
    float4 center = readColor(b.color, p, size);
    if (b.operation == 3) {
        float3 c = max(center.rgb, 0);
        if (b.settings.y > 0) {
            int2 glowSize = (size + 1) / 2;
            c += linearColor(b.bloom, (float2(p) + 0.5) * float2(glowSize) / float2(size) - 0.5, glowSize).rgb * b.settings.y;
        }
        c *= b.settings.z;
        if (b.tonemapping == 1) c = saturate((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14));
        if (b.tonemapping == 2) c = c / (1 + c);
        if (b.encode_srgb != 0) c = displayEncode(c);
        return float4(c, center.a);
    }
    // FXAA: estimate edge direction from diagonal luminance and filter along it.
    float nw = luma(readColor(b.color,p+int2(-1,-1),size).rgb);
    float ne = luma(readColor(b.color,p+int2(1,-1),size).rgb);
    float sw = luma(readColor(b.color,p+int2(-1,1),size).rgb);
    float se = luma(readColor(b.color,p+int2(1,1),size).rgb);
    float m = luma(center.rgb);
    float lo = min(m,min(min(nw,ne),min(sw,se))), hi = max(m,max(max(nw,ne),max(sw,se)));
    if (hi - lo < max(0.0312, hi * 0.125)) return center;
    float2 dir = float2(-((nw+ne)-(sw+se)), (nw+sw)-(ne+se));
    float reduce = max((nw+ne+sw+se) * (0.25 * 0.125), 0.0078125);
    dir = clamp(dir / (min(abs(dir.x),abs(dir.y)) + reduce), -8.0, 8.0);
    float3 a = 0.5 * (linearColor(b.color,float2(p)+dir*(-1.0/6.0),size).rgb + linearColor(b.color,float2(p)+dir*(1.0/6.0),size).rgb);
    float3 c = a * 0.5 + 0.25 * (linearColor(b.color,float2(p)-dir*0.5,size).rgb + linearColor(b.color,float2(p)+dir*0.5,size).rgb);
    float lum = luma(c);
    return float4(lum < lo || lum > hi ? a : c, center.a);
}
