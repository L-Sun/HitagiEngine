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
namespace instancing_test {
auto Quad(const std::shared_ptr<asset::Material>& material, bool split = false) -> std::shared_ptr<asset::Mesh> {
    const std::array                       positions{math::vec3f(-.12f, -.4f, .5f), math::vec3f(.12f, -.4f, .5f),
                                                     math::vec3f(.12f, .4f, .5f), math::vec3f(-.12f, .4f, .5f)};
    const std::array                       normals{math::vec3f(0, 0, 1), math::vec3f(0, 0, 1), math::vec3f(0, 0, 1), math::vec3f(0, 0, 1)};
    const std::array                       uv{math::vec2f(0, 0), math::vec2f(1, 0), math::vec2f(1, 1), math::vec2f(0, 1)};
    constexpr std::array<std::uint16_t, 6> indices{0, 1, 2, 0, 2, 3};
    asset::VertexArray::Data               data;
    data[asset::VertexAttribute::Position] = core::Buffer(std::as_bytes(std::span(positions)));
    data[asset::VertexAttribute::Normal]   = core::Buffer(std::as_bytes(std::span(normals)));
    data[asset::VertexAttribute::UV0]      = core::Buffer(std::as_bytes(std::span(uv)));
    std::pmr::vector<asset::Mesh::SubMesh> parts{{.index_count = split ? 3u : 6u, .material = material}};
    if (split) parts.push_back({.index_count = 3, .index_offset = 3, .material = material});
    return std::make_shared<asset::Mesh>(std::make_shared<asset::VertexArray>(4, std::move(data)),
                                         std::make_shared<asset::IndexArray>(asset::IndexType::UINT16, core::Buffer(std::as_bytes(std::span(indices)))), std::move(parts));
}
auto PbrMaterial(math::Color color) -> std::shared_ptr<asset::Material> {
    const auto                                       shell = render::pbr::PbrForwardPassTemplate();
    const gfx::ShaderModuleDesc                      material{.name = "instancing_material", .source_code = R"(
import pbr_forward;
struct Material : IMaterial {
    static void evaluate(SurfaceInput input, MaterialContext context, inout Surface surface) {
        surface.base_color = float4(0,0,0,1);
        surface.emissive = context.material_data.load<float4>().rgb;
    }
};
)"};
    std::pmr::vector<std::shared_ptr<asset::Shader>> shaders;
    for (const auto& stage : shell.stages)
        shaders.push_back(std::make_shared<asset::Shader>(gfx::ShaderDesc{.type = stage.type, .entry = stage.entry, .program = {.modules = {material, shell.shell}}, .specialization_types = {"Material"}}));
    return std::make_shared<asset::Material>(asset::MaterialParameters{}, std::pmr::vector<asset::MaterialPass>{{.pass_contract = shell.contract, .pipeline = std::make_shared<asset::RenderPipeline>(shell.pipeline, std::move(shaders)), .bindings = {{"base_color", color}}}});
}
auto DeferredMaterial(math::Color color) -> std::shared_ptr<asset::Material> {
    return std::make_shared<asset::Material>(asset::MaterialParameters{}, std::pmr::vector<asset::MaterialPass>{{.pass_contract = "GBuffer", .bindings = {{"base_color", color}, {"metallic", 0.0f}, {"roughness", color[1] > .5f ? .8f : .2f}, {"occlusion", 1.0f}, {"_padding0", 0.0f}, {"emissive_color", color}, {"opacity", 1.0f}, {"alpha_cutout", 0u}, {"alpha_cutoff", .5f}, {"_padding1", 0.0f}, {"base_color_texture", std::shared_ptr<asset::Texture>{}}, {"metallic_roughness_texture", std::shared_ptr<asset::Texture>{}}, {"normal_texture", std::shared_ptr<asset::Texture>{}}, {"occlusion_texture", std::shared_ptr<asset::Texture>{}}, {"emissive_texture", std::shared_ptr<asset::Texture>{}}}}});
}
}  // namespace instancing_test

