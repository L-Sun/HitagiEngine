# Composable postprocessing

`render::postprocess::PostProcessRenderer` borrows the device, bindings and compiler only while creating its pipeline. Graph callbacks retain the pipeline and copy per-request settings; the caller owns graph execution and output retention. It has no renderer, window or presentation dependency.

```cpp
render::postprocess::PostProcessRenderer post(device, bindings, compiler);
auto display = post.Build(graph, {
    .color = linear_scene_color,
    .bloom = true,
    .bloom_threshold = 1.0f,
    .bloom_strength = 0.1f,
    .tonemapping = render::postprocess::Tonemapping::ACES,
    .exposure = 1.0f,
    .encode_srgb = true,
    .fxaa = true,
});
```

Declare a downstream read or extraction of `display` to retain the chain. The output preserves input dimensions and uses RGBA32F; `encode_srgb=true` writes display-encoded values into that ordinary float texture. Do not apply an additional sRGB conversion when presenting those values. Disable encoding when another linear operation follows. `None` bypasses tone compression, so values may remain above one. Exposure is a linear multiplier, not stops.

Bloom thresholds each source texel, downsamples to ceil-half dimensions, applies separable five-tap blur and bilinearly upsamples into the scene before exposure/tonemapping. FXAA runs last using diagonal luminance, a contrast early-out and an edge-direction filter. Both optional effects omit their passes when disabled. Sampling clamps at image boundaries, including odd dimensions and the engine's native Texture1D representation of one-row images.

The shader uses raw storage records validated by `ReflectStorageStruct` and `Validate`. Tests exercise all three shader targets and DX12/Vulkan readback for curve values/monotonicity, display encoding, Bloom spread, and FXAA edge smoothing with unchanged flat regions.
