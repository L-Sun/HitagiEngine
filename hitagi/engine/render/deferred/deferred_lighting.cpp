module;
#include <cstddef>
export module render:deferred_lighting;
import std;
import utils;
import math;
import core;
import gfx;
import asset;

import :deferred_types;
import :deferred_gbuffer;

export namespace hitagi::render::deferred::passes {

class DeferredLighting {
public:
    static void ValidateShaderLayout(const gfx::ShaderProgram& program);
    DeferredLighting(gfx::Device& device, gfx::BindlessUtils& bindings, const gfx::ShaderCompiler& compiler, ShaderSource shader);

    struct BindlessInfo {
        gfx::BindlessHandle frame_constant;
        gfx::BindlessHandle gbuffer_albedo;
        gfx::BindlessHandle gbuffer_normal;
        gfx::BindlessHandle gbuffer_material;
        gfx::BindlessHandle gbuffer_emissive;
        gfx::BindlessHandle sampler;
    };

    auto GetPipeline(gfx::Format target_format) -> std::shared_ptr<gfx::RenderPipeline>;

    auto Build(
        rg::RenderGraph&                            graph,
        const GBufferOutput&                        gbuffer,
        rg::GPUBufferHandle                         frame_constant,
        rg::GPUBufferHandle                         bindless_info,
        rg::SamplerHandle                           sampler,
        const std::shared_ptr<gfx::RenderPipeline>& pipeline,
        rg::TextureHandle                           target) -> rg::TextureHandle;

private:
    void EnsureResources(gfx::Format target_format);

    gfx::Device&                         m_Device;
    gfx::BindlessUtils&                  m_Bindings;
    const gfx::ShaderCompiler&           m_ShaderCompiler;
    ShaderSource                         m_Shader;
    std::shared_ptr<gfx::Shader>         m_VS;
    std::shared_ptr<gfx::Shader>         m_PS;
    std::shared_ptr<gfx::RenderPipeline> m_Pipeline;
    gfx::Format                          m_TargetFormat = gfx::Format::UNKNOWN;
};

}  // namespace hitagi::render::deferred::passes

