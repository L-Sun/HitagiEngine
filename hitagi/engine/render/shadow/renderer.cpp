module;
#include <cstddef>
export module render:shadow;
import std;
import gfx;
import asset;
import math;
import utils;
import :skinning;
export import :scene;

export namespace hitagi::render::shadow {
struct DirectionalCascadeRequest {
    // Engine projection convention: NDC z [-1,1], view looks down -Z.
    math::mat4f   inverse_view_projection = math::mat4f::identity();
    float         near_plane = 0.1f, far_plane = 100.0f;
    math::vec3f   direction_to_light = {0, 1, 0};
    std::uint32_t count = 4, resolution = 1024;
    float         split_lambda  = 0.5f;
    float         caster_margin = 10.0f;  // Extend toward the light for off-frustum casters.
};
struct DirectionalCascades {
    std::array<math::mat4f, 4> matrices{};    // World -> shadow clip; depth [0,1].
    math::vec4f                far_splits{};  // Positive view-space distances.
    std::uint32_t              count = 0, resolution = 0;
};
auto ComputeDirectionalCascades(const DirectionalCascadeRequest& request) -> DirectionalCascades;
struct DirectionalShadowRequest {
    std::span<const RenderDrawItem> draw_items;
    DirectionalCascades             cascades;
};
struct DirectionalShadowResult {
    rg::TextureHandle   atlas;
    rg::GPUBufferHandle parameters;  // ShadowParameters, accessed as one storage record.
};
struct ShadowParameters {
    std::array<math::mat4f, 4> matrices;
    math::vec4f                far_splits;
    std::uint32_t              count, resolution;
};
struct ShadowSampleBindings {
    gfx::BindlessHandle atlas, parameters;
};
void ValidateShaderLayouts(const gfx::ShaderProgram& program);
class DirectionalShadowRenderer {
public:
    explicit DirectionalShadowRenderer(const asset::ResourceLoadContext& context);
    // Opaque geometry only. Copies draw transforms and retains imported geometry;
    // execute before the next Build on this renderer (GpuSkinning frame cache).
    auto Build(rg::RenderGraph& graph, const DirectionalShadowRequest& request) -> DirectionalShadowResult;

private:
    asset::ResourceLoadContext           m_Context;
    GpuSkinning                          m_Skinning;
    std::shared_ptr<gfx::RenderPipeline> m_Pipeline;
};
}  // namespace hitagi::render::shadow
namespace hitagi::render::shadow {
auto ComputeDirectionalCascades(const DirectionalCascadeRequest& request) -> DirectionalCascades {
    if (request.count < 1 || request.count > 4 || request.resolution < 4 || request.resolution > 8192 || request.resolution * request.count > 16384 ||
        !std::isfinite(request.near_plane) || !std::isfinite(request.far_plane) || request.near_plane <= 0 || request.far_plane <= request.near_plane ||
        !std::isfinite(request.split_lambda) || request.split_lambda < 0 || request.split_lambda > 1 ||
        !std::isfinite(request.caster_margin) || request.caster_margin < 0 || !std::isfinite(request.direction_to_light.norm()) || request.direction_to_light.norm() < 1e-6f)
        throw std::invalid_argument("Invalid directional cascade settings");
    const auto                 z  = math::normalize(request.direction_to_light);
    const auto                 up = std::abs(z.y) > 0.99f ? math::vec3f(0, 0, 1) : math::vec3f(0, 1, 0);
    const auto                 x = math::normalize(math::cross(up, z)), y = math::cross(z, x);
    std::array<math::vec3f, 8> frustum;
    for (unsigned i = 0; i < 8; ++i) {
        const auto p = request.inverse_view_projection * math::vec4f(i & 1 ? 1.f : -1.f, i & 2 ? 1.f : -1.f, i & 4 ? 1.f : -1.f, 1.f);
        if (!std::isfinite(p.w) || std::abs(p.w) < 1e-8f) throw std::invalid_argument("Invalid finite camera frustum");
        frustum[i] = math::vec3f(p.xyz) / p.w;
        for (unsigned c = 0; c < 3; ++c)
            if (!std::isfinite(frustum[i][c])) throw std::invalid_argument("Nonfinite camera frustum");
    }
    DirectionalCascades result{.count = request.count, .resolution = request.resolution};
    float               previous = request.near_plane;
    for (unsigned cascade = 0; cascade < request.count; ++cascade) {
        const float t              = float(cascade + 1) / request.count;
        const float split          = cascade + 1 == request.count ? request.far_plane : std::lerp(std::lerp(request.near_plane, request.far_plane, t), request.near_plane * std::pow(request.far_plane / request.near_plane, t), request.split_lambda);
        result.far_splits[cascade] = split;
        std::array<math::vec3f, 8> corners;
        math::vec3f                center{};
        for (unsigned i = 0; i < 8; ++i) {
            const float fraction = ((i & 4 ? split : previous) - request.near_plane) / (request.far_plane - request.near_plane);
            corners[i]           = frustum[i % 4] + (frustum[i % 4 + 4] - frustum[i % 4]) * fraction;
            center += corners[i] / 8.f;
        }
        float radius = 0;
        for (const auto& p : corners) radius = std::max(radius, (p - center).norm());
        // Quantized enclosing sphere keeps XY scale invariant under camera rotation.
        // One texel guard on each side preserves coverage after center snapping.
        radius = std::ceil(radius * 16.f) / 16.f;
        radius *= float(request.resolution) / (request.resolution - 2);
        if (!(radius > 0) || !std::isfinite(radius)) throw std::invalid_argument("Degenerate camera frustum");
        const float texel = 2 * radius / request.resolution;
        const float cx    = std::round(math::dot(x, center) / texel) * texel;
        const float cy    = std::round(math::dot(y, center) / texel) * texel;
        float       min_z = std::numeric_limits<float>::max(), max_z = std::numeric_limits<float>::lowest();
        for (const auto& p : corners) {
            min_z = std::min(min_z, math::dot(z, p));
            max_z = std::max(max_z, math::dot(z, p));
        }
        max_z += request.caster_margin;
        const float range        = std::max(max_z - min_z, 0.001f);
        result.matrices[cascade] = {
            {x.x / radius, x.y / radius, x.z / radius, -cx / radius},
            {y.x / radius, y.y / radius, y.z / radius, -cy / radius},
            {-z.x / range, -z.y / range, -z.z / range, max_z / range},
            {0, 0, 0, 1}};
        previous = split;
    }
    return result;
}
struct ShadowDraw {
    math::mat4f matrix;
};
void ValidateShaderLayouts(const gfx::ShaderProgram& program) {
    const std::array fields{
        gfx::ShaderField{.name = "matrices", .slang_type = "float4x4[4]", .offset = offsetof(ShadowParameters, matrices), .size = sizeof(ShadowParameters::matrices)},
        gfx::MakeShaderField<decltype(ShadowParameters::far_splits)>("far_splits", offsetof(ShadowParameters, far_splits)),
        gfx::MakeShaderField<decltype(ShadowParameters::count)>("count", offsetof(ShadowParameters, count)),
        gfx::MakeShaderField<decltype(ShadowParameters::resolution)>("resolution", offsetof(ShadowParameters, resolution)),
    };
    program.ReflectStorageStruct("ShadowParameters").Validate(fields, sizeof(ShadowParameters));
    const std::array draw{gfx::MakeShaderField<decltype(ShadowDraw::matrix)>("matrix", offsetof(ShadowDraw, matrix))};
    program.ReflectStorageStruct("ShadowDraw").Validate(draw, sizeof(ShadowDraw));
    const std::array sampling{
        gfx::MakeShaderField<decltype(ShadowSampleBindings::atlas)>("atlas", offsetof(ShadowSampleBindings, atlas)),
        gfx::MakeShaderField<decltype(ShadowSampleBindings::parameters)>("parameters", offsetof(ShadowSampleBindings, parameters)),
    };
    program.ReflectStorageStruct("ShadowSampleBindings").Validate(sampling, sizeof(ShadowSampleBindings));
}
DirectionalShadowRenderer::DirectionalShadowRenderer(const asset::ResourceLoadContext& context) : m_Context(context) {
    if (context.device.device_type != gfx::Device::Type::Mock)
        ValidateShaderLayouts(*context.shader_compiler.LoadProgram({.modules = {{.name = "shadow_depth", .path = "engine://shaders/render/shadow_depth.slang"}}}, context.device.device_type == gfx::Device::Type::DX12 ? gfx::ShaderTarget::DXIL : context.device.device_type == gfx::Device::Type::Metal ? gfx::ShaderTarget::Metal
                                                                                                                                                                                                                                                     : gfx::ShaderTarget::SPIRV));
    std::pmr::vector<std::shared_ptr<gfx::Shader>> shaders;
    shaders.emplace_back(gfx::Shader::Create(context.device, context.shader_compiler, {.type = gfx::ShaderType::Vertex, .entry = "VSMain", .program = {.modules = {{.name = "shadow_depth", .path = "engine://shaders/render/shadow_depth.slang"}}}}));
    m_Pipeline = gfx::RenderPipeline::Create(context.device, context.bindings, {.name = "DirectionalShadow", .vertex_input_layout = shaders.front()->GetVertexLayout(), .rasterization_state = {.cull_mode = gfx::CullMode::None}, .depth_stencil_state = {.depth_test_enable = true, .depth_write_enable = true, .depth_compare_op = gfx::CompareOp::Less}, .render_format = gfx::Format::UNKNOWN, .depth_stencil_format = gfx::Format::D32_FLOAT}, shaders);
}
auto DirectionalShadowRenderer::Build(rg::RenderGraph& graph, const DirectionalShadowRequest& request) -> DirectionalShadowResult {
    const auto& cascades = request.cascades;
    if (cascades.count < 1 || cascades.count > 4 || cascades.resolution < 4 || cascades.resolution > 8192 || cascades.resolution * cascades.count > 16384) throw std::invalid_argument("Invalid shadow cascades");
    m_Skinning.BeginFrame();
    // Horizontal atlas uses the existing Texture2D bindless ABI on every backend.
    const auto             atlas = graph.Create(gfx::TextureDesc{.name = "DirectionalShadowAtlas", .width = cascades.resolution * cascades.count, .height = cascades.resolution, .format = gfx::Format::D32_FLOAT, .clear_value = gfx::ClearDepthStencil{.depth = 1}, .usages = gfx::TextureUsageFlags::DepthStencil | gfx::TextureUsageFlags::SRV | gfx::TextureUsageFlags::CopySrc});
    const ShadowParameters parameters{.matrices = cascades.matrices, .far_splits = cascades.far_splits, .count = cascades.count, .resolution = cascades.resolution};
    const auto             parameter_buffer = graph.Import(gfx::GPUBuffer::Create(m_Context.device, {.name = "ShadowParameters", .size = utils::align(sizeof(parameters), gfx::GPUBuffer::GetStorageViewRequirements(m_Context.device).size_alignment), .usages = gfx::GPUBufferUsageFlags::MapWrite | gfx::GPUBufferUsageFlags::StorageRead}, std::as_bytes(std::span(&parameters, 1))));
    struct Record {
        rg::GPUBufferHandle  vertices, indices;
        gfx::Format          format;
        asset::Mesh::SubMesh submesh;
        math::mat4f          model;
    };
    std::pmr::vector<Record> records;
    for (const auto& item : request.draw_items) {
        if (!item.mesh || item.mesh->Empty()) continue;
        item.mesh->Load(m_Context);
        if (item.deformed_vertices) {
            if (item.deformed_vertices->Size() != item.mesh->vertices->Size()) throw std::invalid_argument("Deformed vertex count mismatch");
            item.deformed_vertices->Load(m_Context);
        }
        const auto& streams  = m_Skinning.Build(graph, m_Context, item.mesh->vertices, item.deformed_vertices ? nullptr : item.skin_pose);
        auto        vertices = streams[asset::VertexAttribute::Position];
        if (!graph.IsValid(vertices)) {
            auto attribute = item.mesh->vertices->GetAttributeData(asset::VertexAttribute::Position);
            if (item.deformed_vertices)
                if (auto deformed = item.deformed_vertices->GetAttributeData(asset::VertexAttribute::Position)) attribute = deformed;
            if (!attribute || !attribute->get().gpu_buffer) throw std::invalid_argument("Shadow caster requires positions");
            vertices = graph.Import(attribute->get().gpu_buffer);
        }
        for (const auto& submesh : item.SubMeshes()) records.push_back({.vertices = vertices, .indices = graph.Import(item.mesh->indices->GetGPUData()), .format = item.mesh->indices->Type() == asset::IndexType::UINT16 ? gfx::Format::R16_UINT : gfx::Format::R32_UINT, .submesh = submesh, .model = item.transform});
    }
    const auto            count  = std::max<std::size_t>(1, records.size() * cascades.count);
    const auto            buffer = graph.Create(gfx::GPUBufferDesc{.name = "ShadowDraws", .size = utils::align(sizeof(ShadowDraw) * count, gfx::GPUBuffer::GetStorageViewRequirements(m_Context.device).size_alignment), .usages = gfx::GPUBufferUsageFlags::MapWrite | gfx::GPUBufferUsageFlags::StorageRead});
    rg::RenderPassBuilder builder(graph);
    builder.SetName("DirectionalShadowAtlas");
    builder.SetDepthStencil(atlas, true);
    const auto args = builder.Read(buffer, {.element_size = sizeof(ShadowDraw), .element_count = count}, gfx::PipelineStage::VertexShader);
    for (const auto& record : records) {
        builder.ReadAsVertices(record.vertices);
        builder.ReadAsIndices(record.indices);
    }
    builder.SetExecutor([=, pipeline = m_Pipeline, records = std::move(records)](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
        {
            auto mapped = pass.Resolve(args).GetMappedSpan<ShadowDraw>();
            for (unsigned c = 0; c < cascades.count; ++c)
                for (std::size_t i = 0; i < records.size(); ++i) mapped[c * records.size() + i] = {.matrix = cascades.matrices[c] * records[i].model};
        }
        auto& cmd = pass.GetCmd();
        cmd.SetPipeline(*pipeline);
        for (unsigned c = 0; c < cascades.count; ++c) {
            cmd.SetViewPort({.x = float(c * cascades.resolution), .width = float(cascades.resolution), .height = float(cascades.resolution)});
            cmd.SetScissorRect({.x = c * cascades.resolution, .width = cascades.resolution, .height = cascades.resolution});
            for (std::size_t i = 0; i < records.size(); ++i) {
                const auto& record = records[i];
                cmd.PushBindlessMetaInfo({.handle = pass.Resolve(args).GetBindlessHandle(), .record_index = static_cast<std::uint32_t>(c * records.size() + i), .record_stride = sizeof(ShadowDraw)});
                cmd.SetVertexBuffers(0, {{pass.Resolve(record.vertices)}}, {{0}});
                cmd.SetIndexBuffer(pass.Resolve(record.indices), 0, record.format);
                cmd.DrawIndexed(record.submesh.index_count, 1, record.submesh.index_offset, record.submesh.vertex_offset);
            }
        }
    });
    builder.Finish();
    return {.atlas = atlas, .parameters = parameter_buffer};
}
}  // namespace hitagi::render::shadow