TEST(RenderInstancingTest, PreservesOrderSubmeshBoundariesAndDeformationIsolation) {
    const auto                               red   = instancing_test::PbrMaterial(math::Color::Red());
    const auto                               green = instancing_test::PbrMaterial(math::Color::Green());
    auto                                     mesh  = instancing_test::Quad(red);
    std::pmr::vector<render::RenderDrawItem> items(6, {.mesh = mesh});
    items[2].material_overrides = {green};
    items[3].material_overrides = {green};
    const auto batch            = [&] { return render::BuildRenderBatches(std::span<const render::RenderDrawItem>(items), [](const auto& m) { return bool(m); }); };
    auto       batches          = batch();
    ASSERT_EQ(batches.size(), 3u);
    for (unsigned i = 0; i < 3; ++i) {
        EXPECT_EQ(batches[i].first_instance, i * 2);
        EXPECT_EQ(batches[i].instance_count, 2u);
    }
    items[1].deformed_vertices = mesh->vertices;
    batches                    = batch();
    ASSERT_EQ(batches.size(), 4u);
    EXPECT_EQ(batches[0].instance_count, 1u);
    EXPECT_EQ(batches[1].instance_count, 1u);
    // A skin-pose pointer must also prevent batching, even without CPU deformation.
    items[1].deformed_vertices.reset();
    items[1].skin_pose = std::make_shared<asset::SkinPose>();
    EXPECT_EQ(batch().size(), 4u);
    mesh = instancing_test::Quad(red, true);
    items.assign(3, {.mesh = mesh});
    batches = batch();
    ASSERT_EQ(batches.size(), 6u);
    for (unsigned i = 0; i < 6; ++i) {
        EXPECT_EQ(batches[i].submesh_index, i % 2);
        EXPECT_EQ(batches[i].instance_count, 1u);
    }
    items.clear();
    EXPECT_TRUE(batch().empty());
}

class RenderInstancingGpuTest : public testing::TestWithParam<gfx::Device::Type> {};
#ifdef _WIN32
INSTANTIATE_TEST_SUITE_P(Backends, RenderInstancingGpuTest, testing::Values(gfx::Device::Type::DX12, gfx::Device::Type::Vulkan));
#else
INSTANTIATE_TEST_SUITE_P(Backends, RenderInstancingGpuTest, testing::Values(gfx::Device::Type::Vulkan));
#endif