namespace hitagi::render::deferred {

void passes::DeferredLighting::ValidateShaderLayout(const gfx::ShaderProgram& program) {
    {
        const std::array fields{
            gfx::MakeShaderField<decltype(FrameConstant::camera_pos)>("camera_pos", offsetof(FrameConstant, camera_pos)),
            gfx::MakeShaderField<decltype(FrameConstant::view)>("view", offsetof(FrameConstant, view)),
            gfx::MakeShaderField<decltype(FrameConstant::projection)>("projection", offsetof(FrameConstant, projection)),
            gfx::MakeShaderField<decltype(FrameConstant::proj_view)>("proj_view", offsetof(FrameConstant, proj_view)),
            gfx::MakeShaderField<decltype(FrameConstant::inv_view)>("inv_view", offsetof(FrameConstant, inv_view)),
            gfx::MakeShaderField<decltype(FrameConstant::inv_projection)>("inv_projection", offsetof(FrameConstant, inv_projection)),
            gfx::MakeShaderField<decltype(FrameConstant::inv_proj_view)>("inv_proj_view", offsetof(FrameConstant, inv_proj_view)),
            gfx::MakeShaderField<decltype(FrameConstant::light_position)>("light_position", offsetof(FrameConstant, light_position)),
            gfx::MakeShaderField<decltype(FrameConstant::light_pos_in_view)>("light_pos_in_view", offsetof(FrameConstant, light_pos_in_view)),
            gfx::MakeShaderField<decltype(FrameConstant::light_color)>("light_color", offsetof(FrameConstant, light_color)),
            gfx::MakeShaderField<decltype(FrameConstant::light_intensity)>("light_intensity", offsetof(FrameConstant, light_intensity)),
            gfx::MakeShaderField<decltype(FrameConstant::light_count)>("light_count", offsetof(FrameConstant, light_count)),
            gfx::MakeShaderField<decltype(FrameConstant::ambient_intensity)>("ambient_intensity", offsetof(FrameConstant, ambient_intensity)),
            gfx::MakeShaderField<decltype(FrameConstant::exposure)>("exposure", offsetof(FrameConstant, exposure)),
            gfx::MakeShaderField<decltype(FrameConstant::ssao_strength)>("ssao_strength", offsetof(FrameConstant, ssao_strength)),
            gfx::MakeShaderField<decltype(FrameConstant::viewport)>("viewport", offsetof(FrameConstant, viewport)),
        };
        program.ReflectStorageStruct("FrameHeader").Validate(fields, offsetof(FrameConstant, lights));
    }
    {
        const std::array fields{
            gfx::MakeShaderField<decltype(DeferredLight::position_in_view)>("position_in_view", offsetof(DeferredLight, position_in_view)),
            gfx::MakeShaderField<decltype(DeferredLight::color_intensity)>("color_intensity", offsetof(DeferredLight, color_intensity)),
        };
        program.ReflectStorageStruct("DeferredLight").Validate(fields, sizeof(DeferredLight));
    }
    {
        const std::array fields{
            gfx::MakeShaderField<decltype(BindlessInfo::frame_constant)>("frame_constant", offsetof(BindlessInfo, frame_constant)),
            gfx::MakeShaderField<decltype(BindlessInfo::gbuffer_albedo)>("gbuffer_albedo", offsetof(BindlessInfo, gbuffer_albedo)),
            gfx::MakeShaderField<decltype(BindlessInfo::gbuffer_normal)>("gbuffer_normal", offsetof(BindlessInfo, gbuffer_normal)),
            gfx::MakeShaderField<decltype(BindlessInfo::gbuffer_material)>("gbuffer_material", offsetof(BindlessInfo, gbuffer_material)),
            gfx::MakeShaderField<decltype(BindlessInfo::gbuffer_emissive)>("gbuffer_emissive", offsetof(BindlessInfo, gbuffer_emissive)),
            gfx::MakeShaderField<decltype(BindlessInfo::sampler)>("sampler", offsetof(BindlessInfo, sampler)),
        };
        program.ReflectStorageStruct("BindlessInfo").Validate(fields, sizeof(BindlessInfo));
    }
    const auto light_stride = program.ReflectStorageStruct("DeferredLight").stride;
    if (sizeof(FrameConstant) != offsetof(FrameConstant, lights) + MaxDeferredLights * light_stride)
        throw std::invalid_argument("Shader FrameConstant lights array: CPU size differs from header + light count * reflected stride");
}

passes::DeferredLighting::DeferredLighting(gfx::Device& device, gfx::BindlessUtils& bindings, const gfx::ShaderCompiler& compiler, ShaderSource shader)
    : m_Device(device), m_Bindings(bindings), m_ShaderCompiler(compiler), m_Shader(std::move(shader)) {
    if (m_Device.device_type == gfx::Device::Type::Mock) return;
    const auto target = m_Device.device_type == gfx::Device::Type::DX12 ? gfx::ShaderTarget::DXIL : m_Device.device_type == gfx::Device::Type::Metal ? gfx::ShaderTarget::Metal
                                                                                                                                                     : gfx::ShaderTarget::SPIRV;
    ValidateShaderLayout(*m_ShaderCompiler.LoadProgram({.modules = {{.source_code = m_Shader.code, .path = m_Shader.path}}}, target));
}

void passes::DeferredLighting::EnsureResources(gfx::Format target_format) {
    if (m_Pipeline != nullptr && m_TargetFormat == target_format) return;

    if (m_VS == nullptr) {
        m_VS = hitagi::gfx::Shader::Create(m_Device, m_ShaderCompiler, {
                                                                           .name    = "deferred-lighting-vs",
                                                                           .type    = gfx::ShaderType::Vertex,
                                                                           .entry   = "VSMain",
                                                                           .program = {.modules = {{.source_code = m_Shader.code, .path = m_Shader.path}}},
                                                                       });
        m_PS = hitagi::gfx::Shader::Create(m_Device, m_ShaderCompiler, {
                                                                           .name    = "deferred-lighting-ps",
                                                                           .type    = gfx::ShaderType::Pixel,
                                                                           .entry   = "PSMain",
                                                                           .program = {.modules = {{.source_code = m_Shader.code, .path = m_Shader.path}}},
                                                                       });
    }

    m_Pipeline     = hitagi::gfx::RenderPipeline::Create(m_Device, m_Bindings,
                                                         {
                                                             .name                = "deferred-lighting",
                                                             .assembly_state      = {.primitive = gfx::PrimitiveTopology::TriangleList},
                                                             .rasterization_state = {.cull_mode = gfx::CullMode::None},
                                                             .render_format       = target_format,
                                                         },
                                                         {m_VS, m_PS});
    m_TargetFormat = target_format;
}

auto passes::DeferredLighting::GetPipeline(gfx::Format target_format) -> std::shared_ptr<gfx::RenderPipeline> {
    EnsureResources(target_format);
    return m_Pipeline;
}

auto passes::DeferredLighting::Build(
    rg::RenderGraph&                            graph,
    const GBufferOutput&                        gbuffer,
    rg::GPUBufferHandle                         frame_constant,
    rg::GPUBufferHandle                         bindless_info,
    rg::SamplerHandle                           sampler,
    const std::shared_ptr<gfx::RenderPipeline>& pipeline,
    rg::TextureHandle                           target) -> rg::TextureHandle {
    auto& render_graph = graph;
    if (!render_graph.IsValid(target) ||
        !render_graph.IsValid(gbuffer.albedo) ||
        !render_graph.IsValid(gbuffer.normal) ||
        !render_graph.IsValid(gbuffer.material) ||
        !render_graph.IsValid(gbuffer.emissive) ||
        !render_graph.IsValid(frame_constant) ||
        !render_graph.IsValid(bindless_info) ||
        !render_graph.IsValid(sampler) ||
        !pipeline) {
        return target;
    }

    rg::RenderPassBuilder lighting_pass_builder(render_graph);
    lighting_pass_builder.SetName(std::format("DeferredLightingPass-{}", render_graph.GetFrameIndex()));
    lighting_pass_builder.SetRenderTarget(target, true);
    const auto albedo_access         = lighting_pass_builder.Read(gbuffer.albedo, {}, gfx::PipelineStage::PixelShader);
    const auto normal_access         = lighting_pass_builder.Read(gbuffer.normal, {}, gfx::PipelineStage::PixelShader);
    const auto material_access       = lighting_pass_builder.Read(gbuffer.material, {}, gfx::PipelineStage::PixelShader);
    const auto emissive_access       = lighting_pass_builder.Read(gbuffer.emissive, {}, gfx::PipelineStage::PixelShader);
    const auto frame_constant_access = lighting_pass_builder.Read(frame_constant, {.offset = 0, .element_size = sizeof(FrameConstant), .element_count = 1}, gfx::PipelineStage::PixelShader);
    const auto bindless_info_access  = lighting_pass_builder.Read(bindless_info, {.offset = 0, .element_size = sizeof(BindlessInfo), .element_count = 1}, gfx::PipelineStage::PixelShader);
    lighting_pass_builder.AddSampler(sampler);
    lighting_pass_builder.SetExecutor([=](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
        auto& cmd = pass.GetCmd();

        pass.Resolve(bindless_info_access).GetMappedSpan<BindlessInfo>().front() = {
            .frame_constant   = pass.Resolve(frame_constant_access).GetBindlessHandle(),
            .gbuffer_albedo   = pass.Resolve(albedo_access).GetBindlessHandle(),
            .gbuffer_normal   = pass.Resolve(normal_access).GetBindlessHandle(),
            .gbuffer_material = pass.Resolve(material_access).GetBindlessHandle(),
            .gbuffer_emissive = pass.Resolve(emissive_access).GetBindlessHandle(),
            .sampler          = pass.Resolve(sampler).GetBindlessHandle(),
        };

        const auto& render_target = pass.Resolve(target);
        cmd.SetViewPort({
            .x      = 0,
            .y      = 0,
            .width  = static_cast<float>(render_target.GetDesc().width),
            .height = static_cast<float>(render_target.GetDesc().height),
        });
        cmd.SetScissorRect({
            .x      = 0,
            .y      = 0,
            .width  = render_target.GetDesc().width,
            .height = render_target.GetDesc().height,
        });

        cmd.SetPipeline(*pipeline);
        cmd.PushBindlessMetaInfo({
            .handle = pass.Resolve(bindless_info_access).GetBindlessHandle(),
        });
        cmd.Draw(3);
    });
    lighting_pass_builder.Finish();

    return target;
}

}  // namespace hitagi::render::deferred
