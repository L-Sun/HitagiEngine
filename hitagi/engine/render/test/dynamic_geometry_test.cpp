#include "test_macros.hpp"
#include <cstddef>
import interop.gtest;
import std;
import gfx;
import math;
import render;
import utils;

using namespace hitagi;
namespace dynamic_geometry_test {
struct Vertex {
    math::vec3f position;
    math::vec3f color;
};
constexpr std::string_view shader = R"(
struct Vertex { float3 position : POSITION; float3 color : COLOR; };
struct Output { float4 position : SV_Position; float3 color : COLOR; };
Output VSMain(Vertex input) { Output result; result.position = float4(input.position, 1); result.color = input.color; return result; }
float4 PSMain(Output input) : SV_Target { return float4(input.color, 1); }
)";
}  // namespace dynamic_geometry_test

TEST(DynamicGeometryTest, PrimitivesResetEmptyAndInvalidInputAreTransactional) {
    using dynamic_geometry_test::Vertex;
    render::DynamicGeometryStream<Vertex> stream;
    const Vertex                          a{.position = {0, 0, 0}, .color = {1, 0, 0}}, b{.position = {1, 0, 0}}, c{.position = {0, 1, 0}}, d{.position = {1, 1, 0}};
    EXPECT_EQ(stream.AddTriangle(a, b, c).index_count, 3u);
    EXPECT_EQ(stream.AddQuad(a, b, d, c).first_index, 3u);
    const std::array pairs{a, b, c, d, a, b};
    EXPECT_EQ(stream.AddRibbon(pairs).index_count, 12u);
    EXPECT_EQ(stream.AddLine(a, b).topology, gfx::PrimitiveTopology::LineList);
    EXPECT_EQ(stream.Vertices().size(), 15u);
    EXPECT_EQ(stream.Indices().size(), 23u);
    for (auto index : stream.Indices()) EXPECT_LT(index, stream.Vertices().size());
    const auto size = stream.Indices().size();
    EXPECT_THROW(stream.Append(stream.Vertices(), stream.Indices().first(3)), std::invalid_argument);
    EXPECT_EQ(stream.Append({}, {}).index_count, 0u);
    EXPECT_EQ(stream.AddRibbon({}).index_count, 0u);
    const std::array<std::uint32_t, 3> bad{0, 1, 999};
    EXPECT_THROW(stream.Append(pairs, bad), std::out_of_range);
    EXPECT_THROW(stream.Append(pairs, std::span(bad).first(2)), std::invalid_argument);
    EXPECT_THROW(stream.AddRibbon(std::span(pairs).first(3)), std::invalid_argument);
    EXPECT_THROW(stream.Append(pairs, bad, gfx::PrimitiveTopology::TriangleStrip), std::invalid_argument);
    EXPECT_EQ(stream.Indices().size(), size);
    const auto* capacity = stream.Vertices().data();
    stream.Reset();
    EXPECT_TRUE(stream.Vertices().empty());
    EXPECT_TRUE(stream.Indices().empty());
    EXPECT_TRUE(stream.Ranges().empty());
    stream.AddTriangle(a, b, c);
    EXPECT_EQ(stream.Vertices().data(), capacity);
    EXPECT_EQ(stream.Indices()[0], 0u);
}

class DynamicGeometryShaderLayoutTest : public testing::TestWithParam<gfx::ShaderTarget> {};
INSTANTIATE_TEST_SUITE_P(Targets, DynamicGeometryShaderLayoutTest,
                         testing::Values(gfx::ShaderTarget::DXIL, gfx::ShaderTarget::SPIRV, gfx::ShaderTarget::Metal));
TEST_P(DynamicGeometryShaderLayoutTest, VertexRecordMatchesConsumerAndCompiles) {
    using dynamic_geometry_test::Vertex;
    gfx::ShaderCompiler compiler("Dynamic vertex ABI");
    const auto          program = compiler.LoadProgram({.modules = {{.source_code = std::pmr::string(dynamic_geometry_test::shader)}}}, GetParam());
    const std::array    fields{
        gfx::MakeShaderField<decltype(Vertex::position)>("position", offsetof(Vertex, position)),
        gfx::MakeShaderField<decltype(Vertex::color)>("color", offsetof(Vertex, color))};
    EXPECT_NO_THROW(program->ReflectStorageStruct("Vertex").Validate(fields, sizeof(Vertex)));
    EXPECT_NO_THROW(program->Compile("VSMain", gfx::ShaderType::Vertex));
    EXPECT_NO_THROW(program->Compile("PSMain", gfx::ShaderType::Pixel));
}

