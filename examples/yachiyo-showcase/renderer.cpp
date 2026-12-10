module;
#include <cstddef>

export module yachiyo_showcase:renderer;

import std;
import core;
import math;
import utils;
import gfx;
import asset;
import render;
import :asset_loader;
import :cloth_sim;

export namespace hitagi::examples::yachiyo {

struct NprRenderOptions {
    bool  enable_sdf             = true;
    bool  enable_matcap          = true;
    bool  enable_rim             = true;
    bool  enable_outline         = true;
    bool  enable_fake_shadow     = true;
    bool  enable_eyebrow_overlay = true;
    bool  supersampling          = true;
    float outline_scale          = 1.0f;
    float eyebrow_alpha          = 0.55f;
    float ambient_boost          = 0.0f;
    math::vec3f bg_top_color     = {0.075f, 0.070f, 0.145f};
    math::vec3f bg_bottom_color  = {0.032f, 0.034f, 0.068f};
};

struct NprRenderRequest {
    render::RenderView              view;
    math::vec3f                     light_dir_world = {0.25f, 0.45f, 0.85f};
    math::vec3f                     light_color     = {0.996f, 1.0f, 0.914f};
    float                           light_intensity = 1.0f;
    math::vec3f                     head_right      = {-1.0f, 0.0f, 0.0f};
    math::vec3f                     head_forward    = {0.0f, 0.0f, 1.0f};
    const YachiyoRigAsset*          rig             = nullptr;
    YachiyoClothSim*                cloth_sim       = nullptr;
    NprRenderOptions                options{};
    rg::TextureHandle               target;
};

class YachiyoNprRenderer final {
public:
    explicit YachiyoNprRenderer(const asset::ResourceLoadContext& load_context);
    ~YachiyoNprRenderer() = default;

    auto Build(rg::RenderGraph& graph, const NprRenderRequest& request) -> rg::TextureHandle;

private:
    void EnsurePipelines();
    auto BuildMainPass(rg::RenderGraph& graph, const NprRenderRequest& request,
                       rg::TextureHandle color, rg::TextureHandle depth) -> rg::TextureHandle;
    auto BuildResolvePass(rg::RenderGraph& graph, rg::TextureHandle src_color, rg::TextureHandle dst_color)
        -> rg::TextureHandle;

    gfx::Device&                        m_Device;
    asset::ResourceLoadContext          m_LoadContext;
    render::GpuSkinning                 m_Skinning;
    std::shared_ptr<gfx::Sampler>       m_Sampler;

    // Dedicated GurukunShader/NPR pipelines (D24_UNORM_S8_UINT depth-stencil)
    std::shared_ptr<gfx::RenderPipeline> m_BackdropPipeline;
    std::shared_ptr<gfx::RenderPipeline> m_OpaqueWriteStencil6;  // Face, skin, cloth -> stencil=6
    std::shared_ptr<gfx::RenderPipeline> m_HairWriteStencil7;    // Hair -> stencil=7
    std::shared_ptr<gfx::RenderPipeline> m_OutlinePipeline;      // Cull Front, ZTest LessEqual
    std::shared_ptr<gfx::RenderPipeline> m_EyePipeline;          // SrcAlpha/InvSrcAlpha, ZWrite Off
    std::shared_ptr<gfx::RenderPipeline> m_EyebrowForward;       // Opaque eyebrow/eyeline
    std::shared_ptr<gfx::RenderPipeline> m_EyebrowOverlay;       // ZTest Always, Stencil==7, SrcAlpha/InvSrcAlpha
    std::shared_ptr<gfx::RenderPipeline> m_FakeShadowPipeline;   // DstColor/Zero, ZWrite Off, Cull None, Stencil==6
    std::shared_ptr<gfx::RenderPipeline> m_ResolvePipeline;      // 2x SSAA box resolve
};

}  // namespace hitagi::examples::yachiyo

namespace hitagi::examples::yachiyo {

namespace yachiyo_render_detail {

// Exact mirrors of examples/yachiyo-showcase/assets/shaders/yachiyo_npr.slang
struct FrameConstant {
    math::mat4f view;
    math::mat4f projection;
    math::mat4f proj_view;
    math::vec4f camera_pos;
    math::vec4f light_dir_world;
    math::vec4f light_color;
    math::vec4f head_right;
    math::vec4f head_forward;
    math::vec4f viewport;
    math::vec4f bg_top_color;
    math::vec4f bg_bottom_color;
    std::uint32_t flags         = 0;
    float         eyebrow_alpha = 0.55f;
    float         outline_scale = 1.0f;
    float         ambient_boost = 0.0f;
};

struct InstanceConstant {
    math::mat4f model;
    math::mat4f normal_matrix;
};

struct MaterialConstant {
    math::vec4f base_color;
    math::vec4f shade_color;
    math::vec4f shadow_border_color;
    math::vec4f outline_color;
    math::vec4f matcap_color;
    math::vec4f rim_color;
    math::vec4f fake_shadow_color;
    math::vec4f fake_shadow_vec;

    float shadow_border;
    float shadow_blur;
    float shadow_strength;
    float shadow_border_range;

    float outline_width;
    float nearest_dist;
    float farthest_dist;
    float matcap_rotate;

    float matcap_blur;
    float rim_power;
    float rim_inside_mask;
    float rim_feather_off;

