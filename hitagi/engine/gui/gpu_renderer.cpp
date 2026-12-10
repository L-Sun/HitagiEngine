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
    std::uint64_t                                                              m_AtlasVersion     = 0;
    bool                                                                       m_AtlasInitialized = false;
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
    std::uint32_t       primitive_offset = 0;
    std::uint32_t       _pad             = 0;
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
        gfx::MakeShaderField<decltype(UiBindlessInfo::primitive_offset)>("primitive_offset", offsetof(UiBindlessInfo, primitive_offset)),
        gfx::MakeShaderField<decltype(UiBindlessInfo::_pad)>("_pad", offsetof(UiBindlessInfo, _pad)),
    };
    program.ReflectStorageStruct("UiBindlessInfo").Validate(binding_fields, sizeof(UiBindlessInfo));
}

UiRenderer::UiRenderer(gfx::Device& device, gfx::BindlessUtils& bindings, const gfx::ShaderCompiler& compiler)
    : m_Device(device), m_Bindings(bindings) {
    if (device.device_type != gfx::Device::Type::Mock && compiler.HasLiveCompiler()) {
        const auto target = device.device_type == gfx::Device::Type::DX12    ? gfx::ShaderTarget::DXIL
                            : device.device_type == gfx::Device::Type::Metal ? gfx::ShaderTarget::Metal
                                                                             : gfx::ShaderTarget::SPIRV;
        ValidateUiShaderLayouts(*compiler.LoadProgram({.modules = {{.name = "ui", .path = "engine://shaders/gui/ui.slang"}}}, target));
    }
    m_Vs      = gfx::Shader::Create(device, compiler, {.name = "ui-vs", .type = gfx::ShaderType::Vertex, .entry = "VSMain", .program = {.modules = {{.name = "ui", .path = "engine://shaders/gui/ui.slang"}}}});
    m_Ps      = gfx::Shader::Create(device, compiler, {.name = "ui-ps", .type = gfx::ShaderType::Pixel, .entry = "PSMain", .program = {.modules = {{.name = "ui", .path = "engine://shaders/gui/ui.slang"}}}});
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
        auto&      cache          = m_Textures[source->id];
        const bool can_graph_copy = m_Device.device_type == gfx::Device::Type::Vulkan || ((source->width * 4) % 256 == 0);
        if (can_graph_copy) {
            const bool need_recreate = !cache.texture ||
                                       cache.texture->GetDesc().width != source->width ||
                                       cache.texture->GetDesc().height != source->height;
            if (need_recreate) {
                cache.texture = gfx::Texture::Create(m_Device, graph.GetQueues(), m_Bindings, {
                                                                                                  .name   = "ui-image",
                                                                                                  .width  = source->width,
                                                                                                  .height = source->height,
                                                                                                  .format = gfx::Format::R8G8B8A8_UNORM,
                                                                                                  .usages = gfx::TextureUsageFlags::SRV | gfx::TextureUsageFlags::CopyDst,
                                                                                              });
                cache.source.reset();
            }
            auto handle = graph.Import(cache.texture);
            if (cache.source != source) {
                const auto upload_bytes = source->pixels.GetDataSize();
                const auto staging      = graph.Create(gfx::GPUBufferDesc{
                    .name   = "ui-image-staging",
                    .size   = std::max<std::size_t>(4, upload_bytes),
                    .usages = gfx::GPUBufferUsageFlags::CopySrc | gfx::GPUBufferUsageFlags::MapWrite,
                });
                const auto dst = graph.MoveFrom(handle, "ui-image-updated");
                rg::CopyPassBuilder copy(graph);
                copy.SetName("UiImageUpload");
                copy.BufferToTexture(staging, dst);
                const auto w = source->width;
                const auto h = source->height;
                copy.SetExecutor([staging, dst, w, h, src_tex = source](const rg::RenderGraph&, const rg::CopyPassNode& pass) {
                    auto& src = pass.Resolve(staging);
                    if (auto* ptr = src.Map()) {
                        std::memcpy(ptr, src_tex->pixels.GetData(), src_tex->pixels.GetDataSize());
                        src.UnMap();
                    }
                    pass.GetCmd().CopyBufferToTexture(src, 0, pass.Resolve(dst), {0, 0, 0}, {w, h, 1}, {});
                });
                copy.Finish();
                handle       = dst;
                cache.source = source;
            }
            resources.emplace(source->id, handle);
        } else {
            if (cache.source != source) {
                auto texture = upload("ui-image", source->width, source->height, gfx::Format::R8G8B8A8_UNORM, source->pixels.Span<std::byte>());
                cache        = {.source = source, .texture = std::move(texture)};
            }
            resources.emplace(source->id, graph.Import(cache.texture));
        }
        resource_linear.emplace(source->id, source->linear);
    }
    std::erase_if(m_Textures, [&](const auto& entry) { return !resources.contains(entry.first); });

    const auto white  = graph.Import(m_White);
    auto       glyphs = white;
    if (atlas) {
        const bool need_recreate = !m_Atlas ||
                                   m_Atlas->GetDesc().width != atlas->Width() ||
                                   m_Atlas->GetDesc().height != atlas->Height();
        const bool can_graph_copy =
            m_Device.device_type == gfx::Device::Type::Vulkan || (atlas->Width() % 256 == 0);
        if (can_graph_copy) {
            if (need_recreate) {
                m_Atlas = gfx::Texture::Create(m_Device, graph.GetQueues(), m_Bindings, {
                                                                                             .name   = "ui-glyph-atlas",
                                                                                             .width  = atlas->Width(),
                                                                                             .height = atlas->Height(),
                                                                                             .format = gfx::Format::R8_UNORM,
                                                                                             .usages = gfx::TextureUsageFlags::SRV | gfx::TextureUsageFlags::CopyDst,
                                                                                         });
                m_AtlasInitialized = false;
                m_AtlasVersion     = 0;
            }
            glyphs = graph.Import(m_Atlas);
            if (m_AtlasVersion != atlas->Version()) {
                const auto rows         = m_AtlasInitialized ? atlas->UsedHeight() : atlas->Height();
                const auto upload_bytes = std::size_t(atlas->Width()) * rows;
                core::Buffer snapshot(atlas->Pixels().first(upload_bytes));
                const auto   staging = graph.Create(gfx::GPUBufferDesc{
                    .name   = "ui-glyph-atlas-staging",
                    .size   = std::max<std::size_t>(4, upload_bytes),
                    .usages = gfx::GPUBufferUsageFlags::CopySrc | gfx::GPUBufferUsageFlags::MapWrite,
                });
                const auto atlas_dst = graph.MoveFrom(glyphs, "ui-glyph-atlas-updated");
                rg::CopyPassBuilder copy(graph);
                copy.SetName("UiGlyphAtlasUpload");
                copy.BufferToTexture(staging, atlas_dst);
                const auto w = atlas->Width();
                copy.SetExecutor([staging, atlas_dst, w, rows, pixels = std::move(snapshot)](const rg::RenderGraph&, const rg::CopyPassNode& pass) {
                    auto& src = pass.Resolve(staging);
                    if (auto* ptr = src.Map()) {
                        std::memcpy(ptr, pixels.GetData(), pixels.GetDataSize());
                        src.UnMap();
                    }
                    pass.GetCmd().CopyBufferToTexture(src, 0, pass.Resolve(atlas_dst), {0, 0, 0}, {w, rows, 1}, {});
                });
                copy.Finish();
                glyphs             = atlas_dst;
                m_AtlasVersion     = atlas->Version();
                m_AtlasInitialized = true;
            }
        } else {
            if (need_recreate || m_AtlasVersion != atlas->Version()) {
                m_Atlas            = upload("ui-glyph-atlas", atlas->Width(), atlas->Height(), gfx::Format::R8_UNORM, atlas->Pixels());
                m_AtlasVersion     = atlas->Version();
                m_AtlasInitialized = true;
            }
            glyphs = graph.Import(m_Atlas);
        }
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
    struct UiDrawBatch {
        std::uint32_t start = 0;
        std::uint32_t count = 0;
    };
    std::vector<UiDrawBatch> batches;
    batches.reserve(16);
    for (std::size_t i = 0; i < data.primitives.size(); ++i) {
        const auto idx     = data.primitives[i].texture_index;
        const bool nearest = data.primitives[i].sampler_nearest != 0 || !linear[idx];
        const bool same_as_prev =
            !batches.empty() &&
            data.primitives[i - 1].texture_index == idx &&
            ((data.primitives[i - 1].sampler_nearest != 0 || !linear[data.primitives[i - 1].texture_index]) == nearest);
        if (same_as_prev) {
            ++batches.back().count;
        } else {
            batches.push_back({.start = static_cast<std::uint32_t>(i), .count = 1u});
        }
    }

    const auto storage_align  = gfx::GPUBuffer::GetStorageViewRequirements(m_Device).size_alignment;
    const auto records_bytes  = utils::align(sizeof(GpuUiPrimitive) * data.primitives.size(), std::max<std::size_t>(16384, storage_align));
    const auto records        = buffer("ui-instances", records_bytes);
    const auto constants      = buffer("ui-frame", sizeof(UiFrameConstant));
    const auto bindings       = buffer("ui-bindings", sizeof(UiBindlessInfo) * batches.size());
    const auto linear_sampler = graph.Import(m_Linear), nearest_sampler = graph.Import(m_Nearest);

    rg::RenderPassBuilder builder(graph);
    builder.SetName("UiPass");
    builder.SetRenderTarget(target, clear_target);
    builder.AddSampler(linear_sampler);
    builder.AddSampler(nearest_sampler);
    const auto                              record_access   = builder.Read(records, {.element_size = sizeof(GpuUiPrimitive), .element_count = data.primitives.size()}, gfx::PipelineStage::All);
    const auto                              constant_access = builder.Read(constants, {.element_size = sizeof(UiFrameConstant), .element_count = 1}, gfx::PipelineStage::All);
    const auto                              binding_access  = builder.Read(bindings, {.element_size = sizeof(UiBindlessInfo), .element_count = batches.size()}, gfx::PipelineStage::All);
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
    builder.SetExecutor([=, primitives = data.primitives, batches = std::move(batches), pipeline = cached_pipeline](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
        {
            const auto linear_handle  = pass.Resolve(linear_sampler).GetBindlessHandle();
            const auto nearest_handle = pass.Resolve(nearest_sampler).GetBindlessHandle();
            std::vector<gfx::BindlessHandle> tex_handles;
            tex_handles.reserve(accesses.size());
            for (const auto access : accesses) {
                tex_handles.push_back(pass.Resolve(access).GetBindlessHandle());
            }
            std::vector<GpuUiPrimitive> staged(primitives.size());
            for (std::size_t i = 0; i < primitives.size(); ++i) {
                const auto index   = primitives[i].texture_index;
                const bool nearest = primitives[i].sampler_nearest != 0 || !linear[index];
                staged[i]          = {
                    .primitive    = primitives[i],
                    .texture      = tex_handles[index],
                    .sampler      = nearest ? nearest_handle : linear_handle,
                    .texture_size = sizes[index],
                };
                staged[i].primitive.sampler_nearest = nearest ? 1 : 0;
            }
            auto mapped = pass.Resolve(record_access).GetMappedSpan<GpuUiPrimitive>();
            std::memcpy(mapped.data(), staged.data(), staged.size() * sizeof(GpuUiPrimitive));
        }
        pass.Resolve(constant_access).GetMappedSpan<UiFrameConstant>().front() = frame;
        const auto frame_handle    = pass.Resolve(constant_access).GetBindlessHandle();
        const auto records_handle  = pass.Resolve(record_access).GetBindlessHandle();
        const auto bindings_handle = pass.Resolve(binding_access).GetBindlessHandle();
        auto       binding_span    = pass.Resolve(binding_access).GetMappedSpan<UiBindlessInfo>();
        auto&      cmd             = pass.GetCmd();
        cmd.SetPipeline(*pipeline);
        cmd.SetViewPort({.width = float(target_desc.width), .height = float(target_desc.height)});
        cmd.SetScissorRect({.width = target_desc.width, .height = target_desc.height});
        for (std::size_t b = 0; b < batches.size(); ++b) {
            binding_span[b] = {
                .frame_constant   = frame_handle,
                .primitives       = records_handle,
                .primitive_offset = batches[b].start,
                ._pad             = 0,
            };
            cmd.PushBindlessMetaInfo({
                .handle        = bindings_handle,
                .record_index  = static_cast<std::uint32_t>(b),
                .record_stride = sizeof(UiBindlessInfo),
            });
            cmd.Draw(6, batches[b].count, 0, 0);
        }
    });
    builder.Finish();
}

}  // namespace hitagi::gui
