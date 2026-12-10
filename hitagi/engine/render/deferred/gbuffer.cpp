module;
#include <cstddef>
export module render:deferred_gbuffer;
import interop.magic_enum;

import std;
import utils;
import math;
import core;
import gfx;
import asset;

import :deferred_types;
import :scene;

export namespace hitagi::render::deferred::passes {

struct GBufferOutput {
    rg::TextureHandle albedo;
    rg::TextureHandle normal;
    rg::TextureHandle material;
    rg::TextureHandle emissive;
    rg::TextureHandle object_material_id;
    rg::TextureHandle depth;
};

class DepthPrepass {
public:
    struct Desc {
        std::uint32_t width  = 1;
        std::uint32_t height = 1;
        gfx::Format   format = gfx::Format::D32_FLOAT;
    };

    struct BuildDesc {
        std::pmr::string                     pass_name;
        rg::TextureHandle                    depth;
        rg::GPUBufferHandle                  frame_constant;
        rg::GPUBufferHandle                  instance_constant;
        std::shared_ptr<gfx::RenderPipeline> pipeline;
        bool                                 clear_depth = true;
        std::uint32_t                        width       = 1;
        std::uint32_t                        height      = 1;
    };

    static auto CreateTarget(rg::RenderGraph& graph, const Desc& desc) -> rg::TextureHandle;
    static void Build(rg::RenderGraph& graph, const BuildDesc& desc);
};

class ShadowMapPass {
public:
    struct Desc {
        std::uint32_t width  = 1024;
        std::uint32_t height = 1024;
        gfx::Format   format = gfx::Format::D32_FLOAT;
    };

    struct BuildDesc {
        std::pmr::string                     pass_name;
        rg::TextureHandle                    shadow_map;
        rg::GPUBufferHandle                  light_frame_constant;
        rg::GPUBufferHandle                  instance_constant;
        std::shared_ptr<gfx::RenderPipeline> pipeline;
        bool                                 clear_depth = true;
        std::uint32_t                        width       = 1024;
        std::uint32_t                        height      = 1024;
    };

    static auto CreateTarget(rg::RenderGraph& graph, const Desc& desc) -> rg::TextureHandle;
    static void Build(rg::RenderGraph& graph, const BuildDesc& desc);
};

class ObjectMaterialIdPass {
public:
    struct Desc {
        std::uint32_t width  = 1;
        std::uint32_t height = 1;
        gfx::Format   format = gfx::Format::R32G32_UINT;
    };

    static auto CreateTarget(rg::RenderGraph& graph, const Desc& desc) -> rg::TextureHandle;
};

class GBuffer {
public:
    static void ValidateShaderLayout(const gfx::ShaderProgram& program);
    GBuffer(gfx::Device& device, gfx::BindlessUtils& bindings, const gfx::ShaderCompiler& compiler, ShaderSource shader);

    struct Desc {
        std::uint32_t width                     = 1;
        std::uint32_t height                    = 1;
        gfx::Format   albedo_format             = gfx::Format::R32G32B32A32_FLOAT;
        gfx::Format   normal_format             = gfx::Format::R8G8B8A8_UNORM;
        gfx::Format   material_format           = gfx::Format::R8G8B8A8_UNORM;
        gfx::Format   emissive_format           = gfx::Format::R11G11B10_FLOAT;
        gfx::Format   object_material_id_format = gfx::Format::R32G32_UINT;
    };

    struct AttributePassDesc {
        std::pmr::string                     pass_name;
        rg::TextureHandle                    target;
        rg::TextureHandle                    depth;
        rg::TextureHandle                    dependency;
        rg::GPUBufferHandle                  frame_constant;
        rg::GPUBufferHandle                  instance_constant;
        rg::GPUBufferHandle                  bindless_info;
        rg::SamplerHandle                    sampler;
        std::shared_ptr<gfx::RenderPipeline> pipeline;
        bool                                 clear_depth     = false;
        std::uint32_t                        width           = 1;
        std::uint32_t                        height          = 1;
        std::uint64_t                        instance_stride = 0;
        std::uint64_t                        bindless_stride = 0;
    };

    struct AlbedoPassDesc {
        std::pmr::string    pass_name;
        rg::TextureHandle   target;
        rg::TextureHandle   depth;
        FrameConstant       frame_constant;
        rg::GPUBufferHandle frame_constant_buffer;
        rg::GPUBufferHandle instance_constant_buffer;
        rg::GPUBufferHandle bindless_info_buffer;
        rg::SamplerHandle   sampler;
        gfx::Device::Type   device_type     = gfx::Device::Type::Mock;
        bool                clear_depth     = true;
        std::uint32_t       width           = 1;
        std::uint32_t       height          = 1;
        std::uint64_t       instance_stride = 0;
        std::uint64_t       bindless_stride = 0;
    };