class DynamicGeometryGpuTest : public testing::TestWithParam<gfx::Device::Type> {};
#ifdef _WIN32
INSTANTIATE_TEST_SUITE_P(Backends, DynamicGeometryGpuTest, testing::Values(gfx::Device::Type::DX12, gfx::Device::Type::Vulkan));
#else
INSTANTIATE_TEST_SUITE_P(Backends, DynamicGeometryGpuTest, testing::Values(gfx::Device::Type::Vulkan));
#endif
TEST_P(DynamicGeometryGpuTest, TriangleRibbonLineAndResetBeforeExecutionReadBack) {
    using dynamic_geometry_test::Vertex;
    auto                                           device = gfx::create_device(GetParam());
    gfx::CommandQueues                             queues(*device);
    auto                                           bindings = gfx::BindlessUtils::Create(*device);
    gfx::ShaderCompiler                            compiler("Dynamic geometry readback");
    std::pmr::vector<std::shared_ptr<gfx::Shader>> shaders;
    for (auto type : {gfx::ShaderType::Vertex, gfx::ShaderType::Pixel})
        shaders.push_back(gfx::Shader::Create(*device, compiler, {.type = type, .entry = type == gfx::ShaderType::Vertex ? "VSMain" : "PSMain", .program = {.modules = {{.source_code = std::pmr::string(dynamic_geometry_test::shader)}}}}));
    gfx::RenderPipelineDesc desc{
        .vertex_input_layout = {{.semantic = "POSITION", .format = gfx::Format::R32G32B32_FLOAT, .binding = 0, .offset = offsetof(Vertex, position), .stride = sizeof(Vertex)},
                                {.semantic = "COLOR", .format = gfx::Format::R32G32B32_FLOAT, .binding = 0, .offset = offsetof(Vertex, color), .stride = sizeof(Vertex)}},
        .rasterization_state = {.cull_mode = gfx::CullMode::None},
        .render_format       = gfx::Format::R8G8B8A8_UNORM};
    const auto triangle_pipeline                        = gfx::RenderPipeline::Create(*device, *bindings, desc, shaders);
    desc.assembly_state.primitive                       = gfx::PrimitiveTopology::LineList;
    const auto                            line_pipeline = gfx::RenderPipeline::Create(*device, *bindings, desc, shaders);
    rg::RenderGraph                       graph(*device, queues, *bindings);
    render::DynamicGeometryStream<Vertex> stream;
    EXPECT_FALSE(stream.Upload(graph).buffer);
    auto output = gfx::Texture::Create(*device, queues, *bindings, {.width = 96, .height = 96, .format = gfx::Format::R8G8B8A8_UNORM, .clear_value = math::Color::Black(), .usages = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::CopySrc});
    for (unsigned frame = 0; frame < 3; ++frame) {
        const auto vertex = [frame](float x, float y, bool ribbon) {
            return Vertex{.position = {x, y, .5f}, .color = ribbon ? math::vec3f(0, 1, 0) : (frame % 2 ? math::vec3f(0, 0, 1) : math::vec3f(1, 0, 0))};
        };
        stream.AddTriangle(vertex(-.9f, -.5f, false), vertex(-.1f, -.5f, false), vertex(-.5f, .5f, false));
        const std::array ribbon{vertex(.1f, -.5f, true), vertex(.8f, -.5f, true), vertex(.1f, 0, true), vertex(.8f, 0, true), vertex(.1f, .5f, true), vertex(.8f, .5f, true)};
        stream.AddRibbon(ribbon);
        stream.AddLine(vertex(-.8f, .8f, false), vertex(.8f, .8f, false));
        const auto geometry = stream.Upload(graph);
        ASSERT_TRUE(geometry.buffer);
        EXPECT_EQ(geometry.ranges.size(), 3u);
        stream.Reset();  // Upload must own its snapshot independently of this storage.
        const auto            target = graph.Import(output);
        rg::RenderPassBuilder builder(graph);
        builder.SetRenderTarget(target, true);
        builder.AllowPassCulling(false);
        builder.ReadAsVertices(geometry.buffer, {.element_size = sizeof(Vertex), .element_count = 11});
        builder.ReadAsIndices(geometry.buffer, {.offset = geometry.index_byte_offset, .element_size = sizeof(std::uint32_t), .element_count = 17});
        builder.SetExecutor([=](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
            auto& cmd = pass.GetCmd();
            cmd.SetViewPort({.width = 96, .height = 96});
            cmd.SetScissorRect({.width = 96, .height = 96});
            for (const auto& range : geometry.ranges) {
                cmd.SetPipeline(range.topology == gfx::PrimitiveTopology::LineList ? *line_pipeline : *triangle_pipeline);
                cmd.SetVertexBuffers(0, {{pass.Resolve(geometry.buffer)}}, {{0}});
                cmd.SetIndexBuffer(pass.Resolve(geometry.buffer), geometry.index_byte_offset, gfx::Format::R32_UINT);
                cmd.DrawIndexed(range.index_count, 1, range.first_index, 0);
            }
        });
        builder.Finish();
        ASSERT_TRUE(graph.Compile());
        graph.Execute();
        graph.ClearImportedResources();
        const auto pixels = gfx::readback_texture(*device, queues, *bindings, *output);
        EXPECT_GT(std::to_integer<unsigned>(pixels.GetData()[(48 * 96 + 24) * 4 + (frame % 2 ? 2 : 0)]), 250u);
        EXPECT_GT(std::to_integer<unsigned>(pixels.GetData()[(48 * 96 + 70) * 4 + 1]), 250u);
        EXPECT_EQ(std::to_integer<unsigned>(pixels.GetData()[(48 * 96 + 48) * 4]), 0u);
        // Rasterization line endpoint conventions vary; require a colored pixel
        // in the thin strip around its projected y, away from either triangle.
        unsigned line_pixels = 0;
        for (unsigned y : {8u, 9u, 10u, 85u, 86u, 87u})
            for (unsigned x = 15; x < 80; ++x)
                line_pixels += std::to_integer<unsigned>(pixels.GetData()[(y * 96 + x) * 4 + (frame % 2 ? 2 : 0)]) > 250u;
        EXPECT_GT(line_pixels, 40u);
    }
}
