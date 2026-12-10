#include "test_macros.hpp"
import interop.gtest;
import std;
import core;
import asset;
import gfx;
import math;
import render;
import utils;
using namespace hitagi;
using namespace hitagi::render::shadow;

TEST(ShadowMathTest, CascadesCoverFrustumAndOrderDepth) {
    for (unsigned count = 1; count <= 4; ++count) {
        DirectionalCascadeRequest request{.inverse_view_projection = math::inverse(math::perspective(1.f, 1.5f, .5f, 40.f)), .near_plane = .5f, .far_plane = 40, .direction_to_light = {.4f, 1, .2f}, .count = count, .resolution = 512};
        const auto                cascades = ComputeDirectionalCascades(request);
        float                     previous = request.near_plane;
        for (unsigned c = 0; c < count; ++c) {
            EXPECT_GT(cascades.far_splits[c], previous);
            for (float distance : {previous, cascades.far_splits[c]})
                for (float x : {-1.f, 1.f})
                    for (float y : {-1.f, 1.f}) {
                        math::vec3f corner(x * distance * std::tan(.5f) * 1.5f, y * distance * std::tan(.5f), -distance);
                        auto        projected = cascades.matrices[c] * math::vec4f(corner, 1);
                        EXPECT_LE(std::abs(projected.x), 1.0001f);
                        EXPECT_LE(std::abs(projected.y), 1.0001f);
                        EXPECT_GE(projected.z, -.0001f);
                        EXPECT_LE(projected.z, 1.0001f);
                        auto toward_light = cascades.matrices[c] * math::vec4f(corner + math::normalize(request.direction_to_light), 1);
                        EXPECT_LT(toward_light.z, projected.z);
                    }
            previous = cascades.far_splits[c];
        }
        EXPECT_EQ(previous, 40.f);
    }
}
TEST(ShadowMathTest, TexelSnappingIsStableAndRejectsInvalidInputs) {
    DirectionalCascadeRequest request{.inverse_view_projection = math::inverse(math::perspective(1.f, 1.f, .5f, 40.f)), .near_plane = .5f, .far_plane = 40, .direction_to_light = {0, 0, 1}, .resolution = 512};
    const auto                first = ComputeDirectionalCascades(request);
    request.inverse_view_projection = math::translate(math::vec3f(.00001f, 0, 0)) * request.inverse_view_projection;
    const auto moved                = ComputeDirectionalCascades(request);
    for (unsigned c = 0; c < 4; ++c)
        for (unsigned row = 0; row < 2; ++row)
            for (unsigned col = 0; col < 4; ++col) EXPECT_NEAR(first.matrices[c][row][col], moved.matrices[c][row][col], 1e-7f);
    request.count = 0;
    EXPECT_THROW(ComputeDirectionalCascades(request), std::invalid_argument);
    request.count = 5;
    EXPECT_THROW(ComputeDirectionalCascades(request), std::invalid_argument);
    request.count     = 4;
    request.far_plane = request.near_plane;
    EXPECT_THROW(ComputeDirectionalCascades(request), std::invalid_argument);
    request.far_plane          = 40;
    request.direction_to_light = {};
    EXPECT_THROW(ComputeDirectionalCascades(request), std::invalid_argument);
}
TEST(ShadowShaderTest, AllTargetLayoutsAndDepthEntries) {
    gfx::ShaderCompiler compiler("Shadow ABI");
    for (auto target : {gfx::ShaderTarget::DXIL, gfx::ShaderTarget::SPIRV, gfx::ShaderTarget::Metal}) {
        auto program = compiler.LoadProgram({.modules = {{.name = "shadow_depth", .path = "engine://shaders/render/shadow_depth.slang"}}}, target);
        EXPECT_NO_THROW(ValidateShaderLayouts(*program));
        EXPECT_NO_THROW(program->Compile("VSMain", gfx::ShaderType::Vertex));
    }
}
class ShadowRenderTest : public testing::TestWithParam<gfx::Device::Type> {};
#ifdef _WIN32
INSTANTIATE_TEST_SUITE_P(Backends, ShadowRenderTest, testing::Values(gfx::Device::Type::DX12, gfx::Device::Type::Vulkan));
#else
INSTANTIATE_TEST_SUITE_P(Backends, ShadowRenderTest, testing::Values(gfx::Device::Type::Vulkan));
#endif
TEST_P(ShadowRenderTest, OccluderDepthAndPcfOnReceiverAcrossCascades) {
    auto                               device = gfx::create_device(GetParam());
    gfx::CommandQueues                 queues(*device);
    auto                               bindings = gfx::BindlessUtils::Create(*device);
    gfx::ShaderCompiler                compiler("Shadow GPU");
    const asset::ResourceLoadContext   context{.device = *device, .queues = queues, .bindings = *bindings, .shader_compiler = compiler};
    DirectionalShadowRenderer          renderer(context);
    const std::array                   positions{math::vec3f(-.4f, -.4f, .2f), math::vec3f(.4f, -.4f, .2f), math::vec3f(.4f, .4f, .2f), math::vec3f(-.4f, .4f, .2f)};
    const std::array<std::uint16_t, 6> indices{0, 1, 2, 0, 2, 3};
    asset::VertexArray::Data           data;
    data[asset::VertexAttribute::Position] = core::Buffer(std::as_bytes(std::span(positions)));
    auto                mesh               = std::make_shared<asset::Mesh>(std::make_shared<asset::VertexArray>(4, std::move(data)), std::make_shared<asset::IndexArray>(asset::IndexType::UINT16, core::Buffer(std::as_bytes(std::span(indices)))), std::pmr::vector<asset::Mesh::SubMesh>{{.index_count = 6}});
    const std::array    items{render::RenderDrawItem{.mesh = mesh}};
    DirectionalCascades cascades{.far_splits = {1, 2, 3, 4}, .count = 4, .resolution = 64};
    for (auto& matrix : cascades.matrices) matrix = math::mat4f::identity();
    rg::RenderGraph        graph(*device, queues, *bindings);
    auto                   result = renderer.Build(graph, {.draw_items = items, .cascades = cascades});
    const std::pmr::string source = R"(
import bindless;
import shadow_sampling;
float4 VSMain(uint id:SV_VertexID):SV_Position { return float4(id==1?3.0:-1.0,id==2?3.0:-1.0,0,1); }
float4 PSMain(float4 p:SV_Position):SV_Target {
    ShadowSampleBindings b=hitagi::load_bindless<ShadowSampleBindings>();
    ShadowParameters params=b.parameters.load<ShadowParameters>();
    float3 world=float3(frac(p.x/64)*2-1,1-p.y/64*2,.8);
    float shadow=directionalShadowPCF(b.atlas,params,world,floor(p.x/64)+.5);
    return float4(shadow,shadow,shadow,1);
})";
    const gfx::ShaderProgramDesc receiver_program{
        .modules = {
            {.name = "shadow_sampling", .path = "engine://shaders/render/shadow_sampling.slang"},
            {.name = "shadow_receiver", .source_code = source},
        },
    };
    // Compile PCF entry for the Metal shader target as well; no Metal device on Windows.
    auto metal = compiler.LoadProgram(receiver_program, gfx::ShaderTarget::Metal);
    EXPECT_NO_THROW(metal->Compile("PSMain", gfx::ShaderType::Pixel));
    std::pmr::vector<std::shared_ptr<gfx::Shader>> shaders;
    for (auto type : {gfx::ShaderType::Vertex, gfx::ShaderType::Pixel}) shaders.emplace_back(gfx::Shader::Create(*device, compiler, {.type = type, .entry = type == gfx::ShaderType::Vertex ? "VSMain" : "PSMain", .program = receiver_program}));
    auto                  pipeline = gfx::RenderPipeline::Create(*device, *bindings, {.rasterization_state = {.cull_mode = gfx::CullMode::None}, .render_format = gfx::Format::R32G32B32A32_FLOAT}, shaders);
    auto                  output   = gfx::Texture::Create(*device, queues, *bindings, {.width = 256, .height = 64, .format = gfx::Format::R32G32B32A32_FLOAT, .usages = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::CopySrc});
    const auto            args     = graph.Create(gfx::GPUBufferDesc{.size = utils::align(sizeof(ShadowSampleBindings), gfx::GPUBuffer::GetStorageViewRequirements(*device).size_alignment), .usages = gfx::GPUBufferUsageFlags::MapWrite | gfx::GPUBufferUsageFlags::StorageRead});
    rg::RenderPassBuilder builder(graph);
    builder.SetName("ShadowPcfReceiver");
    builder.SetRenderTarget(graph.Import(output), true);
    builder.AllowPassCulling(false);
    auto depth      = builder.Read(result.atlas, {}, gfx::PipelineStage::PixelShader);
    auto parameters = builder.Read(result.parameters, {.element_size = sizeof(ShadowParameters), .element_count = 1}, gfx::PipelineStage::PixelShader);
    auto access     = builder.Read(args, {.element_size = sizeof(ShadowSampleBindings), .element_count = 1}, gfx::PipelineStage::PixelShader);
    builder.SetExecutor([=](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
        pass.Resolve(access).GetMappedSpan<ShadowSampleBindings>().front() = {.atlas = pass.Resolve(depth).GetBindlessHandle(), .parameters = pass.Resolve(parameters).GetBindlessHandle()};
        auto& cmd                                                          = pass.GetCmd();
        cmd.SetPipeline(*pipeline);
        cmd.SetViewPort({.width = 256, .height = 64});
        cmd.SetScissorRect({.width = 256, .height = 64});
        cmd.PushBindlessMetaInfo({.handle = pass.Resolve(access).GetBindlessHandle()});
        cmd.Draw(3);
    });
    builder.Finish();
    auto depth_output = gfx::Texture::Create(*device, queues, *bindings, {.width = 256, .height = 64, .format = gfx::Format::D32_FLOAT, .usages = gfx::TextureUsageFlags::CopyDst | gfx::TextureUsageFlags::CopySrc | gfx::TextureUsageFlags::DepthStencil});
    graph.QueueTextureExtraction(result.atlas, depth_output);
    ASSERT_TRUE(graph.Compile());
    graph.Execute();
    graph.ClearImportedResources();
    const auto colors = gfx::readback_texture(*device, queues, *bindings, *output);
    const auto depths = gfx::readback_texture(*device, queues, *bindings, *depth_output);
    for (unsigned c = 0; c < 4; ++c) {
        EXPECT_NEAR(colors.Span<const math::vec4f>()[32 * 256 + c * 64 + 32].x, 0, .01f);
        EXPECT_NEAR(colors.Span<const math::vec4f>()[32 * 256 + c * 64 + 4].x, 1, .01f);
        EXPECT_NEAR(depths.Span<const float>()[32 * 256 + c * 64 + 32], .2f, .0001f);
        EXPECT_NEAR(depths.Span<const float>()[32 * 256 + c * 64 + 4], 1, .0001f);
    }
}
