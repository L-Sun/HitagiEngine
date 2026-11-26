module;
#include <cstddef>
export module gui:gpu_renderer;
import std;
import core;
import gfx;
import math;
import utils;
import :primitive;
import :glyph_atlas;

export namespace hitagi::gui {

void ValidateUiShaderLayouts(const gfx::ShaderProgram& program);

class UiRenderer {
public:
    UiRenderer(gfx::Device& device, gfx::BindlessUtils& bindings, const gfx::ShaderCompiler& compiler);
    // Captures CPU draw records and immutable texture snapshots at construction.
    // Positions and extents are already display pixels; dpi_scale is host metadata.
    void UiPass(rg::RenderGraph& render_graph, rg::TextureHandle target, const UiDrawData& draw_data,
                const GlyphAtlas* atlas = nullptr, bool clear_target = false);

private:
    struct TextureCache {
        std::shared_ptr<const UiTextureData> source;
        std::shared_ptr<gfx::Texture>        texture;
    };
    gfx::Device&                                                               m_Device;
    gfx::BindlessUtils&                                                        m_Bindings;
    std::shared_ptr<gfx::Shader>                                               m_Vs, m_Ps;
    std::shared_ptr<gfx::Sampler>                                              m_Linear, m_Nearest;
    std::shared_ptr<gfx::Texture>                                              m_White, m_Atlas;
    std::uint64_t                                                              m_AtlasVersion = 0;
    std::pmr::unordered_map<gfx::Format, std::shared_ptr<gfx::RenderPipeline>> m_Pipelines;
    std::pmr::unordered_map<std::uint64_t, TextureCache>                       m_Textures;
};

}  // namespace hitagi::gui