    auto CreateTargets(rg::RenderGraph& graph, const Desc& desc) -> GBufferOutput;
    auto GetAlbedoPipeline() -> std::shared_ptr<gfx::RenderPipeline>;
    auto GetNormalPipeline() -> std::shared_ptr<gfx::RenderPipeline>;
    auto GetMaterialPipeline() -> std::shared_ptr<gfx::RenderPipeline>;
    auto GetEmissivePipeline() -> std::shared_ptr<gfx::RenderPipeline>;
    void BuildAlbedoPass(rg::RenderGraph& graph, RenderDrawState& draw_state, const AlbedoPassDesc& desc);
    void BuildAttributePass(rg::RenderGraph& graph, RenderDrawState& draw_state, const AttributePassDesc& desc);

private:
    void EnsureResources();

    gfx::Device&                         m_Device;
    gfx::BindlessUtils&                  m_Bindings;
    const gfx::ShaderCompiler&           m_ShaderCompiler;
    ShaderSource                         m_Shader;
    gfx::ShaderStructLayout              m_MaterialLayout;
    std::shared_ptr<gfx::Shader>         m_VS;
    std::shared_ptr<gfx::Shader>         m_AlbedoPS;
    std::shared_ptr<gfx::Shader>         m_NormalPS;
    std::shared_ptr<gfx::Shader>         m_MaterialPS;
    std::shared_ptr<gfx::Shader>         m_EmissivePS;
    std::shared_ptr<gfx::RenderPipeline> m_AlbedoPipeline;
    std::shared_ptr<gfx::RenderPipeline> m_NormalPipeline;
    std::shared_ptr<gfx::RenderPipeline> m_MaterialPipeline;
    std::shared_ptr<gfx::RenderPipeline> m_EmissivePipeline;
};

}  // namespace hitagi::render::deferred::passes

