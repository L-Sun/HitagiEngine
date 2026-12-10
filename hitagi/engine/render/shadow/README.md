# Directional cascaded shadows

`render::shadow::ComputeDirectionalCascades` accepts the inverse camera projection-view matrix, matching positive near/far distances, and the world-space direction **toward** the light. Camera NDC depth follows the engine's `[-1, 1]` convention; returned shadow matrices directly produce `[0, 1]` depth. One to four splits interpolate uniform and logarithmic distances. A quantized enclosing sphere keeps XY scale stable, a one-texel guard preserves coverage after snapping, and `caster_margin` extends depth toward off-frustum casters.

`DirectionalShadowRenderer::Build(graph, {.draw_items = items, .cascades = cascades})` returns a D32 horizontal atlas and a storage buffer containing one `ShadowParameters` record. Geometry is opaque; alpha-cutout material evaluation is outside this pass. It supports the existing explicit deformed vertex stream and GPU skin pose inputs. Build copies transforms; graph imports retain geometry and parameter buffers through execution. Follow the graph owner's usual `ClearImportedResources()` retirement, and execute before another Build on this renderer.

The receiving pass declares shader reads of **both** returned handles. Resolve the access views during execution and put their handles into `ShadowSampleBindings`. Import `bindless` and `shadow_sampling` in Slang, load the parameter record, and call:

```slang
ShadowSampleBindings bindings = hitagi::load_bindless<ShadowSampleBindings>();
float visibility = directionalShadowPCF(
    bindings.atlas, bindings.parameters.load<ShadowParameters>(),
    world_position, positive_view_distance, depth_bias);
```

The function selects the cascade by positive camera view distance and performs a 3×3 manual depth comparison. Bias is in normalized shadow depth. Taps clamp to the selected tile, preventing adjacent cascade leakage; positions outside the covered frustum return full visibility.

The atlas deliberately uses the existing `Texture2D` bindless load contract (`hitagi/engine/assets/shaders/core/bindless.slang`), avoiding a new array texture/compare-sampler ABI across DX12, Vulkan and Metal. Tile resolution is 4–8192, with total atlas width limited to 16384 (four cascades therefore allow at most 4096 per tile). The pass uses a true depth-only graphics pipeline (`render_format = Format::UNKNOWN`, vertex shader only) and a depth-only RenderGraph pass with no color attachment.

`ValidateShaderLayouts` checks all CPU mirrors against Slang scalar storage reflection. Tests compile DXIL, SPIR-V and Metal shader targets; real device readback is exercised on DX12 and Vulkan. A Metal shader-target test is not a Metal device execution test.