namespace hitagi::gui {

struct GpuUiPrimitive {
    UiPrimitive         primitive;
    gfx::BindlessHandle texture;
    gfx::BindlessHandle sampler;
    math::vec4f         texture_size;
};
struct UiFrameConstant {
    math::vec4f display;
};
struct UiBindlessInfo {
    gfx::BindlessHandle frame_constant;
    gfx::BindlessHandle primitives;
};
static_assert(sizeof(GpuUiPrimitive) == 240);

void ValidateUiShaderLayouts(const gfx::ShaderProgram& program) {
    const std::array primitive_fields{
        gfx::MakeShaderField<decltype(UiPrimitive::bounds)>("bounds", offsetof(UiPrimitive, bounds)),
        gfx::MakeShaderField<decltype(UiPrimitive::clip_rect)>("clip_rect", offsetof(UiPrimitive, clip_rect)),
        gfx::MakeShaderField<decltype(UiPrimitive::clip_radius)>("clip_radius", offsetof(UiPrimitive, clip_radius)),
        gfx::MakeShaderField<decltype(UiPrimitive::corner_radius)>("corner_radius", offsetof(UiPrimitive, corner_radius)),
        gfx::MakeShaderField<decltype(UiPrimitive::fill_color)>("fill_color", offsetof(UiPrimitive, fill_color)),
        gfx::MakeShaderField<decltype(UiPrimitive::fill_color_end)>("fill_color_end", offsetof(UiPrimitive, fill_color_end)),
        gfx::MakeShaderField<decltype(UiPrimitive::border_color)>("border_color", offsetof(UiPrimitive, border_color)),
        gfx::MakeShaderField<decltype(UiPrimitive::shadow_color)>("shadow_color", offsetof(UiPrimitive, shadow_color)),
        gfx::MakeShaderField<decltype(UiPrimitive::uv_rect)>("uv_rect", offsetof(UiPrimitive, uv_rect)),
        gfx::MakeShaderField<decltype(UiPrimitive::style_params)>("style_params", offsetof(UiPrimitive, style_params)),
        gfx::MakeShaderField<decltype(UiPrimitive::extra_params)>("extra_params", offsetof(UiPrimitive, extra_params)),
        gfx::MakeShaderField<decltype(UiPrimitive::kind)>("kind", offsetof(UiPrimitive, kind)),
        gfx::MakeShaderField<decltype(UiPrimitive::texture_index)>("texture_index", offsetof(UiPrimitive, texture_index)),
        gfx::MakeShaderField<decltype(UiPrimitive::sampler_nearest)>("sampler_nearest", offsetof(UiPrimitive, sampler_nearest)),
        gfx::MakeShaderField<decltype(UiPrimitive::_pad)>("_pad", offsetof(UiPrimitive, _pad)),
    };
    program.ReflectStorageStruct("UiPrimitive").Validate(primitive_fields, sizeof(UiPrimitive));
    const std::array gpu_fields{
        gfx::ShaderField{.name = "primitive", .slang_type = "UiPrimitive", .offset = offsetof(GpuUiPrimitive, primitive), .size = sizeof(UiPrimitive)},
        gfx::MakeShaderField<decltype(GpuUiPrimitive::texture)>("texture", offsetof(GpuUiPrimitive, texture)),
        gfx::MakeShaderField<decltype(GpuUiPrimitive::sampler)>("sampler", offsetof(GpuUiPrimitive, sampler)),
        gfx::MakeShaderField<decltype(GpuUiPrimitive::texture_size)>("texture_size", offsetof(GpuUiPrimitive, texture_size)),
    };
    program.ReflectStorageStruct("GpuUiPrimitive").Validate(gpu_fields, sizeof(GpuUiPrimitive));
    const std::array frame_fields{gfx::MakeShaderField<decltype(UiFrameConstant::display)>("display", offsetof(UiFrameConstant, display))};
    program.ReflectStorageStruct("UiFrameConstant").Validate(frame_fields, sizeof(UiFrameConstant));
    const std::array binding_fields{
        gfx::MakeShaderField<decltype(UiBindlessInfo::frame_constant)>("frame_constant", offsetof(UiBindlessInfo, frame_constant)),
        gfx::MakeShaderField<decltype(UiBindlessInfo::primitives)>("primitives", offsetof(UiBindlessInfo, primitives)),
    };
    program.ReflectStorageStruct("UiBindlessInfo").Validate(binding_fields, sizeof(UiBindlessInfo));
}

UiRenderer::UiRenderer(gfx::Device& device, gfx::BindlessUtils& bindings, const gfx::ShaderCompiler& compiler)
    : m_Device(device), m_Bindings(bindings) {
    if (device.device_type != gfx::Device::Type::Mock) {
        const auto target = device.device_type == gfx::Device::Type::DX12    ? gfx::ShaderTarget::DXIL
                            : device.device_type == gfx::Device::Type::Metal ? gfx::ShaderTarget::Metal
                                                                             : gfx::ShaderTarget::SPIRV;
        ValidateUiShaderLayouts(*compiler.LoadProgram({.modules = {{.name = "ui"}}}, target));
    }
    m_Vs      = gfx::Shader::Create(device, compiler, {.name = "ui-vs", .type = gfx::ShaderType::Vertex, .entry = "VSMain", .program = {.modules = {{.name = "ui"}}}});
    m_Ps      = gfx::Shader::Create(device, compiler, {.name = "ui-ps", .type = gfx::ShaderType::Pixel, .entry = "PSMain", .program = {.modules = {{.name = "ui"}}}});
    m_Linear  = gfx::Sampler::Create(device, bindings, {.name = "ui-linear", .mag_filter = gfx::FilterMode::Linear, .min_filter = gfx::FilterMode::Linear, .mipmap_filter = gfx::FilterMode::Linear, .max_lod = 0, .compare_op = gfx::CompareOp::Always});
    m_Nearest = gfx::Sampler::Create(device, bindings, {.name = "ui-nearest", .max_lod = 0, .compare_op = gfx::CompareOp::Always});
}

void UiRenderer::UiPass(rg::RenderGraph& graph, rg::TextureHandle target, const UiDrawData& data, const GlyphAtlas* atlas, bool clear_target) {
    if (&graph.GetDevice() != &m_Device || &graph.GetBindings() != &m_Bindings)
        throw std::invalid_argument("UiRenderer and graph must use the same device and bindings");
    if (!graph.IsValid(target)) throw std::invalid_argument("UI requires a valid target");
    if (data.Empty()) {
        if (clear_target) {
            rg::RenderPassBuilder clear(graph);
            clear.SetName("UiClear");
            clear.SetRenderTarget(target, true);
            clear.SetExecutor([](const rg::RenderGraph&, const rg::RenderPassNode&) {});
            clear.Finish();
        }
        return;
    }
    if (!std::isfinite(data.display_pos.x) || !std::isfinite(data.display_pos.y) ||
        !std::isfinite(data.display_size.x) || !std::isfinite(data.display_size.y) ||
        data.display_size.x <= 0 || data.display_size.y <= 0 ||
        data.primitives.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::invalid_argument("UI requires finite positive display dimensions and a 32-bit instance count");

    const auto target_desc     = graph.GetResourceDesc(target);
    auto&      cached_pipeline = m_Pipelines[target_desc.format];
    if (!cached_pipeline) cached_pipeline = gfx::RenderPipeline::Create(m_Device, m_Bindings, {
                                                                                                  .name                = "UiInstances",
                                                                                                  .assembly_state      = {.primitive = gfx::PrimitiveTopology::TriangleList},
                                                                                                  .rasterization_state = {.cull_mode = gfx::CullMode::None},
                                                                                                  .blend_state         = {
                                                                                                      .blend_enable           = true,
                                                                                                      .src_color_blend_factor = gfx::BlendFactor::SrcAlpha,
                                                                                                      .dst_color_blend_factor = gfx::BlendFactor::InvSrcAlpha,
                                                                                                      .color_blend_op         = gfx::BlendOp::Add,
                                                                                                      .src_alpha_blend_factor = gfx::BlendFactor::One,
                                                                                                      .dst_alpha_blend_factor = gfx::BlendFactor::InvSrcAlpha,
                                                                                                      .alpha_blend_op         = gfx::BlendOp::Add,
                                                                                                  },
                                                                                                  .render_format = target_desc.format,
                                                                                              },
                                                                        {m_Vs, m_Ps});
    auto upload = [&](std::string_view name, unsigned width, unsigned height, gfx::Format format, std::span<const std::byte> pixels) {
        return gfx::Texture::Create(m_Device, graph.GetQueues(), m_Bindings, {
                                                                                 .name   = std::pmr::string(name),
                                                                                 .width  = width,
                                                                                 .height = height,
                                                                                 .format = format,
                                                                                 .usages = gfx::TextureUsageFlags::SRV | gfx::TextureUsageFlags::CopyDst,
                                                                             },
                                    pixels);
    };
    if (!m_White) {
        std::array<std::byte, 16> white;
        white.fill(std::byte{255});
        m_White = upload("ui-white", 2, 2, gfx::Format::R8G8B8A8_UNORM, white);
    }

    std::pmr::unordered_map<std::uint64_t, rg::TextureHandle> resources;
    std::pmr::unordered_map<std::uint64_t, bool>              resource_linear;
    for (const auto& source : data.textures) {
        if (!source || !source->width || !source->height || source->width > 16384 || source->height > 16384 ||
            source->pixels.GetDataSize() != std::size_t(source->width) * source->height * 4)
            throw std::invalid_argument("UI image must contain tightly packed RGBA8 pixels");
        if (resources.contains(source->id)) throw std::invalid_argument("Duplicate UI texture id");
        auto& cache = m_Textures[source->id];
        if (cache.source != source) {
            auto texture = upload("ui-image", source->width, source->height, gfx::Format::R8G8B8A8_UNORM, source->pixels.Span<std::byte>());
            cache        = {.source = source, .texture = std::move(texture)};
        }
        resources.emplace(source->id, graph.Import(cache.texture));
        resource_linear.emplace(source->id, source->linear);
    }
    std::erase_if(m_Textures, [&](const auto& entry) { return !resources.contains(entry.first); });

    const auto white  = graph.Import(m_White);
    auto       glyphs = white;
    if (atlas) {
        if (!m_Atlas || m_AtlasVersion != atlas->Version()) {
            m_Atlas        = upload("ui-glyph-atlas", atlas->Width(), atlas->Height(), gfx::Format::R8_UNORM, atlas->Pixels());
            m_AtlasVersion = atlas->Version();
        }
        glyphs = graph.Import(m_Atlas);
    }

    std::pmr::vector<rg::TextureHandle> textures{white, glyphs};
    std::pmr::vector<bool>              linear{true, true};
    for (const auto& slot : data.texture_slots) {
        if (slot.type == UiTextureSlot::Type::RenderGraph) {
            if (!graph.IsValid(slot.rg_texture)) throw std::invalid_argument("Invalid UI RenderGraph texture");
            const auto desc = graph.GetResourceDesc(slot.rg_texture);
            if (desc.depth != 1 || desc.array_size != 1) throw std::invalid_argument("UI requires 1D/2D texture slots");
            textures.push_back(slot.rg_texture);
            linear.push_back(slot.linear);
        } else {
            if (!resources.contains(slot.resource_id)) throw std::invalid_argument("Missing UI texture resource");
            textures.push_back(resources.at(slot.resource_id));
            linear.push_back(slot.linear && resource_linear.at(slot.resource_id));
        }
    }
    for (const auto& primitive : data.primitives) {
        if (primitive.texture_index >= textures.size()) throw std::invalid_argument("UI texture index is outside texture slots");
        if (primitive.kind == static_cast<std::uint32_t>(UiPrimitiveKind::Glyph) && (!atlas || primitive.texture_index != 1))
            throw std::invalid_argument("Glyph primitives require the atlas in texture slot 1");
        if (primitive.kind > static_cast<std::uint32_t>(UiPrimitiveKind::RadialFill))
            throw std::invalid_argument("Unknown UI primitive kind");
    }

    auto buffer = [&](std::string_view name, std::size_t size) {
        return graph.Create(gfx::GPUBufferDesc{
            .name   = std::pmr::string(name),
            .size   = utils::align(size, gfx::GPUBuffer::GetStorageViewRequirements(m_Device).size_alignment),
            .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
        });
    };
    const auto records        = buffer("ui-instances", sizeof(GpuUiPrimitive) * data.primitives.size());
    const auto constants      = buffer("ui-frame", sizeof(UiFrameConstant));
    const auto bindings       = buffer("ui-bindings", sizeof(UiBindlessInfo));
    const auto linear_sampler = graph.Import(m_Linear), nearest_sampler = graph.Import(m_Nearest);

    rg::RenderPassBuilder builder(graph);
    builder.SetName("UiPass");
    builder.SetRenderTarget(target, clear_target);
    builder.AddSampler(linear_sampler);
    builder.AddSampler(nearest_sampler);
    const auto                              record_access   = builder.Read(records, {.element_size = sizeof(GpuUiPrimitive), .element_count = data.primitives.size()}, gfx::PipelineStage::All);
    const auto                              constant_access = builder.Read(constants, {.element_size = sizeof(UiFrameConstant), .element_count = 1}, gfx::PipelineStage::All);
    const auto                              binding_access  = builder.Read(bindings, {.element_size = sizeof(UiBindlessInfo), .element_count = 1}, gfx::PipelineStage::All);
    std::pmr::vector<rg::TextureEdgeHandle> accesses;
    std::pmr::vector<math::vec4f>           sizes;
    for (const auto texture : textures) {
        accesses.push_back(builder.Read(texture, {}, gfx::PipelineStage::PixelShader));
        const auto desc = graph.GetResourceDesc(texture);
        sizes.push_back({float(desc.width), float(desc.height), 0, 0});
    }
    // All published textures are dependencies, including resources with no slot.
    for (const auto& [id, texture] : resources) builder.Read(texture, {}, gfx::PipelineStage::PixelShader);
    const UiFrameConstant frame{.display = {data.display_pos.x, data.display_pos.y, data.display_size.x, data.display_size.y}};
    builder.SetExecutor([=, primitives = data.primitives, pipeline = cached_pipeline](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
        {
            auto mapped = pass.Resolve(record_access).GetMappedSpan<GpuUiPrimitive>();
            for (std::size_t i = 0; i < primitives.size(); ++i) {
                const auto index   = primitives[i].texture_index;
                const bool nearest = primitives[i].sampler_nearest != 0 || !linear[index];
                mapped[i]          = {
                    .primitive    = primitives[i],
                    .texture      = pass.Resolve(accesses[index]).GetBindlessHandle(),
                    .sampler      = pass.Resolve(nearest ? nearest_sampler : linear_sampler).GetBindlessHandle(),
                    .texture_size = sizes[index],
                };
                mapped[i].primitive.sampler_nearest = nearest ? 1 : 0;
            }
        }
        pass.Resolve(constant_access).GetMappedSpan<UiFrameConstant>().front() = frame;
        pass.Resolve(binding_access).GetMappedSpan<UiBindlessInfo>().front()   = {
            .frame_constant = pass.Resolve(constant_access).GetBindlessHandle(),
            .primitives     = pass.Resolve(record_access).GetBindlessHandle(),
        };
        auto& cmd = pass.GetCmd();
        cmd.SetPipeline(*pipeline);
        cmd.SetViewPort({.width = float(target_desc.width), .height = float(target_desc.height)});
        cmd.SetScissorRect({.width = target_desc.width, .height = target_desc.height});
        cmd.PushBindlessMetaInfo({.handle = pass.Resolve(binding_access).GetBindlessHandle(), .record_stride = sizeof(UiBindlessInfo)});
        cmd.Draw(6, static_cast<std::uint32_t>(primitives.size()), 0, 0);
    });
    builder.Finish();
}

}  // namespace hitagi::gui