TEST_P(RenderInstancingGpuTest, PbrToonDeferredRenderEveryInstanceAndIsolateOverrides) {
    auto                               device = gfx::create_device(GetParam());
    gfx::CommandQueues                 queues(*device);
    auto                               bindings = gfx::BindlessUtils::Create(*device);
    gfx::ShaderCompiler                compiler("Instancing readback");
    core::IOService                    files;
    const asset::ResourceLoadContext   context{*device, queues, *bindings, compiler};
    render::pbr::PbrRenderer           pbr(context);
    render::toon::ToonRenderer         toon(context, {.supersampling = false});
    render::deferred::DeferredRenderer deferred(*device, queues, *bindings, compiler, files, "engine://shaders/render");
    for (unsigned mode = 0; mode < 6; ++mode) {
        const auto material = [mode](math::Color color) {
            if (mode == 0) return instancing_test::PbrMaterial(color);
            if (mode >= 2) return instancing_test::DeferredMaterial(color);
            return render::toon::CreateToonMaterial({.base_color = color, .shadow_color = math::Color::White(), .specular_strength = 0, .rim_strength = 0, .outline_width = 2});
        };
        const auto                                         red = material(math::Color::Red()), green = material(math::Color::Green());
        const auto                                         mesh = instancing_test::Quad(red);
        std::pmr::vector<render::RenderDrawItem>           items;
        std::pmr::vector<render::deferred::RenderDrawItem> deferred_items;
        for (unsigned i = 0; i < 5; ++i) {
            const auto transform = math::translate(math::vec3f(-.8f + .4f * i, 0, 0)) * math::scale(math::vec3f(1, .5f + .1f * i, 1));
            items.push_back({.mesh = mesh, .transform = transform});
            deferred_items.push_back({.mesh = mesh, .transform = transform, .object_id = i + 1});
            if (i == 2 || i == 3) {
                items.back().material_overrides          = {green};
                deferred_items.back().material_overrides = {green};
            }
        }
        const auto batches = render::BuildRenderBatches(std::span<const render::RenderDrawItem>(items), [](const auto&) { return true; });
        ASSERT_EQ(batches.size(), 3u);
        EXPECT_EQ(batches[0].instance_count, 2u);
        EXPECT_EQ(batches[1].first_instance, 2u);
        EXPECT_EQ(batches[1].instance_count, 2u);
        rg::RenderGraph   graph(*device, queues, *bindings);
        auto              output = gfx::Texture::Create(*device, queues, *bindings, {.width = 160, .height = 80, .format = gfx::Format::R8G8B8A8_UNORM, .clear_value = math::Color::Black(), .usages = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::CopySrc});
        const auto        target = graph.Import(output);
        rg::TextureHandle result;
        if (mode == 0) result = pbr.Build(graph, {.frame = {.draw_items = items}, .target = target}).color;
        if (mode == 1) result = toon.Build(graph, {.frame = {.draw_items = items}, .target = target}).color;
        if (mode >= 2) {
            constexpr std::array views{render::deferred::RenderGraphDebugView::BaseColor,
                                       render::deferred::RenderGraphDebugView::Normal, render::deferred::RenderGraphDebugView::Roughness,
                                       render::deferred::RenderGraphDebugView::Emissive};
            result = deferred.Build(graph, {.frame = {.draw_items = deferred_items}, .target = target, .debug_view = views[mode - 2]}).color;
        }
        rg::RenderPassBuilder keep(graph);
        keep.SetRenderTarget(graph.MoveFrom(result));
        keep.AllowPassCulling(false);
        keep.SetExecutor([](const rg::RenderGraph&, const rg::RenderPassNode&) {});
        keep.Finish();
        ASSERT_TRUE(graph.Compile());
        graph.Execute();
        graph.ClearImportedResources();
        const auto pixels = gfx::readback_texture(*device, queues, *bindings, *output);
        for (unsigned i = 0; i < 5; ++i) {
            const auto offset = (40 * 160 + 16 + 32 * i) * 4;
            if (mode == 3) {
                EXPECT_NEAR(std::to_integer<unsigned>(pixels.GetData()[offset]), 128u, 1u);
                EXPECT_NEAR(std::to_integer<unsigned>(pixels.GetData()[offset + 1]), 128u, 1u);
                EXPECT_GT(std::to_integer<unsigned>(pixels.GetData()[offset + 2]), 250u);
                continue;
            }
            if (mode == 4) {
                EXPECT_NEAR(std::to_integer<unsigned>(pixels.GetData()[offset + 1]), i == 2 || i == 3 ? 204u : 51u, 1u);
                continue;
            }
            EXPECT_GT(std::to_integer<unsigned>(pixels.GetData()[offset + (i == 2 || i == 3 ? 1 : 0)]), 240u) << "renderer " << mode << " instance " << i;
            EXPECT_LT(std::to_integer<unsigned>(pixels.GetData()[offset + (i == 2 || i == 3 ? 0 : 1)]), 10u) << "renderer " << mode << " instance " << i;
        }
        if (mode != 3) EXPECT_EQ(std::to_integer<unsigned>(pixels.GetData()[(40 * 160 + 32) * 4]), 0u);
    }
    asset::Texture::DestroyDefaultTexture();
}
