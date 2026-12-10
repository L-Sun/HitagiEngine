#include "test_macros.hpp"
import interop.gtest;
import std;
import gfx;
import render;
import asset;
import math;

using namespace hitagi;

class RenderShaderLayoutTest : public testing::TestWithParam<gfx::ShaderTarget> {};
INSTANTIATE_TEST_SUITE_P(Targets, RenderShaderLayoutTest,
                         testing::Values(gfx::ShaderTarget::DXIL, gfx::ShaderTarget::SPIRV, gfx::ShaderTarget::Metal));

TEST_P(RenderShaderLayoutTest, PbrFrameInstanceAndDrawRecords) {
    gfx::ShaderCompiler compiler("PBR record ABI");
    const auto          program = compiler.LoadProgram({.modules = {{.name = "pbr_forward", .path = "engine://shaders/render/pbr_forward.slang"}}}, GetParam());
    EXPECT_NO_THROW(render::pbr::ValidateShaderLayouts(*program));
}

TEST_P(RenderShaderLayoutTest, InstancedVertexEntriesCompileWithValidatedRecordStride) {
    gfx::ShaderCompiler compiler("Instanced vertex targets");
    for (const auto shell : {"pbr_forward", "toon_forward"}) {
        const auto program = compiler.LoadProgram({.modules = {
            {.name = "instance_layout_material", .source_code = std::pmr::string(std::format(R"(
import {};
struct Material : IMaterial {{
    static void evaluate(SurfaceInput input, MaterialContext context, inout Surface surface) {{}}
}};
)", shell))}, {.name = shell, .path = std::format("engine://shaders/render/{}.slang", shell)}}}, GetParam());
        if (std::string_view(shell) == "pbr_forward") render::pbr::ValidateShaderLayouts(*program);
        else render::toon::ValidateShaderLayouts(*program);
        const std::array<std::pmr::string, 1> types{"Material"};
        EXPECT_NO_THROW(program->Compile("VSMain", gfx::ShaderType::Vertex, types));
        if (std::string_view(shell) == "toon_forward")
            EXPECT_NO_THROW(program->Compile("VSOutline", gfx::ShaderType::Vertex, types));
    }
    const auto deferred = compiler.LoadProgram({.modules = {{.name = "deferred_gbuffer", .path = "engine://shaders/render/deferred_gbuffer.slang"}}}, GetParam());
    render::deferred::passes::GBuffer::ValidateShaderLayout(*deferred);
    EXPECT_NO_THROW(deferred->Compile("VSMain", gfx::ShaderType::Vertex));
}

TEST_P(RenderShaderLayoutTest, ToonFrameInstanceDrawAndResolveRecords) {
    gfx::ShaderCompiler compiler("Toon record ABI");
    const auto          program = compiler.LoadProgram({.modules = {{.name = "toon_forward", .path = "engine://shaders/render/toon_forward.slang"}}}, GetParam());
    EXPECT_NO_THROW(render::toon::ValidateShaderLayouts(*program));
    const auto resolve = compiler.LoadProgram({.modules = {{.name = "toon_resolve", .path = "engine://shaders/render/toon_resolve.slang"}}}, GetParam());
    EXPECT_NO_THROW(render::toon::ValidateResolveShaderLayout(*resolve));
}

TEST_P(RenderShaderLayoutTest, SkinningAndBlendShapeRecords) {
    gfx::ShaderCompiler compiler("Skinning record ABI");
    const auto          program = compiler.LoadProgram({.modules = {{.name = "skinning", .path = "engine://shaders/render/skinning.slang"}}}, GetParam());
    EXPECT_NO_THROW(render::ValidateSkinShaderLayouts(*program));
    EXPECT_NO_THROW(program->Compile("main", gfx::ShaderType::Compute));
}

TEST_P(RenderShaderLayoutTest, DeferredViewInstanceDrawHeaderLightArrayAndDebugRecords) {
    gfx::ShaderCompiler compiler("Deferred record ABI");
    const auto          gbuffer = compiler.LoadProgram({.modules = {{.name = "deferred_gbuffer", .path = "engine://shaders/render/deferred_gbuffer.slang"}}}, GetParam());
    EXPECT_NO_THROW(render::deferred::passes::GBuffer::ValidateShaderLayout(*gbuffer));
    const auto lighting = compiler.LoadProgram({.modules = {{.name = "deferred_lighting", .path = "engine://shaders/render/deferred_lighting.slang"}}}, GetParam());
    EXPECT_NO_THROW(render::deferred::passes::DeferredLighting::ValidateShaderLayout(*lighting));
    const auto debug = compiler.LoadProgram({.modules = {{.name = "deferred_debug", .path = "engine://shaders/render/deferred_debug.slang"}}}, GetParam());
    EXPECT_NO_THROW(render::deferred::passes::GBufferDebugView::ValidateShaderLayout(*debug));
}

TEST_P(RenderShaderLayoutTest, DeferredMaterialDataMatchesRuntimeBindingPacking) {
    gfx::ShaderCompiler compiler("Deferred material ABI");
    const auto          program = compiler.LoadProgram({.modules = {{.name = "deferred_gbuffer", .path = "engine://shaders/render/deferred_gbuffer.slang"}}}, GetParam());
    // The actual CPU packing authority is MaterialPass::bindings, not a C++ struct.
    const std::pmr::vector<asset::MaterialBinding> bindings{
        {"base_color", math::Color::White()},
        {"metallic", 0.0f},
        {"roughness", 0.5f},
        {"occlusion", 1.0f},
        {"_padding0", 0.0f},
        {"emissive_color", math::Color::Black()},
        {"opacity", 1.0f},
        {"alpha_cutout", 0u},
        {"alpha_cutoff", 0.5f},
        {"_padding1", 0.0f},
        {"base_color_texture", std::shared_ptr<asset::Texture>{}},
        {"metallic_roughness_texture", std::shared_ptr<asset::Texture>{}},
        {"normal_texture", std::shared_ptr<asset::Texture>{}},
        {"occlusion_texture", std::shared_ptr<asset::Texture>{}},
        {"emissive_texture", std::shared_ptr<asset::Texture>{}},
    };
    auto       fields = asset::MaterialDataFields(bindings);
    const auto layout = program->ReflectStorageStruct("MaterialData");
    ASSERT_FALSE(fields.empty());
    EXPECT_NO_THROW(layout.Validate(fields, fields.back().offset + fields.back().size));
    fields[5].offset -= 4;
    try {
        layout.Validate(fields, 144);
        FAIL() << "Mispacked material should be rejected";
    } catch (const std::invalid_argument& error) {
        EXPECT_NE(std::string_view(error.what()).find("MaterialData field emissive_color: expected offset 28 size 16, actual offset 32 size 16"), std::string_view::npos);
    }
}
