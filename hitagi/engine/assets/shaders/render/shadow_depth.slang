import bindless;
import shadow_sampling;
struct ShadowDraw { float4x4 matrix; };
float4 VSMain(float3 position : POSITION) : SV_Position {
    return mul(hitagi::load_bindless<ShadowDraw>().matrix, float4(position, 1));
}