    std::uint32_t is_sdf;
    std::uint32_t use_matcap;
    std::uint32_t use_rim;
    std::uint32_t shader_kind;
};

struct DrawBindings {
    gfx::BindlessHandle frame_constant;
    gfx::BindlessHandle instance_constant;
    gfx::BindlessHandle material_constant;
    gfx::BindlessHandle main_tex;
    gfx::BindlessHandle shade_tex;
    gfx::BindlessHandle sdf_tex;
    gfx::BindlessHandle outline_mask_tex;
    gfx::BindlessHandle matcap_tex;
    gfx::BindlessHandle matcap_mask_tex;
    gfx::BindlessHandle sampler;
};

struct ResolveBindings {
    gfx::BindlessHandle color;
};

auto MakeMaterialConstant(const YachiyoMaterialData& m) -> MaterialConstant {
    return {
        .base_color          = m.base_color,
        .shade_color         = m.shade_color,
        .shadow_border_color = m.shadow_border_color,
        .outline_color       = m.outline_color,
        .matcap_color        = m.matcap_color,
        .rim_color           = m.rim_color,
        .fake_shadow_color   = m.fake_shadow_color,
        .fake_shadow_vec     = m.fake_shadow_vec,
        .shadow_border       = m.shadow_border,
        .shadow_blur         = m.shadow_blur,
        .shadow_strength     = m.shadow_strength,
        .shadow_border_range = m.shadow_border_range,
        .outline_width       = m.outline_width,
        .nearest_dist        = m.nearest_dist,
        .farthest_dist       = m.farthest_dist,
        .matcap_rotate       = m.matcap_rotate,
        .matcap_blur         = m.matcap_blur,
        .rim_power           = m.rim_power,
        .rim_inside_mask     = m.rim_inside_mask,
        .rim_feather_off     = m.rim_feather_off,
        .is_sdf              = m.is_sdf ? 1u : 0u,
        .use_matcap          = m.use_matcap ? 1u : 0u,
        .use_rim             = m.use_rim ? 1u : 0u,
        .shader_kind         = static_cast<std::uint32_t>(m.shader_kind),
    };
}

auto MakeStencilState(std::uint32_t ref, gfx::CompareOp comp, gfx::StencilOp pass_op) -> gfx::StencilOpState {
    return {
        .fail_op       = gfx::StencilOp::Keep,
        .pass_op       = pass_op,
        .depth_fail_op = gfx::StencilOp::Keep,
        .compare_op    = comp,
        .compare_mask  = 0xFFu,
        .write_mask    = 0xFFu,
        .reference     = ref,
    };
}

auto CreateShaderPair(const asset::ResourceLoadContext& ctx, std::string_view name,
                      std::string_view vs_entry, std::string_view ps_entry)
    -> std::pmr::vector<std::shared_ptr<gfx::Shader>> {
    std::pmr::vector<std::shared_ptr<gfx::Shader>> shaders;
    shaders.emplace_back(gfx::Shader::Create(ctx.device, ctx.shader_compiler, {
        .name    = std::pmr::string(std::format("{}.VS", name)),
        .type    = gfx::ShaderType::Vertex,
        .entry   = std::pmr::string(vs_entry),
        .program = {.modules = {{.name = "yachiyo_npr", .path = "game://shaders/yachiyo_npr.slang"}}},
    }));
    shaders.emplace_back(gfx::Shader::Create(ctx.device, ctx.shader_compiler, {
        .name    = std::pmr::string(std::format("{}.PS", name)),
        .type    = gfx::ShaderType::Pixel,
        .entry   = std::pmr::string(ps_entry),
        .program = {.modules = {{.name = "yachiyo_npr", .path = "game://shaders/yachiyo_npr.slang"}}},
    }));
    return shaders;
}

auto TexHandle(const std::shared_ptr<asset::Texture>& tex) -> gfx::BindlessHandle {
    if (!tex) return {};
    const auto view = tex->GetGPUView();
    return view ? view->GetBindlessHandle() : gfx::BindlessHandle{};
}

struct DrawCmd {
    std::shared_ptr<gfx::RenderPipeline>           pipeline;
    std::size_t                                    instance_idx = 0;
    std::size_t                                    material_idx = 0;
    const YachiyoMaterialData*                     mat          = nullptr;
    std::pmr::vector<std::pair<std::uint8_t, rg::GPUBufferHandle>> vertex_buffers;
    rg::GPUBufferHandle                            indices;
    gfx::Format                                    index_format = gfx::Format::R32_UINT;
    std::size_t                                    first_index  = 0;
    std::size_t                                    index_count  = 0;
    bool                                           is_backdrop  = false;
};

}  // namespace yachiyo_render_detail

YachiyoNprRenderer::YachiyoNprRenderer(const asset::ResourceLoadContext& load_context)
    : m_Device(load_context.device),
      m_LoadContext(load_context),
      m_Sampler(gfx::Sampler::Create(m_Device, m_LoadContext.bindings, {
          .name          = "YachiyoNprSampler",
          .address_u     = gfx::AddressMode::Repeat,
          .address_v     = gfx::AddressMode::Repeat,
          .address_w     = gfx::AddressMode::Repeat,
          .mag_filter    = gfx::FilterMode::Linear,
          .min_filter    = gfx::FilterMode::Linear,
          .mipmap_filter = gfx::FilterMode::Linear,
      })) {}

void YachiyoNprRenderer::EnsurePipelines() {
    if (m_OpaqueWriteStencil6) return;

    constexpr auto kColorFmt = gfx::Format::R8G8B8A8_UNORM;
    constexpr auto kDepthFmt = gfx::Format::D24_UNORM_S8_UINT;

    // 1. Backdrop (no depth test/write)
    {
        auto sh = yachiyo_render_detail::CreateShaderPair(m_LoadContext, "YachiyoBackdrop", "VSBackdrop", "PSBackdrop");
        m_BackdropPipeline = gfx::RenderPipeline::Create(m_Device, m_LoadContext.bindings, {
            .name                 = "YachiyoBackdrop",
            .assembly_state       = {.primitive = gfx::PrimitiveTopology::TriangleList},
            .rasterization_state  = {.cull_mode = gfx::CullMode::None},
            .depth_stencil_state  = {.depth_test_enable = false, .depth_write_enable = false},
            .render_format        = kColorFmt,
            .depth_stencil_format = kDepthFmt,
        }, sh);
    }

    auto forward_shaders = yachiyo_render_detail::CreateShaderPair(m_LoadContext, "YachiyoForward", "VSForward", "PSForward");

    // 2. Opaque character surfaces (face, skin, cloth) -> write stencil 6
    {
        const auto st = yachiyo_render_detail::MakeStencilState(6, gfx::CompareOp::Always, gfx::StencilOp::Replace);
        m_OpaqueWriteStencil6 = gfx::RenderPipeline::Create(m_Device, m_LoadContext.bindings, {
            .name                 = "YachiyoOpaqueS6",
            .assembly_state       = {.primitive = gfx::PrimitiveTopology::TriangleList},
            .vertex_input_layout  = forward_shaders[0]->GetVertexLayout(),
            .rasterization_state  = {.cull_mode = gfx::CullMode::Back},
            .depth_stencil_state  = {
                .depth_test_enable   = true,
                .depth_write_enable  = true,
                .depth_compare_op    = gfx::CompareOp::LessEqual,
                .stencil_test_enable = true,
                .front               = st,
                .back                = st,
            },
            .render_format        = kColorFmt,
            .depth_stencil_format = kDepthFmt,
        }, forward_shaders);
    }

    // 3. Hair surfaces -> write stencil 7 (so eyebrows can softly overlay bangs, while FakeShadow only hits stencil 6)
    {
        const auto st = yachiyo_render_detail::MakeStencilState(7, gfx::CompareOp::Always, gfx::StencilOp::Replace);
        m_HairWriteStencil7 = gfx::RenderPipeline::Create(m_Device, m_LoadContext.bindings, {
            .name                 = "YachiyoHairS7",
            .assembly_state       = {.primitive = gfx::PrimitiveTopology::TriangleList},
            .vertex_input_layout  = forward_shaders[0]->GetVertexLayout(),
            .rasterization_state  = {.cull_mode = gfx::CullMode::None},
            .depth_stencil_state  = {
                .depth_test_enable   = true,
                .depth_write_enable  = true,
                .depth_compare_op    = gfx::CompareOp::LessEqual,
                .stencil_test_enable = true,
                .front               = st,
                .back                = st,
            },
            .render_format        = kColorFmt,
            .depth_stencil_format = kDepthFmt,
        }, forward_shaders);
    }

    // 4. Outline pass (Cull Front, ZTest LessEqual, ZWrite Off — clean silhouette outlines without fold clobbering)
    {
        auto sh = yachiyo_render_detail::CreateShaderPair(m_LoadContext, "YachiyoOutline", "VSOutline", "PSOutline");
        m_OutlinePipeline = gfx::RenderPipeline::Create(m_Device, m_LoadContext.bindings, {
            .name                 = "YachiyoOutline",
            .assembly_state       = {.primitive = gfx::PrimitiveTopology::TriangleList},
            .vertex_input_layout  = sh[0]->GetVertexLayout(),
            .rasterization_state  = {.cull_mode = gfx::CullMode::Front},
            .depth_stencil_state  = {
                .depth_test_enable  = true,
                .depth_write_enable = false,
                .depth_compare_op   = gfx::CompareOp::LessEqual,
            },
            .render_format        = kColorFmt,
            .depth_stencil_format = kDepthFmt,
        }, sh);
    }

    // 5. Eye overlay (GurukunShader/NoOutline/NPR_Eye 443: SrcAlpha / InvSrcAlpha, ZWrite Off)
    {
        auto sh = yachiyo_render_detail::CreateShaderPair(m_LoadContext, "YachiyoEye", "VSForward", "PSEye");
        m_EyePipeline = gfx::RenderPipeline::Create(m_Device, m_LoadContext.bindings, {
            .name                 = "YachiyoEye",
            .assembly_state       = {.primitive = gfx::PrimitiveTopology::TriangleList},
            .vertex_input_layout  = sh[0]->GetVertexLayout(),
            .rasterization_state  = {.cull_mode = gfx::CullMode::Back},
            .depth_stencil_state  = {
                .depth_test_enable  = true,
                .depth_write_enable = false,
                .depth_compare_op   = gfx::CompareOp::LessEqual,
            },
            .blend_state          = {
                .blend_enable           = true,
                .src_color_blend_factor = gfx::BlendFactor::SrcAlpha,
                .dst_color_blend_factor = gfx::BlendFactor::InvSrcAlpha,
                .color_blend_op         = gfx::BlendOp::Add,
                .src_alpha_blend_factor = gfx::BlendFactor::One,
                .dst_alpha_blend_factor = gfx::BlendFactor::InvSrcAlpha,
                .alpha_blend_op         = gfx::BlendOp::Add,
            },
            .render_format        = kColorFmt,
            .depth_stencil_format = kDepthFmt,
        }, sh);
    }

    // 6. Eyebrow / Eyeline normal forward pass (419 Pass 1)
    {
        m_EyebrowForward = gfx::RenderPipeline::Create(m_Device, m_LoadContext.bindings, {
            .name                 = "YachiyoEyebrowForward",
            .assembly_state       = {.primitive = gfx::PrimitiveTopology::TriangleList},
            .vertex_input_layout  = forward_shaders[0]->GetVertexLayout(),
            .rasterization_state  = {.cull_mode = gfx::CullMode::Back},
            .depth_stencil_state  = {
                .depth_test_enable  = true,
                .depth_write_enable = true,
                .depth_compare_op   = gfx::CompareOp::LessEqual,
            },
            .render_format        = kColorFmt,
            .depth_stencil_format = kDepthFmt,
        }, forward_shaders);
    }

    // 7. Eyebrow through-hair overlay pass (419 Pass 0: ZTest Always, ZWrite Off, Stencil == 7)
    {
        auto sh = yachiyo_render_detail::CreateShaderPair(m_LoadContext, "YachiyoEyebrowOverlay", "VSForward", "PSEyebrowOverlay");
        const auto st = yachiyo_render_detail::MakeStencilState(7, gfx::CompareOp::Equal, gfx::StencilOp::Keep);
        m_EyebrowOverlay = gfx::RenderPipeline::Create(m_Device, m_LoadContext.bindings, {
            .name                 = "YachiyoEyebrowOverlay",
            .assembly_state       = {.primitive = gfx::PrimitiveTopology::TriangleList},
            .vertex_input_layout  = sh[0]->GetVertexLayout(),
            .rasterization_state  = {.cull_mode = gfx::CullMode::Back},
            .depth_stencil_state  = {
                .depth_test_enable   = false,
                .depth_write_enable  = false,
                .depth_compare_op    = gfx::CompareOp::Always,
                .stencil_test_enable = true,
                .front               = st,
                .back                = st,
            },
            .blend_state          = {
                .blend_enable           = true,
                .src_color_blend_factor = gfx::BlendFactor::SrcAlpha,
                .dst_color_blend_factor = gfx::BlendFactor::InvSrcAlpha,
                .color_blend_op         = gfx::BlendOp::Add,
                .src_alpha_blend_factor = gfx::BlendFactor::One,
                .dst_alpha_blend_factor = gfx::BlendFactor::InvSrcAlpha,
                .alpha_blend_op         = gfx::BlendOp::Add,
            },
            .render_format        = kColorFmt,
            .depth_stencil_format = kDepthFmt,
        }, sh);
    }

    // 8. Bangs FakeShadow (399: DstColor * SrcColor, ZWrite Off, ZTest LessEqual, Cull None, Stencil == 6)
    {
        auto sh = yachiyo_render_detail::CreateShaderPair(m_LoadContext, "YachiyoFakeShadow", "VSFakeShadow", "PSFakeShadow");
        const auto st = yachiyo_render_detail::MakeStencilState(6, gfx::CompareOp::Equal, gfx::StencilOp::Keep);
        m_FakeShadowPipeline = gfx::RenderPipeline::Create(m_Device, m_LoadContext.bindings, {
            .name                 = "YachiyoFakeShadow",
            .assembly_state       = {.primitive = gfx::PrimitiveTopology::TriangleList},
            .vertex_input_layout  = sh[0]->GetVertexLayout(),
            .rasterization_state  = {.cull_mode = gfx::CullMode::None},
            .depth_stencil_state  = {
                .depth_test_enable   = true,
                .depth_write_enable  = false,
                .depth_compare_op    = gfx::CompareOp::LessEqual,
                .stencil_test_enable = true,
                .front               = st,
                .back                = st,
            },
            .blend_state          = {
                .blend_enable           = true,
                .src_color_blend_factor = gfx::BlendFactor::DstColor,
                .dst_color_blend_factor = gfx::BlendFactor::Zero,
                .color_blend_op         = gfx::BlendOp::Add,
                .src_alpha_blend_factor = gfx::BlendFactor::Zero,
                .dst_alpha_blend_factor = gfx::BlendFactor::One,
                .alpha_blend_op         = gfx::BlendOp::Add,
            },
            .render_format        = kColorFmt,
            .depth_stencil_format = kDepthFmt,
        }, sh);
    }

    // 9. 2x SSAA Resolve
    {
        auto sh = yachiyo_render_detail::CreateShaderPair(m_LoadContext, "YachiyoResolve", "VSResolve", "PSResolve");
        m_ResolvePipeline = gfx::RenderPipeline::Create(m_Device, m_LoadContext.bindings, {
            .name                = "YachiyoResolve",
            .assembly_state      = {.primitive = gfx::PrimitiveTopology::TriangleList},
            .rasterization_state = {.cull_mode = gfx::CullMode::None},
            .depth_stencil_state = {.depth_test_enable = false, .depth_write_enable = false},
            .render_format       = kColorFmt,
        }, sh);
    }
}

auto YachiyoNprRenderer::Build(rg::RenderGraph& graph, const NprRenderRequest& request) -> rg::TextureHandle {
    m_Skinning.BeginFrame();
    if (!graph.IsValid(request.target) || !request.rig) return request.target;

    EnsurePipelines();

    auto target_desc = graph.GetResourceDesc(request.target);
    auto raster_color = request.target;
    if (request.options.supersampling) {
        target_desc.name = "YachiyoSSAA";
        target_desc.width *= 2;
        target_desc.height *= 2;
        target_desc.usages = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::SRV;
        raster_color = graph.Create(target_desc);
    }

    const auto depth = graph.Create(gfx::TextureDesc{
        .name        = "YachiyoDepthStencil",
        .width       = target_desc.width,
        .height      = target_desc.height,
        .format      = gfx::Format::D24_UNORM_S8_UINT,
        .clear_value = gfx::ClearDepthStencil{.depth = 1.0f, .stencil = 0},
        .usages      = gfx::TextureUsageFlags::DepthStencil,
    });

    // Dispatch batched GPU skinning + BlendShapes for character meshes not overridden by XPBD cloth
    {
        std::pmr::vector<render::GpuSkinning::BatchItem> batch;
        batch.reserve(request.rig->meshes.size());
        for (std::size_t mi = 0; mi < request.rig->meshes.size(); ++mi) {
            if (request.cloth_sim && request.cloth_sim->HasClothBuffers(mi)) continue;
            const auto& mb = request.rig->meshes[mi];
            const auto& sm = mb.entity.Get<asset::SkinnedMesh>();
            if (mb.mesh && sm.pose) {
                batch.push_back({mb.mesh->vertices, sm.pose});
            }
        }
        if (!batch.empty()) {
            m_Skinning.BuildBatch(graph, m_LoadContext, batch);
        }
    }

    // Dispatch real-time 600 Hz Graph-Colored GPU Compute XPBD Cloth simulation (zero CPU readback!)
    if (request.cloth_sim && request.cloth_sim->IsGpuMode()) {
        request.cloth_sim->BuildComputePass(graph, m_LoadContext);
    }

    const auto rendered = BuildMainPass(graph, request, raster_color, depth);
    return request.options.supersampling ? BuildResolvePass(graph, rendered, request.target) : rendered;
}

auto YachiyoNprRenderer::BuildMainPass(rg::RenderGraph& graph, const NprRenderRequest& request,
                                       rg::TextureHandle color, rg::TextureHandle depth) -> rg::TextureHandle {
    const auto& rig        = *request.rig;
    const auto  color_desc = graph.GetResourceDesc(color);
    const auto  storage    = gfx::GPUBuffer::GetStorageViewRequirements(m_Device);

    // Collect per-mesh skin streams and instance transforms
    std::pmr::vector<yachiyo_render_detail::InstanceConstant> instances;
    instances.reserve(rig.meshes.size());
    std::vector<const render::GpuSkinning::Streams*> mesh_streams(rig.meshes.size(), nullptr);
    std::vector<rg::GPUBufferHandle>                 cloth_pos_handles(rig.meshes.size());
    std::vector<rg::GPUBufferHandle>                 cloth_nrm_handles(rig.meshes.size());
    std::vector<rg::GPUBufferHandle>                 cloth_outline_idx_handles(rig.meshes.size());

    for (std::size_t mi = 0; mi < rig.meshes.size(); ++mi) {
        const auto& mb = rig.meshes[mi];
        const auto& tf = mb.entity.Get<asset::Transform>();
        const auto& sm = mb.entity.Get<asset::SkinnedMesh>();
        instances.push_back({
            .model         = tf.world_matrix,
            .normal_matrix = math::transpose(math::inverse(tf.world_matrix)),
        });
        if (request.cloth_sim && request.cloth_sim->HasClothBuffers(mi)) {
            if (request.cloth_sim->IsGpuMode()) {
                cloth_pos_handles[mi] = request.cloth_sim->GetFramePositionHandle(mi);
                cloth_nrm_handles[mi] = request.cloth_sim->GetFrameNormalHandle(mi);
            } else {
                cloth_pos_handles[mi] = graph.Import(request.cloth_sim->GetPositionBuffer(mi));
                cloth_nrm_handles[mi] = graph.Import(request.cloth_sim->GetNormalBuffer(mi));
            }
            if (request.cloth_sim->HasOutlineIndexBuffer(mi)) {
                cloth_outline_idx_handles[mi] = graph.Import(request.cloth_sim->GetOutlineIndexBuffer(mi));
            }
        } else {
            mesh_streams[mi] = &m_Skinning.Build(graph, m_LoadContext, mb.mesh->vertices, sm.pose);
        }
    }

    // Collect ordered materials
    std::vector<const YachiyoMaterialData*>       mat_list;
    std::unordered_map<std::uint32_t, std::size_t> mat_idx_map;
    for (const auto& [mid, mdata] : rig.materials) {
        mat_idx_map.emplace(mid, mat_list.size());
        mat_list.push_back(&mdata);
    }

    // Build ordered draw commands matching Unity RenderQueue + Stencil pipeline
    std::pmr::vector<yachiyo_render_detail::DrawCmd> cmds;
    cmds.reserve(32);

    // 0. Backdrop
    cmds.push_back({.pipeline = m_BackdropPipeline, .is_backdrop = true});

    const auto push_submesh = [&](std::size_t mi, std::size_t smi, const YachiyoSubMeshBinding& sm,
                                  const std::shared_ptr<gfx::RenderPipeline>& pipe, bool is_outline = false) {
        const auto& mb       = rig.meshes[mi];
        const auto  mat_idx  = mat_idx_map.at(sm.material_id);
        const auto* mat_ptr  = mat_list[mat_idx];

        rg::GPUBufferHandle idx_handle = graph.Import(mb.mesh->indices->GetGPUData());
        gfx::Format         idx_fmt    = mb.mesh->indices->Type() == asset::IndexType::UINT16 ? gfx::Format::R16_UINT : gfx::Format::R32_UINT;
        std::size_t         first_idx  = sm.first_index;
        std::size_t         idx_cnt    = sm.index_count;
        if (is_outline && graph.IsValid(cloth_outline_idx_handles[mi])) {
            const auto [o_first, o_cnt] = request.cloth_sim->GetOutlineSubmeshRange(mi, smi);
            if (o_cnt == 0) return;
            idx_handle = cloth_outline_idx_handles[mi];
            idx_fmt    = gfx::Format::R32_UINT;
            first_idx  = o_first;
            idx_cnt    = o_cnt;
        }

        yachiyo_render_detail::DrawCmd cmd{
            .pipeline     = pipe,
            .instance_idx = mi,
            .material_idx = mat_idx,
            .mat          = mat_ptr,
            .indices      = idx_handle,
            .index_format = idx_fmt,
            .first_index  = first_idx,
            .index_count  = idx_cnt,
        };
        for (const auto& vattr : pipe->GetDesc().vertex_input_layout) {
            const auto a = asset::semantic_to_vertex_attribute(vattr.semantic);
            if (a == asset::VertexAttribute::Position && graph.IsValid(cloth_pos_handles[mi])) {
                cmd.vertex_buffers.emplace_back(vattr.binding, cloth_pos_handles[mi]);
            } else if (a == asset::VertexAttribute::Normal && graph.IsValid(cloth_nrm_handles[mi])) {
                cmd.vertex_buffers.emplace_back(vattr.binding, cloth_nrm_handles[mi]);
            } else if (mesh_streams[mi] && graph.IsValid((*mesh_streams[mi])[a])) {
                cmd.vertex_buffers.emplace_back(vattr.binding, (*mesh_streams[mi])[a]);
            } else if (auto data = mb.mesh->vertices->GetAttributeData(a); data && data->get().gpu_buffer) {
                cmd.vertex_buffers.emplace_back(vattr.binding, graph.Import(data->get().gpu_buffer));
            }
        }
        cmds.push_back(std::move(cmd));
    };

    // Pass A: Opaque surfaces (queue == 2000: cloth1, cloth2, skin, face[0], eyeline[1], Mendako_eye) -> stencil 6
    for (std::size_t mi = 0; mi < rig.meshes.size(); ++mi) {
        for (std::size_t smi = 0; smi < rig.meshes[mi].submeshes.size(); ++smi) {
            const auto& sm  = rig.meshes[mi].submeshes[smi];
            const auto& mat = rig.materials.at(sm.material_id);
            if (mat.shader_kind == NprShaderKind::Npr && mat.queue < 2400) {
                push_submesh(mi, smi, sm, m_OpaqueWriteStencil6);
            }
        }
    }
    // Pass A2: Opaque outlines (excludes hidden inner cloth linings so concave folds never punch black blocks!)
    for (std::size_t mi = 0; mi < rig.meshes.size(); ++mi) {
        for (std::size_t smi = 0; smi < rig.meshes[mi].submeshes.size(); ++smi) {
            const auto& sm  = rig.meshes[mi].submeshes[smi];
            const auto& mat = rig.materials.at(sm.material_id);
            if (mat.shader_kind == NprShaderKind::Npr && mat.queue < 2400 && mat.outline_width > 0.0f) {
                push_submesh(mi, smi, sm, m_OutlinePipeline, true);
            }
        }
    }

    // Pass B: Hair surfaces (queue == 2450, mat 97) -> stencil 7
    for (std::size_t mi = 0; mi < rig.meshes.size(); ++mi) {
        for (std::size_t smi = 0; smi < rig.meshes[mi].submeshes.size(); ++smi) {
            const auto& sm  = rig.meshes[mi].submeshes[smi];
            const auto& mat = rig.materials.at(sm.material_id);
            if (mat.shader_kind == NprShaderKind::Npr && mat.queue >= 2400) {
                push_submesh(mi, smi, sm, m_HairWriteStencil7);
            }
        }
    }
    // Pass B2: Hair outlines
    for (std::size_t mi = 0; mi < rig.meshes.size(); ++mi) {
        for (std::size_t smi = 0; smi < rig.meshes[mi].submeshes.size(); ++smi) {
            const auto& sm  = rig.meshes[mi].submeshes[smi];
            const auto& mat = rig.materials.at(sm.material_id);
            if (mat.shader_kind == NprShaderKind::Npr && mat.queue >= 2400 && mat.outline_width > 0.0f) {
                push_submesh(mi, smi, sm, m_OutlinePipeline, true);
            }
        }
    }

    // Pass C: Eye alpha overlay (mat 93, NPR_Eye)
    for (std::size_t mi = 0; mi < rig.meshes.size(); ++mi) {
        for (std::size_t smi = 0; smi < rig.meshes[mi].submeshes.size(); ++smi) {
            const auto& sm = rig.meshes[mi].submeshes[smi];
            if (rig.materials.at(sm.material_id).shader_kind == NprShaderKind::Eye) {
                push_submesh(mi, smi, sm, m_EyePipeline);
            }
        }
    }

    // Pass D: Eyebrows & Eyelines (mat 95, NPR_Eyebrow): normal forward + through-hair overlay (stencil == 7)
    for (std::size_t mi = 0; mi < rig.meshes.size(); ++mi) {
        for (std::size_t smi = 0; smi < rig.meshes[mi].submeshes.size(); ++smi) {
            const auto& sm = rig.meshes[mi].submeshes[smi];
            if (rig.materials.at(sm.material_id).shader_kind == NprShaderKind::Eyebrow) {
                push_submesh(mi, smi, sm, m_EyebrowForward);
            }
        }
    }
    for (std::size_t mi = 0; mi < rig.meshes.size(); ++mi) {
        if (rig.meshes[mi].name != "eyebrow") continue;
        for (std::size_t smi = 0; smi < rig.meshes[mi].submeshes.size(); ++smi) {
            const auto& sm = rig.meshes[mi].submeshes[smi];
            if (rig.materials.at(sm.material_id).shader_kind == NprShaderKind::Eyebrow) {
                push_submesh(mi, smi, sm, m_EyebrowOverlay);
            }
        }
    }

    // Pass E: Bangs FakeShadow (mat 94, NPR_FakeShadow: DstColor Zero, Stencil == 6)
    for (std::size_t mi = 0; mi < rig.meshes.size(); ++mi) {
        for (std::size_t smi = 0; smi < rig.meshes[mi].submeshes.size(); ++smi) {
            const auto& sm = rig.meshes[mi].submeshes[smi];
            if (rig.materials.at(sm.material_id).shader_kind == NprShaderKind::FakeShadow) {
                push_submesh(mi, smi, sm, m_FakeShadowPipeline);
            }
        }
    }

    // Allocate frame, instance, material, and bindless buffers
    const auto frame_stride = utils::align(sizeof(yachiyo_render_detail::FrameConstant), storage.size_alignment);
    const auto inst_stride  = utils::align(sizeof(yachiyo_render_detail::InstanceConstant), storage.offset_alignment);
    const auto mat_stride   = utils::align(sizeof(yachiyo_render_detail::MaterialConstant), storage.offset_alignment);
    const auto bind_stride  = utils::align(sizeof(yachiyo_render_detail::DrawBindings), storage.size_alignment);

    const auto frame_buf = graph.Create({
        .name   = "YachiyoFrameCB",
        .size   = frame_stride,
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
    });
    const auto inst_buf = graph.Create({
        .name   = "YachiyoInstCB",
        .size   = std::max<std::size_t>(inst_stride, inst_stride * instances.size()),
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
    });
    const auto mat_buf = graph.Create({
        .name   = "YachiyoMatCB",
        .size   = std::max<std::size_t>(mat_stride, mat_stride * mat_list.size()),
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
    });
    const auto bind_buf = graph.Create({
        .name   = "YachiyoBindless",
        .size   = bind_stride * cmds.size(),
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
    });

    const auto sampler_h = graph.Import(m_Sampler);

    rg::RenderPassBuilder builder(graph);
    builder.SetName("YachiyoNprPass");
    builder.SetRenderTarget(color, true);
    builder.SetDepthStencil(depth, true);
    builder.AddSampler(sampler_h);

    const auto frame_edge = builder.Read(frame_buf, {.offset = 0, .element_size = sizeof(yachiyo_render_detail::FrameConstant), .element_count = 1},
                                         gfx::PipelineStage::VertexShader | gfx::PipelineStage::PixelShader);
    const auto bind_edge  = builder.Read(bind_buf, {.offset = 0, .element_size = bind_stride, .element_count = cmds.size()},
                                         gfx::PipelineStage::All);

    std::vector<rg::GPUBufferEdgeHandle> inst_edges;
    inst_edges.reserve(instances.size());
    for (std::size_t i = 0; i < instances.size(); ++i) {
        inst_edges.push_back(builder.Read(inst_buf, {
            .offset        = i * inst_stride,
            .element_size  = sizeof(yachiyo_render_detail::InstanceConstant),
            .element_count = 1,
        }, gfx::PipelineStage::VertexShader));
    }

    std::vector<rg::GPUBufferEdgeHandle> mat_edges;
    mat_edges.reserve(mat_list.size());
    for (std::size_t i = 0; i < mat_list.size(); ++i) {
        mat_edges.push_back(builder.Read(mat_buf, {
            .offset        = i * mat_stride,
            .element_size  = sizeof(yachiyo_render_detail::MaterialConstant),
            .element_count = 1,
        }, gfx::PipelineStage::VertexShader | gfx::PipelineStage::PixelShader));
    }

    // Declare all textures, VBs, and IBs read by this pass
    for (const auto* m : mat_list) {
        for (const auto& t : {m->main_tex, m->shade_tex, m->sdf_tex, m->outline_mask_tex, m->matcap_tex, m->matcap_mask_tex}) {
            if (t && t->GetGPUView()) {
                builder.Read(t->GetGPUView(), gfx::PipelineStage::VertexShader | gfx::PipelineStage::PixelShader);
            }
        }
    }
    for (const auto& cmd : cmds) {
        if (cmd.is_backdrop) continue;
        for (const auto [_, vb] : cmd.vertex_buffers) builder.ReadAsVertices(vb);
        builder.ReadAsIndices(cmd.indices);
    }

    // Prepare FrameConstant
    const auto& opt = request.options;
    const std::uint32_t flags =
        (opt.enable_sdf ? 1u : 0u) |
        (opt.enable_matcap ? 2u : 0u) |
        (opt.enable_rim ? 4u : 0u) |
        (opt.enable_outline ? 8u : 0u) |
        (opt.enable_fake_shadow ? 16u : 0u) |
        (opt.enable_eyebrow_overlay ? 32u : 0u);

    const auto ldir = request.light_dir_world.norm() > 1e-5f
                          ? math::normalize(request.light_dir_world)
                          : math::vec3f(0.0f, 0.5f, 0.866f);

    const yachiyo_render_detail::FrameConstant frame_data{
        .view            = request.view.view,
        .projection      = request.view.projection,
        .proj_view       = request.view.projection * request.view.view,
        .camera_pos      = {request.view.camera_position.x, request.view.camera_position.y, request.view.camera_position.z, 1.0f},
        .light_dir_world = {ldir.x, ldir.y, ldir.z, 0.0f},
        .light_color     = {request.light_color.x, request.light_color.y, request.light_color.z, request.light_intensity},
        .head_right      = {request.head_right.x, request.head_right.y, request.head_right.z, 0.0f},
        .head_forward    = {request.head_forward.x, request.head_forward.y, request.head_forward.z, 0.0f},
        .viewport        = {static_cast<float>(color_desc.width), static_cast<float>(color_desc.height),
                            1.0f / static_cast<float>(color_desc.width), 1.0f / static_cast<float>(color_desc.height)},
        .bg_top_color    = {opt.bg_top_color.x, opt.bg_top_color.y, opt.bg_top_color.z, 1.0f},
        .bg_bottom_color = {opt.bg_bottom_color.x, opt.bg_bottom_color.y, opt.bg_bottom_color.z, 1.0f},
        .flags           = flags,
        .eyebrow_alpha   = opt.eyebrow_alpha,
        .outline_scale   = opt.outline_scale,
        .ambient_boost   = opt.ambient_boost,
    };

    std::vector<yachiyo_render_detail::MaterialConstant> mat_consts;
    mat_consts.reserve(mat_list.size());
    for (const auto* m : mat_list) mat_consts.push_back(yachiyo_render_detail::MakeMaterialConstant(*m));

    builder.SetExecutor([
        color,
        frame_buf, inst_buf, mat_buf, bind_buf,
        frame_edge, bind_edge, sampler_h,
        inst_stride, mat_stride, bind_stride,
        frame_data,
        instances = std::move(instances),
        mat_consts = std::move(mat_consts),
        inst_edges = std::move(inst_edges),
        mat_edges = std::move(mat_edges),
        cmds = std::move(cmds)
    ](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
        // Upload frame constant
        pass.Resolve(frame_edge).GetMappedSpan<yachiyo_render_detail::FrameConstant>().front() = frame_data;

        // Upload instances
        {
            auto& buf = pass.Resolve(inst_buf);
            if (auto* p = static_cast<std::byte*>(buf.Map())) {
                for (std::size_t i = 0; i < instances.size(); ++i) {
                    std::memcpy(p + i * inst_stride, &instances[i], sizeof(yachiyo_render_detail::InstanceConstant));
                }
                buf.UnMap();
            }
        }

        // Upload materials
        {
            auto& buf = pass.Resolve(mat_buf);
            if (auto* p = static_cast<std::byte*>(buf.Map())) {
                for (std::size_t i = 0; i < mat_consts.size(); ++i) {
                    std::memcpy(p + i * mat_stride, &mat_consts[i], sizeof(yachiyo_render_detail::MaterialConstant));
                }
                buf.UnMap();
            }
        }

        const auto frame_h   = pass.Resolve(frame_edge).GetBindlessHandle();
        const auto sampler_b = pass.Resolve(sampler_h).GetBindlessHandle();
        const auto bind_h    = pass.Resolve(bind_edge).GetBindlessHandle();

        // Fill DrawBindings array
        {
            auto& bbuf = pass.Resolve(bind_buf);
            if (auto* p = static_cast<std::byte*>(bbuf.Map())) {
                for (std::size_t i = 0; i < cmds.size(); ++i) {
                    const auto& c = cmds[i];
                    yachiyo_render_detail::DrawBindings db{
                        .frame_constant = frame_h,
                        .sampler        = sampler_b,
                    };
                    if (!c.is_backdrop && c.mat) {
                        db.instance_constant = pass.Resolve(inst_edges[c.instance_idx]).GetBindlessHandle();
                        db.material_constant = pass.Resolve(mat_edges[c.material_idx]).GetBindlessHandle();
                        db.main_tex          = yachiyo_render_detail::TexHandle(c.mat->main_tex);
                        db.shade_tex         = yachiyo_render_detail::TexHandle(c.mat->shade_tex);
                        db.sdf_tex           = yachiyo_render_detail::TexHandle(c.mat->sdf_tex);
                        db.outline_mask_tex  = yachiyo_render_detail::TexHandle(c.mat->outline_mask_tex);
                        db.matcap_tex        = yachiyo_render_detail::TexHandle(c.mat->matcap_tex);
                        db.matcap_mask_tex   = yachiyo_render_detail::TexHandle(c.mat->matcap_mask_tex);
                    }
                    std::memcpy(p + i * bind_stride, &db, sizeof(db));
                }
                bbuf.UnMap();
            }
        }

        auto&       cmd    = pass.GetCmd();
        const auto& target = pass.Resolve(color).GetDesc();
        cmd.SetViewPort({.width = static_cast<float>(target.width), .height = static_cast<float>(target.height)});
        cmd.SetScissorRect({.width = target.width, .height = target.height});

        for (std::size_t i = 0; i < cmds.size(); ++i) {
            const auto& c = cmds[i];
            cmd.SetPipeline(*c.pipeline);
            cmd.PushBindlessMetaInfo({
                .handle        = bind_h,
                .record_index  = static_cast<std::uint32_t>(i),
                .record_stride = static_cast<std::uint32_t>(bind_stride),
            });
            if (c.is_backdrop) {
                cmd.Draw(3);
                continue;
            }
            for (const auto [binding, vb] : c.vertex_buffers) {
                cmd.SetVertexBuffers(binding, {{pass.Resolve(vb)}}, {{0}});
            }
            cmd.SetIndexBuffer(pass.Resolve(c.indices), 0, c.index_format);
            cmd.DrawIndexed(c.index_count, 1, c.first_index, 0);
        }
    });
    builder.Finish();
    return color;
}

auto YachiyoNprRenderer::BuildResolvePass(rg::RenderGraph& graph, rg::TextureHandle src_color, rg::TextureHandle dst_color)
    -> rg::TextureHandle {
    const auto storage = gfx::GPUBuffer::GetStorageViewRequirements(m_Device);
    const auto buf     = graph.Create({
        .name   = "YachiyoResolveCB",
        .size   = utils::align(sizeof(yachiyo_render_detail::ResolveBindings), storage.size_alignment),
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
    });

    rg::RenderPassBuilder builder(graph);
    builder.SetName("YachiyoSSAAResolve");
    builder.SetRenderTarget(dst_color, true);
    const auto src_edge = builder.Read(src_color, {}, gfx::PipelineStage::PixelShader);
    const auto buf_edge = builder.Read(buf, {.element_size = sizeof(yachiyo_render_detail::ResolveBindings), .element_count = 1},
                                       gfx::PipelineStage::PixelShader);

    builder.SetExecutor([dst_color, src_edge, buf_edge, pipeline = m_ResolvePipeline](
                            const rg::RenderGraph&, const rg::RenderPassNode& pass) {
        pass.Resolve(buf_edge).GetMappedSpan<yachiyo_render_detail::ResolveBindings>().front() = {
            .color = pass.Resolve(src_edge).GetBindlessHandle(),
        };
        auto&       cmd  = pass.GetCmd();
        const auto& desc = pass.Resolve(dst_color).GetDesc();
        cmd.SetViewPort({.width = static_cast<float>(desc.width), .height = static_cast<float>(desc.height)});
        cmd.SetScissorRect({.width = desc.width, .height = desc.height});
        cmd.SetPipeline(*pipeline);
        cmd.PushBindlessMetaInfo({.handle = pass.Resolve(buf_edge).GetBindlessHandle()});
        cmd.Draw(3);
    });
    builder.Finish();
    return dst_color;
}

}  // namespace hitagi::examples::yachiyo
