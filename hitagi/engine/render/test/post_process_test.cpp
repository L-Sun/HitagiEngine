#include "test_macros.hpp"
import interop.gtest;
import std;
import core;
import gfx;
import math;
import render;
import utils;
using namespace hitagi;
using namespace hitagi::render::postprocess;

TEST(PostProcessShaderTest, AllTargetLayoutsAndEntries) {
    gfx::ShaderCompiler compiler("PostProcess ABI");
    for (auto target : {gfx::ShaderTarget::DXIL, gfx::ShaderTarget::SPIRV, gfx::ShaderTarget::Metal}) {
        auto program = compiler.LoadProgram({.modules = {{.name = "post_process", .path = "engine://shaders/render/post_process.slang"}}}, target);
        EXPECT_NO_THROW(ValidateShaderLayout(*program));
        EXPECT_NO_THROW(program->Compile("VSMain", gfx::ShaderType::Vertex));
        EXPECT_NO_THROW(program->Compile("PSMain", gfx::ShaderType::Pixel));
    }
}
class PostProcessTest : public testing::TestWithParam<gfx::Device::Type> {};
#ifdef _WIN32
INSTANTIATE_TEST_SUITE_P(Backends, PostProcessTest, testing::Values(gfx::Device::Type::DX12, gfx::Device::Type::Vulkan));
#else
INSTANTIATE_TEST_SUITE_P(Backends, PostProcessTest, testing::Values(gfx::Device::Type::Vulkan));
#endif
namespace post_process_test {
auto Run(gfx::Device& device, gfx::CommandQueues& queues, gfx::BindlessUtils& bindings, PostProcessRenderer& renderer,
         std::span<const math::vec4f> pixels, unsigned width, unsigned height, PostProcessRequest request) -> core::Buffer {
    auto            input  = gfx::Texture::Create(device, queues, bindings, {.width = width, .height = height, .format = gfx::Format::R32G32B32A32_FLOAT, .usages = gfx::TextureUsageFlags::SRV | gfx::TextureUsageFlags::CopyDst}, std::as_bytes(pixels));
    auto            output = gfx::Texture::Create(device, queues, bindings, {.width = width, .height = height, .format = gfx::Format::R32G32B32A32_FLOAT, .usages = gfx::TextureUsageFlags::CopyDst | gfx::TextureUsageFlags::CopySrc});
    rg::RenderGraph graph(device, queues, bindings);
    request.color = graph.Import(input);
    auto result   = renderer.Build(graph, request);
    graph.QueueTextureExtraction(result, output);
    if (!graph.Compile()) throw std::runtime_error("PostProcess graph compilation failed");
    graph.Execute();
    graph.ClearImportedResources();
    return gfx::readback_texture(device, queues, bindings, *output);
}
}  // namespace post_process_test
TEST_P(PostProcessTest, TonemapMonotonicExposureAndEncoding) {
    auto                device = gfx::create_device(GetParam());
    gfx::CommandQueues  queues(*device);
    auto                bindings = gfx::BindlessUtils::Create(*device);
    gfx::ShaderCompiler compiler("PostProcess GPU");
    PostProcessRenderer renderer(*device, *bindings, compiler);
    const std::array    pixels{math::vec4f(0, 0, 0, 1), math::vec4f(.25f, .25f, .25f, 1), math::vec4f(2, 2, 2, 1), math::vec4f(8, 8, 8, 1)};
    for (auto curve : {Tonemapping::ACES, Tonemapping::Reinhard}) {
        const auto result = post_process_test::Run(*device, queues, *bindings, renderer, pixels, 4, 1, {.tonemapping = curve, .encode_srgb = false});
        const auto values = result.Span<const math::vec4f>();
        for (unsigned i = 0; i < 4; ++i) {
            EXPECT_GE(values[i].x, 0);
            EXPECT_LE(values[i].x, 1);
            if (i) EXPECT_GT(values[i].x, values[i - 1].x);
            float       x        = pixels[i].x;
            const float expected = curve == Tonemapping::Reinhard ? x / (1 + x) : std::clamp((x * (2.51f * x + .03f)) / (x * (2.43f * x + .59f) + .14f), 0.f, 1.f);
            EXPECT_NEAR(values[i].x, expected, .0001f);
        }
    }
    auto encoded = post_process_test::Run(*device, queues, *bindings, renderer, pixels, 4, 1, {.tonemapping = Tonemapping::None, .exposure = .5f});
    EXPECT_NEAR(encoded.Span<const math::vec4f>()[1].x, 1.055f * std::pow(.125f, 1.f / 2.4f) - .055f, .0001f);
}
TEST_P(PostProcessTest, BloomSpreadsLightAndDisabledRemainsBlack) {
    auto                device = gfx::create_device(GetParam());
    gfx::CommandQueues  queues(*device);
    auto                bindings = gfx::BindlessUtils::Create(*device);
    gfx::ShaderCompiler compiler("Bloom GPU");
    PostProcessRenderer renderer(*device, *bindings, compiler);
    // Odd dimensions exercise the final downsample texel and clamped edge taps.
    std::pmr::vector<math::vec4f> pixels(33 * 33, math::vec4f(0, 0, 0, 1));
    pixels[16 * 33 + 16] = {16, 16, 16, 1};
    for (bool enabled : {false, true}) {
        auto result = post_process_test::Run(*device, queues, *bindings, renderer, pixels, 33, 33, {.bloom = enabled, .bloom_strength = 1, .tonemapping = Tonemapping::None, .encode_srgb = false});
        auto values = result.Span<const math::vec4f>();
        if (enabled)
            EXPECT_GT(values[16 * 33 + 19].x, .01f);
        else
            EXPECT_EQ(values[16 * 33 + 19].x, 0);
        EXPECT_EQ(values[0].x, 0);
        EXPECT_GE(values[16 * 33 + 16].x, 16);
    }
}
TEST_P(PostProcessTest, FxaaSmoothsDiagonalAndPreservesFlatRegions) {
    auto                          device = gfx::create_device(GetParam());
    gfx::CommandQueues            queues(*device);
    auto                          bindings = gfx::BindlessUtils::Create(*device);
    gfx::ShaderCompiler           compiler("Fxaa GPU");
    PostProcessRenderer           renderer(*device, *bindings, compiler);
    std::pmr::vector<math::vec4f> pixels(32 * 32);
    for (unsigned y = 0; y < 32; ++y)
        for (unsigned x = 0; x < 32; ++x) pixels[y * 32 + x] = math::vec4f(x > y / 2 + 8 ? 1.f : 0.f, x > y / 2 + 8 ? 1.f : 0.f, x > y / 2 + 8 ? 1.f : 0.f, 1);
    for (bool enabled : {false, true}) {
        auto     result = post_process_test::Run(*device, queues, *bindings, renderer, pixels, 32, 32, {.tonemapping = Tonemapping::None, .encode_srgb = false, .fxaa = enabled});
        auto     values = result.Span<const math::vec4f>();
        unsigned mixed  = 0;
        for (unsigned y = 4; y < 28; ++y)
            for (unsigned x = 4; x < 28; ++x)
                if (values[y * 32 + x].x > .001f && values[y * 32 + x].x < .999f) ++mixed;
        if (enabled)
            EXPECT_GT(mixed, 10u);
        else
            EXPECT_EQ(mixed, 0u);
        EXPECT_EQ(values[16 * 32 + 2].x, 0);
        EXPECT_EQ(values[16 * 32 + 30].x, 1);
    }
}