namespace hitagi::render::deferred {

auto CountDraws(const RenderDrawState& draw_state) noexcept -> std::size_t {
    std::size_t result = 0;
    for (const auto& instance_info : draw_state.instance_infos) {
        result += instance_info.mesh->sub_meshes.size();
    }
    return std::max<std::size_t>(1, result);
}

void UploadMaterialData(
    const asset::MaterialPass& material_pass,
    gfx::GPUBuffer&            material_data_buffer) {
    const auto& material_data = material_pass.material_data;
    if (material_data.Empty()) return;

    auto* const mapped_data = static_cast<std::byte*>(material_data_buffer.Map());
    std::memcpy(mapped_data, material_data.GetData(), material_data.GetDataSize());
    material_data_buffer.UnMap();
}

auto passes::DepthPrepass::CreateTarget(rg::RenderGraph& graph, const Desc& desc) -> rg::TextureHandle {
    return graph.Create(gfx::TextureDesc{
        .name        = std::pmr::string(std::format("depth_prepass_{}", graph.GetFrameIndex())),
        .width       = desc.width,
        .height      = desc.height,
        .format      = desc.format,
        .clear_value = gfx::ClearDepthStencil{
            .depth   = 1.0f,
            .stencil = 0,
        },
        .usages = gfx::TextureUsageFlags::DepthStencil | gfx::TextureUsageFlags::SRV,
    });
}

void passes::DepthPrepass::Build(rg::RenderGraph& graph, const BuildDesc& desc) {
    auto& render_graph = graph;
    if (!render_graph.IsValid(desc.depth) ||
        !render_graph.IsValid(desc.frame_constant) ||
        !render_graph.IsValid(desc.instance_constant) ||
        !desc.pipeline) {
        return;
    }

    const auto pass_name      = desc.pass_name.empty()
                                    ? std::pmr::string(std::format("DepthPrepass-{}", render_graph.GetFrameIndex()))
                                    : desc.pass_name;
    const auto scratch_target = render_graph.Create(gfx::TextureDesc{
        .name        = std::pmr::string(std::format("{}_scratch_color", pass_name)),
        .width       = desc.width,
        .height      = desc.height,
        .format      = gfx::Format::R8G8B8A8_UNORM,
        .clear_value = math::Color::Black(),
        .usages      = gfx::TextureUsageFlags::RenderTarget,
    });

    rg::RenderPassBuilder pass_builder(render_graph);
    pass_builder.SetName(pass_name);
    pass_builder.SetRenderTarget(scratch_target, true);
    pass_builder.SetDepthStencil(desc.depth, desc.clear_depth);
    pass_builder.Read(desc.frame_constant, {.element_count = 0}, gfx::PipelineStage::VertexShader);
    pass_builder.Read(desc.instance_constant, {.element_count = 0}, gfx::PipelineStage::VertexShader);
    pass_builder.SetExecutor([=](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
        auto& cmd = pass.GetCmd();
        cmd.SetViewPort({
            .x      = 0,
            .y      = 0,
            .width  = static_cast<float>(desc.width),
            .height = static_cast<float>(desc.height),
        });
        cmd.SetScissorRect({
            .x      = 0,
            .y      = 0,
            .width  = desc.width,
            .height = desc.height,
        });
        cmd.SetPipeline(*desc.pipeline);
    });
    pass_builder.Finish();
}

auto passes::ShadowMapPass::CreateTarget(rg::RenderGraph& graph, const Desc& desc) -> rg::TextureHandle {
    return graph.Create(gfx::TextureDesc{
        .name        = std::pmr::string(std::format("shadow_map_{}", graph.GetFrameIndex())),
        .width       = desc.width,
        .height      = desc.height,
        .format      = desc.format,
        .clear_value = gfx::ClearDepthStencil{
            .depth   = 1.0f,
            .stencil = 0,
        },
        .usages = gfx::TextureUsageFlags::DepthStencil | gfx::TextureUsageFlags::SRV,
    });
}

void passes::ShadowMapPass::Build(rg::RenderGraph& graph, const BuildDesc& desc) {
    auto& render_graph = graph;
    if (!render_graph.IsValid(desc.shadow_map) ||
        !render_graph.IsValid(desc.light_frame_constant) ||
        !render_graph.IsValid(desc.instance_constant) ||
        !desc.pipeline) {
        return;
    }

    const auto pass_name      = desc.pass_name.empty()
                                    ? std::pmr::string(std::format("ShadowMapPass-{}", render_graph.GetFrameIndex()))
                                    : desc.pass_name;
    const auto scratch_target = render_graph.Create(gfx::TextureDesc{
        .name        = std::pmr::string(std::format("{}_scratch_color", pass_name)),
        .width       = desc.width,
        .height      = desc.height,
        .format      = gfx::Format::R8G8B8A8_UNORM,
        .clear_value = math::Color::Black(),
        .usages      = gfx::TextureUsageFlags::RenderTarget,
    });

    rg::RenderPassBuilder pass_builder(render_graph);
    pass_builder.SetName(pass_name);
    pass_builder.SetRenderTarget(scratch_target, true);
    pass_builder.SetDepthStencil(desc.shadow_map, desc.clear_depth);
    pass_builder.Read(desc.light_frame_constant, {.element_count = 0}, gfx::PipelineStage::VertexShader);
    pass_builder.Read(desc.instance_constant, {.element_count = 0}, gfx::PipelineStage::VertexShader);
    pass_builder.SetExecutor([=](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
        auto& cmd = pass.GetCmd();
        cmd.SetViewPort({
            .x      = 0,
            .y      = 0,
            .width  = static_cast<float>(desc.width),
            .height = static_cast<float>(desc.height),
        });
        cmd.SetScissorRect({
            .x      = 0,
            .y      = 0,
            .width  = desc.width,
            .height = desc.height,
        });
        cmd.SetPipeline(*desc.pipeline);
    });
    pass_builder.Finish();
}

auto passes::ObjectMaterialIdPass::CreateTarget(rg::RenderGraph& graph, const Desc& desc) -> rg::TextureHandle {
    return graph.Create(gfx::TextureDesc{
        .name        = std::pmr::string(std::format("object_material_id_{}", graph.GetFrameIndex())),
        .width       = desc.width,
        .height      = desc.height,
        .format      = desc.format,
        .clear_value = math::Color{0.0f, 0.0f, 0.0f, 0.0f},
        .usages      = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::SRV,
    });
}

void passes::GBuffer::ValidateShaderLayout(const gfx::ShaderProgram& program) {
    {
        const std::array fields{
            gfx::MakeShaderField<decltype(ViewConstant::camera_pos)>("camera_pos", offsetof(ViewConstant, camera_pos)),
            gfx::MakeShaderField<decltype(ViewConstant::view)>("view", offsetof(ViewConstant, view)),
            gfx::MakeShaderField<decltype(ViewConstant::projection)>("projection", offsetof(ViewConstant, projection)),
            gfx::MakeShaderField<decltype(ViewConstant::proj_view)>("proj_view", offsetof(ViewConstant, proj_view)),
            gfx::MakeShaderField<decltype(ViewConstant::inv_view)>("inv_view", offsetof(ViewConstant, inv_view)),
            gfx::MakeShaderField<decltype(ViewConstant::inv_projection)>("inv_projection", offsetof(ViewConstant, inv_projection)),
            gfx::MakeShaderField<decltype(ViewConstant::inv_proj_view)>("inv_proj_view", offsetof(ViewConstant, inv_proj_view)),
        };
        program.ReflectStorageStruct("FrameConstant").Validate(fields, sizeof(ViewConstant));
    }
    {
        const std::array fields{
            gfx::MakeShaderField<decltype(InstanceConstant::model)>("model", offsetof(InstanceConstant, model)),
        };
        program.ReflectStorageStruct("InstanceConstant").Validate(fields, sizeof(InstanceConstant));
    }
    {
        const std::array fields{
            gfx::MakeShaderField<decltype(DrawBindlessInfo::frame_constant)>("frame_constant", offsetof(DrawBindlessInfo, frame_constant)),
            gfx::MakeShaderField<decltype(DrawBindlessInfo::instance_constant)>("instance_constant", offsetof(DrawBindlessInfo, instance_constant)),
            gfx::MakeShaderField<decltype(DrawBindlessInfo::instance_index)>("instance_index", offsetof(DrawBindlessInfo, instance_index)),
            gfx::MakeShaderField<decltype(DrawBindlessInfo::instance_stride)>("instance_stride", offsetof(DrawBindlessInfo, instance_stride)),
            gfx::MakeShaderField<decltype(DrawBindlessInfo::material_data)>("material_data", offsetof(DrawBindlessInfo, material_data)),
            gfx::MakeShaderField<decltype(DrawBindlessInfo::sampler)>("base_sampler", offsetof(DrawBindlessInfo, sampler)),
        };
        program.ReflectStorageStruct("BindlessInfo").Validate(fields, sizeof(DrawBindlessInfo));
    }
}

passes::GBuffer::GBuffer(gfx::Device& device, gfx::BindlessUtils& bindings, const gfx::ShaderCompiler& compiler, ShaderSource shader)
    : m_Device(device), m_Bindings(bindings), m_ShaderCompiler(compiler), m_Shader(std::move(shader)) {
    if (m_Device.device_type == gfx::Device::Type::Mock) return;
    const auto target  = m_Device.device_type == gfx::Device::Type::DX12 ? gfx::ShaderTarget::DXIL : m_Device.device_type == gfx::Device::Type::Metal ? gfx::ShaderTarget::Metal
                                                                                                                                                      : gfx::ShaderTarget::SPIRV;
    const auto program = m_ShaderCompiler.LoadProgram({.modules = {{.source_code = m_Shader.code, .path = m_Shader.path}}}, target);
    ValidateShaderLayout(*program);
    m_MaterialLayout = program->ReflectStorageStruct("MaterialData");
}

void passes::GBuffer::EnsureResources() {
    if (m_AlbedoPipeline != nullptr &&
        m_NormalPipeline != nullptr &&
        m_MaterialPipeline != nullptr &&
        m_EmissivePipeline != nullptr) {
        return;
    }

    m_VS = hitagi::gfx::Shader::Create(
        m_Device,
        m_ShaderCompiler,
        {
            .name    = "deferred-gbuffer-vs",
            .type    = gfx::ShaderType::Vertex,
            .entry   = "VSMain",
            .program = {.modules = {{.source_code = m_Shader.code, .path = m_Shader.path}}},
        });
    m_AlbedoPS = hitagi::gfx::Shader::Create(
        m_Device,
        m_ShaderCompiler,
        {
            .name    = "deferred-gbuffer-albedo-ps",
            .type    = gfx::ShaderType::Pixel,
            .entry   = "PSAlbedoMain",
            .program = {.modules = {{.source_code = m_Shader.code, .path = m_Shader.path}}},
        });
    m_NormalPS = hitagi::gfx::Shader::Create(
        m_Device,
        m_ShaderCompiler,
        {
            .name    = "deferred-gbuffer-normal-ps",
            .type    = gfx::ShaderType::Pixel,
            .entry   = "PSNormalMain",
            .program = {.modules = {{.source_code = m_Shader.code, .path = m_Shader.path}}},
        });
    m_MaterialPS = hitagi::gfx::Shader::Create(
        m_Device,
        m_ShaderCompiler,
        {
            .name    = "deferred-gbuffer-material-ps",
            .type    = gfx::ShaderType::Pixel,
            .entry   = "PSMaterialMain",
            .program = {.modules = {{.source_code = m_Shader.code, .path = m_Shader.path}}},
        });
    m_EmissivePS = hitagi::gfx::Shader::Create(
        m_Device,
        m_ShaderCompiler,
        {
            .name    = "deferred-gbuffer-emissive-ps",
            .type    = gfx::ShaderType::Pixel,
            .entry   = "PSEmissiveMain",
            .program = {.modules = {{.source_code = m_Shader.code, .path = m_Shader.path}}},
        });

    const auto& vertex_layout = m_VS->GetVertexLayout();

    auto make_pipeline = [&](std::string_view name, const std::shared_ptr<gfx::Shader>& pixel_shader, gfx::Format format, bool depth_write) {
        return hitagi::gfx::RenderPipeline::Create(
            m_Device,
            m_Bindings,
            {
                .name                = std::pmr::string(name),
                .assembly_state      = {.primitive = gfx::PrimitiveTopology::TriangleList},
                .vertex_input_layout = vertex_layout,
                .rasterization_state = {.cull_mode = gfx::CullMode::None},
                .depth_stencil_state = {
                    .depth_test_enable  = true,
                    .depth_write_enable = depth_write,
                    .depth_compare_op   = depth_write ? gfx::CompareOp::Less : gfx::CompareOp::LessEqual,
                },
                .render_format        = format,
                .depth_stencil_format = gfx::Format::D32_FLOAT,
            },
            {m_VS, pixel_shader});
    };

    m_AlbedoPipeline   = make_pipeline("deferred-gbuffer-albedo", m_AlbedoPS, gfx::Format::R32G32B32A32_FLOAT, true);
    m_NormalPipeline   = make_pipeline("deferred-gbuffer-normal", m_NormalPS, gfx::Format::R8G8B8A8_UNORM, false);
    m_MaterialPipeline = make_pipeline("deferred-gbuffer-material", m_MaterialPS, gfx::Format::R8G8B8A8_UNORM, false);
    m_EmissivePipeline = make_pipeline("deferred-gbuffer-emissive", m_EmissivePS, gfx::Format::R11G11B10_FLOAT, false);
}

auto passes::GBuffer::CreateTargets(rg::RenderGraph& graph, const Desc& desc) -> GBufferOutput {
    auto& render_graph = graph;
    return GBufferOutput{
        .albedo             = render_graph.Create(gfx::TextureDesc{
            .name        = std::pmr::string(std::format("deferred_gbuffer_albedo_{}", render_graph.GetFrameIndex())),
            .width       = desc.width,
            .height      = desc.height,
            .format      = desc.albedo_format,
            .clear_value = math::Color{0.0f, 0.0f, 0.0f, 0.0f},
            .usages      = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::SRV,
        }),
        .normal             = render_graph.Create(gfx::TextureDesc{
            .name        = std::pmr::string(std::format("deferred_gbuffer_normal_{}", render_graph.GetFrameIndex())),
            .width       = desc.width,
            .height      = desc.height,
            .format      = desc.normal_format,
            .clear_value = math::Color{0.5f, 0.5f, 1.0f, 0.0f},
            .usages      = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::SRV,
        }),
        .material           = render_graph.Create(gfx::TextureDesc{
            .name        = std::pmr::string(std::format("deferred_gbuffer_material_{}", render_graph.GetFrameIndex())),
            .width       = desc.width,
            .height      = desc.height,
            .format      = desc.material_format,
            .clear_value = math::Color{0.0f, 0.5f, 1.0f, 0.0f},
            .usages      = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::SRV,
        }),
        .emissive           = render_graph.Create(gfx::TextureDesc{
            .name        = std::pmr::string(std::format("deferred_gbuffer_emissive_{}", render_graph.GetFrameIndex())),
            .width       = desc.width,
            .height      = desc.height,
            .format      = desc.emissive_format,
            .clear_value = math::Color{0.0f, 0.0f, 0.0f, 0.0f},
            .usages      = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::SRV,
        }),
        .object_material_id = render_graph.Create(gfx::TextureDesc{
            .name        = std::pmr::string(std::format("deferred_object_material_id_{}", render_graph.GetFrameIndex())),
            .width       = desc.width,
            .height      = desc.height,
            .format      = desc.object_material_id_format,
            .clear_value = math::Color{0.0f, 0.0f, 0.0f, 0.0f},
            .usages      = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::SRV,
        }),
        .depth              = render_graph.Create(gfx::TextureDesc{
            .name        = std::pmr::string(std::format("deferred_depth_stencil_{}", render_graph.GetFrameIndex())),
            .width       = desc.width,
            .height      = desc.height,
            .format      = gfx::Format::D32_FLOAT,
            .clear_value = gfx::ClearDepthStencil{
                .depth   = 1.0f,
                .stencil = 0,
            },
            .usages = gfx::TextureUsageFlags::DepthStencil,
        }),
    };
}

auto passes::GBuffer::GetAlbedoPipeline() -> std::shared_ptr<gfx::RenderPipeline> {
    EnsureResources();
    return m_AlbedoPipeline;
}

auto passes::GBuffer::GetNormalPipeline() -> std::shared_ptr<gfx::RenderPipeline> {
    EnsureResources();
    return m_NormalPipeline;
}

auto passes::GBuffer::GetMaterialPipeline() -> std::shared_ptr<gfx::RenderPipeline> {
    EnsureResources();
    return m_MaterialPipeline;
}

auto passes::GBuffer::GetEmissivePipeline() -> std::shared_ptr<gfx::RenderPipeline> {
    EnsureResources();
    return m_EmissivePipeline;
}

void passes::GBuffer::BuildAlbedoPass(rg::RenderGraph& graph, RenderDrawState& draw_state, const AlbedoPassDesc& desc) {
    auto& render_graph = graph;
    if (!render_graph.IsValid(desc.target) ||
        !render_graph.IsValid(desc.depth) ||
        !render_graph.IsValid(desc.frame_constant_buffer) ||
        !render_graph.IsValid(desc.instance_constant_buffer) ||
        !render_graph.IsValid(desc.bindless_info_buffer) ||
        !render_graph.IsValid(desc.sampler)) {
        return;
    }

    const auto draw_count = CountDraws(draw_state);
    const auto batches    = render::BuildRenderBatches(std::span<const InstanceInfo>(draw_state.instance_infos),
                                                       [&](const auto& material) {
                                                        if (!material) return false;
                                                        const auto found = draw_state.material_infos.find(material.get());
                                                        return found != draw_state.material_infos.end() && found->second.pipeline &&
                                                               found->second.pass_participation.Participates(MaterialPass::GBuffer);
                                                       });

    std::unordered_map<rg::GPUBufferHandle, rg::GPUBufferEdgeHandle> material_accesses;
    rg::RenderPassBuilder                                            builder(render_graph);
    builder.SetName(desc.pass_name);
    builder.SetRenderTarget(desc.target, true);
    builder.SetDepthStencil(desc.depth, desc.clear_depth);
    const auto frame_constant_buffer_access = builder.Read(
        desc.frame_constant_buffer,
        {
            .offset        = 0,
            .element_size  = sizeof(FrameConstant),
            .element_count = 1,
        },
        gfx::PipelineStage::VertexShader);
    const auto instance_constant_buffer_access = builder.Read(
        desc.instance_constant_buffer,
        {
            .offset         = 0,
            .element_size   = sizeof(InstanceConstant),
            .element_count  = std::max<std::size_t>(1, draw_state.instance_infos.size()),
            .element_stride = desc.instance_stride,
        },
        gfx::PipelineStage::VertexShader);
    const auto bindless_info_buffer_access = builder.Read(
        desc.bindless_info_buffer,
        {
            .offset         = 0,
            .element_size   = sizeof(DrawBindlessInfo),
            .element_count  = std::max<std::size_t>(1, draw_count),
            .element_stride = desc.bindless_stride,
        },
        gfx::PipelineStage::All);
    builder.AddSampler(desc.sampler);

    for (const auto& [_, material_info] : draw_state.material_infos) {
        if (!material_info.pass_participation.Participates(MaterialPass::GBuffer)) continue;
        const auto* material_pass = material_info.material ? material_info.material->FindPass(material_info.material_pass_contract) : nullptr;
        if (material_pass) {
            material_accesses[material_info.material_data] = builder.Read(material_info.material_data, {.offset = 0, .element_size = material_pass->material_data.GetDataSize(), .element_count = 1});
        }
    }
    for (const auto& [_, mesh_info] : draw_state.mesh_infos) {
        magic_enum::enum_for_each<asset::VertexAttribute>([&](asset::VertexAttribute attr) {
            const auto handle = mesh_info.vertices[attr];
            if (handle) {
                builder.ReadAsVertices(handle);
            }
        });
        builder.ReadAsIndices(mesh_info.indices);
    }

    builder.SetExecutor([&draw_state, batches, desc, material_accesses, frame_constant_buffer_access, instance_constant_buffer_access, bindless_info_buffer_access](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
        auto& cmd = pass.GetCmd();

        pass.Resolve(frame_constant_buffer_access).GetMappedSpan<FrameConstant>().front() = desc.frame_constant;
        auto bindless_infos                                                               = pass.Resolve(bindless_info_buffer_access).GetMappedSpan<DrawBindlessInfo>();

        const auto& render_target = pass.Resolve(desc.target);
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

        for (auto* const material : draw_state.active_materials) {
            auto  material_info        = draw_state.material_infos.at(material);
            auto& material_data_buffer = pass.Resolve(material_info.material_data);
            if (!material_info.pass_participation.Participates(MaterialPass::GBuffer)) continue;
            const auto* material_pass = material_info.material ? material_info.material->FindPass(material_info.material_pass_contract) : nullptr;
            if (!material_pass) continue;
            UploadMaterialData(
                *material_pass,
                material_data_buffer);
        }

        auto instance_constant = pass.Resolve(instance_constant_buffer_access).GetMappedSpan<InstanceConstant>();
        for (const auto& instance_info : draw_state.instance_infos) {
            instance_constant[instance_info.instance_index] = instance_info.instance_data;
        }

        std::size_t draw_index = 0;
        for (const auto& batch : batches) {
            const auto& instance_info = draw_state.instance_infos[batch.first_instance];
            const auto& mesh_info     = draw_state.mesh_infos.at({instance_info.mesh.get(), instance_info.deformed_vertices.get(), instance_info.skin_pose.get()});
            const auto& sub_mesh      = batch.sub_mesh;
            if (!sub_mesh.material) continue;
            const auto material_info_iter = draw_state.material_infos.find(sub_mesh.material.get());
            if (material_info_iter == draw_state.material_infos.end()) continue;
            const auto& material_info = material_info_iter->second;
            if (!material_info.pass_participation.Participates(MaterialPass::GBuffer)) continue;
            if (!material_info.pipeline) continue;
            auto& pipeline = *material_info.pipeline;

            cmd.SetPipeline(pipeline);

            bindless_infos[draw_index] = {
                .frame_constant    = pass.Resolve(frame_constant_buffer_access).GetBindlessHandle(),
                .instance_constant = pass.Resolve(instance_constant_buffer_access).GetBindlessHandle(),
                .instance_index    = static_cast<std::uint32_t>(instance_info.instance_index),
                .instance_stride   = static_cast<std::uint32_t>(pass.Resolve(instance_constant_buffer_access).GetDesc().element_stride),
                .material_data     = pass.Resolve(material_accesses.at(material_info.material_data)).GetBindlessHandle(),
                .sampler           = pass.Resolve(desc.sampler).GetBindlessHandle(),
            };

            cmd.PushBindlessMetaInfo({
                .handle        = pass.Resolve(bindless_info_buffer_access).GetBindlessHandle(),
                .record_index  = static_cast<std::uint32_t>(draw_index),
                .record_stride = static_cast<std::uint32_t>(pass.Resolve(bindless_info_buffer_access).GetDesc().element_stride),
            });
            for (const auto& vertex_attr : pipeline.GetDesc().vertex_input_layout) {
                auto mesh_attr   = asset::semantic_to_vertex_attribute(vertex_attr.semantic);
                auto attr_handle = mesh_info.vertices[mesh_attr];
                if (attr_handle) {
                    cmd.SetVertexBuffers(vertex_attr.binding, {{pass.Resolve(attr_handle)}}, {{0}});
                }
            }
            cmd.SetIndexBuffer(pass.Resolve(mesh_info.indices), 0, mesh_info.index_format);
            cmd.DrawIndexed(sub_mesh.index_count, batch.instance_count, sub_mesh.index_offset, sub_mesh.vertex_offset);
            ++draw_index;
        }
    });

    builder.Finish();
}

void passes::GBuffer::BuildAttributePass(rg::RenderGraph& graph, RenderDrawState& draw_state, const AttributePassDesc& desc) {
    auto& render_graph = graph;
    if (!render_graph.IsValid(desc.target) ||
        !render_graph.IsValid(desc.depth) ||
        !render_graph.IsValid(desc.dependency) ||
        !render_graph.IsValid(desc.frame_constant) ||
        !render_graph.IsValid(desc.instance_constant) ||
        !render_graph.IsValid(desc.bindless_info) ||
        !render_graph.IsValid(desc.sampler) ||
        !desc.pipeline) {
        return;
    }

    const auto draw_count = CountDraws(draw_state);
    const auto batches    = render::BuildRenderBatches(std::span<const InstanceInfo>(draw_state.instance_infos),
                                                       [&](const auto& material) {
                                                        if (!material) return false;
                                                        const auto found = draw_state.material_infos.find(material.get());
                                                        return found != draw_state.material_infos.end() && found->second.pipeline &&
                                                               found->second.pass_participation.Participates(MaterialPass::GBuffer);
                                                       });

    std::unordered_map<rg::GPUBufferHandle, rg::GPUBufferEdgeHandle> material_accesses;
    rg::RenderPassBuilder                                            builder(render_graph);
    builder.SetName(desc.pass_name);
    builder.SetRenderTarget(desc.target, true);
    builder.ReadDepthStencil(desc.depth);
    builder.Read(desc.dependency, {}, gfx::PipelineStage::PixelShader);
    const auto frame_constant_access = builder.Read(
        desc.frame_constant,
        {
            .offset        = 0,
            .element_size  = sizeof(FrameConstant),
            .element_count = 1,
        },
        gfx::PipelineStage::VertexShader);
    const auto instance_constant_access = builder.Read(
        desc.instance_constant,
        {
            .offset         = 0,
            .element_size   = sizeof(InstanceConstant),
            .element_count  = std::max<std::size_t>(1, draw_state.instance_infos.size()),
            .element_stride = desc.instance_stride,
        },
        gfx::PipelineStage::VertexShader);
    const auto bindless_info_access = builder.Read(
        desc.bindless_info,
        {
            .offset         = 0,
            .element_size   = sizeof(DrawBindlessInfo),
            .element_count  = std::max<std::size_t>(1, draw_count),
            .element_stride = desc.bindless_stride,
        },
        gfx::PipelineStage::All);
    builder.AddSampler(desc.sampler);

    for (const auto& [mesh, mesh_info] : draw_state.mesh_infos) {
        magic_enum::enum_for_each<asset::VertexAttribute>([&](asset::VertexAttribute attr) {
            const auto handle = mesh_info.vertices[attr];
            if (handle) {
                builder.ReadAsVertices(handle);
            }
        });
        builder.ReadAsIndices(mesh_info.indices);
    }
    for (const auto& [_, material_info] : draw_state.material_infos) {
        if (!material_info.pass_participation.Participates(MaterialPass::GBuffer)) continue;
        const auto* material_pass = material_info.material ? material_info.material->FindPass(material_info.material_pass_contract) : nullptr;
        if (material_pass) {
            if (m_Device.device_type != gfx::Device::Type::Mock)
                m_MaterialLayout.Validate(asset::MaterialDataFields(material_pass->bindings), material_pass->material_data.GetDataSize());
            material_accesses[material_info.material_data] = builder.Read(material_info.material_data, {.offset = 0, .element_size = material_pass->material_data.GetDataSize(), .element_count = 1});
        }
    }
    builder.SetExecutor([&draw_state, batches, desc, material_accesses, frame_constant_access, instance_constant_access, bindless_info_access](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
        auto& cmd = pass.GetCmd();

        auto bindless_infos = pass.Resolve(bindless_info_access).GetMappedSpan<DrawBindlessInfo>();

        const auto& render_target = pass.Resolve(desc.target);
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

        auto& pipeline = *desc.pipeline;
        cmd.SetPipeline(pipeline);

        std::size_t draw_index = 0;
        for (const auto& batch : batches) {
            const auto& instance_info = draw_state.instance_infos[batch.first_instance];
            const auto& mesh_info     = draw_state.mesh_infos.at({instance_info.mesh.get(), instance_info.deformed_vertices.get(), instance_info.skin_pose.get()});
            const auto& sub_mesh      = batch.sub_mesh;
            if (!sub_mesh.material) continue;
            const auto material_info_iter = draw_state.material_infos.find(sub_mesh.material.get());
            if (material_info_iter == draw_state.material_infos.end()) continue;
            const auto& material_info = material_info_iter->second;
            if (!material_info.pass_participation.Participates(MaterialPass::GBuffer)) continue;
            bindless_infos[draw_index] = {
                .frame_constant    = pass.Resolve(frame_constant_access).GetBindlessHandle(),
                .instance_constant = pass.Resolve(instance_constant_access).GetBindlessHandle(),
                .instance_index    = static_cast<std::uint32_t>(instance_info.instance_index),
                .instance_stride   = static_cast<std::uint32_t>(pass.Resolve(instance_constant_access).GetDesc().element_stride),
                .material_data     = pass.Resolve(material_accesses.at(material_info.material_data)).GetBindlessHandle(),
                .sampler           = pass.Resolve(desc.sampler).GetBindlessHandle(),
            };

            cmd.PushBindlessMetaInfo({
                .handle        = pass.Resolve(bindless_info_access).GetBindlessHandle(),
                .record_index  = static_cast<std::uint32_t>(draw_index),
                .record_stride = static_cast<std::uint32_t>(pass.Resolve(bindless_info_access).GetDesc().element_stride),
            });
            for (const auto& vertex_attr : pipeline.GetDesc().vertex_input_layout) {
                auto mesh_attr   = asset::semantic_to_vertex_attribute(vertex_attr.semantic);
                auto attr_handle = mesh_info.vertices[mesh_attr];
                if (attr_handle) {
                    cmd.SetVertexBuffers(vertex_attr.binding, {{pass.Resolve(attr_handle)}}, {{0}});
                }
            }
            cmd.SetIndexBuffer(pass.Resolve(mesh_info.indices), 0, mesh_info.index_format);
            cmd.DrawIndexed(sub_mesh.index_count, batch.instance_count, sub_mesh.index_offset, sub_mesh.vertex_offset);
            ++draw_index;
        }
    });

    builder.Finish();
}

}  // namespace hitagi::render::deferred
