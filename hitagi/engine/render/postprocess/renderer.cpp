module;
#include <cstddef>
export module render:postprocess;
import std;
import gfx;
import math;
import utils;

export namespace hitagi::render::postprocess {
enum class Tonemapping : std::uint32_t { None,
                                         ACES,
                                         Reinhard };
struct PostProcessRequest {
    rg::TextureHandle color;
    bool              bloom           = false;
    float             bloom_threshold = 1.0f;
    float             bloom_strength  = 0.1f;
    Tonemapping       tonemapping     = Tonemapping::ACES;
    float             exposure        = 1.0f;  // Linear multiplier, applied before tonemapping.
    bool              encode_srgb     = true;
    bool              fxaa            = false;
};
void ValidateShaderLayout(const gfx::ShaderProgram& program);
// Owns pipelines; graph callbacks retain them. Build copies settings and has no
// window or execution ownership. Output is RGBA32F with explicit display encoding.
class PostProcessRenderer {
public:
    PostProcessRenderer(gfx::Device& device, gfx::BindlessUtils& bindings, gfx::ShaderCompiler& compiler);
    auto Build(rg::RenderGraph& graph, PostProcessRequest request) -> rg::TextureHandle;

private:
    std::shared_ptr<gfx::RenderPipeline> m_Pipeline;
};
}  // namespace hitagi::render::postprocess

namespace hitagi::render::postprocess {
struct PostProcessBindings {
    gfx::BindlessHandle color, bloom;
    math::vec4f         source_size;  // xy source, zw destination dimensions
    math::vec4f         settings;     // threshold, strength, exposure, unused
    std::uint32_t       operation, tonemapping, encode_srgb;
};
void ValidateShaderLayout(const gfx::ShaderProgram& program) {
    const std::array fields{
        gfx::MakeShaderField<decltype(PostProcessBindings::color)>("color", offsetof(PostProcessBindings, color)),
        gfx::MakeShaderField<decltype(PostProcessBindings::bloom)>("bloom", offsetof(PostProcessBindings, bloom)),
        gfx::MakeShaderField<decltype(PostProcessBindings::source_size)>("source_size", offsetof(PostProcessBindings, source_size)),
        gfx::MakeShaderField<decltype(PostProcessBindings::settings)>("settings", offsetof(PostProcessBindings, settings)),
        gfx::MakeShaderField<decltype(PostProcessBindings::operation)>("operation", offsetof(PostProcessBindings, operation)),
        gfx::MakeShaderField<decltype(PostProcessBindings::tonemapping)>("tonemapping", offsetof(PostProcessBindings, tonemapping)),
        gfx::MakeShaderField<decltype(PostProcessBindings::encode_srgb)>("encode_srgb", offsetof(PostProcessBindings, encode_srgb)),
    };
    program.ReflectStorageStruct("PostProcessBindings").Validate(fields, sizeof(PostProcessBindings));
}
PostProcessRenderer::PostProcessRenderer(gfx::Device& device, gfx::BindlessUtils& bindings, gfx::ShaderCompiler& compiler) {
    if (device.device_type != gfx::Device::Type::Mock)
        ValidateShaderLayout(*compiler.LoadProgram({.modules = {{.name = "post_process", .path = "engine://shaders/render/post_process.slang"}}}, device.device_type == gfx::Device::Type::DX12 ? gfx::ShaderTarget::DXIL : device.device_type == gfx::Device::Type::Metal ? gfx::ShaderTarget::Metal
                                                                                                                                                                                                                     : gfx::ShaderTarget::SPIRV));
    std::pmr::vector<std::shared_ptr<gfx::Shader>> shaders;
    for (auto type : {gfx::ShaderType::Vertex, gfx::ShaderType::Pixel})
        shaders.emplace_back(gfx::Shader::Create(device, compiler, {.type = type, .entry = type == gfx::ShaderType::Vertex ? "VSMain" : "PSMain", .program = {.modules = {{.name = "post_process", .path = "engine://shaders/render/post_process.slang"}}}}));
    m_Pipeline = gfx::RenderPipeline::Create(device, bindings, {.name = "PostProcess", .rasterization_state = {.cull_mode = gfx::CullMode::None}, .render_format = gfx::Format::R32G32B32A32_FLOAT}, shaders);
}
auto PostProcessRenderer::Build(rg::RenderGraph& graph, PostProcessRequest request) -> rg::TextureHandle {
    if (!graph.IsValid(request.color)) throw std::invalid_argument("PostProcess requires a color texture");
    if (!std::isfinite(request.exposure) || request.exposure < 0 || !std::isfinite(request.bloom_threshold) || request.bloom_threshold < 0 || !std::isfinite(request.bloom_strength) || request.bloom_strength < 0 || static_cast<unsigned>(request.tonemapping) > 2)
        throw std::invalid_argument("Invalid postprocess settings");
    const auto desc = graph.GetResourceDesc(request.color);
    if (!desc.width || !desc.height || desc.array_size != 1 || desc.depth != 1) throw std::invalid_argument("PostProcess requires a nonempty 2D texture");
    auto add = [&](rg::TextureHandle source, rg::TextureHandle bloom, unsigned operation, unsigned width, unsigned height) {
        const auto            input  = graph.GetResourceDesc(source);
        const auto            target = graph.Create(gfx::TextureDesc{.name = "PostProcessColor", .width = width, .height = height, .format = gfx::Format::R32G32B32A32_FLOAT, .usages = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::SRV | gfx::TextureUsageFlags::CopySrc});
        const auto            buffer = graph.Create(gfx::GPUBufferDesc{.name = "PostProcessBindings", .size = utils::align(sizeof(PostProcessBindings), gfx::GPUBuffer::GetStorageViewRequirements(graph.GetDevice()).size_alignment), .usages = gfx::GPUBufferUsageFlags::MapWrite | gfx::GPUBufferUsageFlags::StorageRead});
        rg::RenderPassBuilder builder(graph);
        const std::array      names{"BloomThresholdDownsample", "BloomHorizontal", "BloomVertical", "PostProcessTonemap", "PostProcessFxaa"};
        builder.SetName(names[operation]);
        builder.SetRenderTarget(target, true);
        const auto read = builder.Read(source, {}, gfx::PipelineStage::PixelShader);
        const auto glow = builder.Read(bloom, {}, gfx::PipelineStage::PixelShader);
        const auto args = builder.Read(buffer, {.element_size = sizeof(PostProcessBindings), .element_count = 1}, gfx::PipelineStage::PixelShader);
        builder.SetExecutor([=, pipeline = m_Pipeline](const rg::RenderGraph&, const rg::RenderPassNode& pass) {
            pass.Resolve(args).GetMappedSpan<PostProcessBindings>().front() = {
                .color = pass.Resolve(read).GetBindlessHandle(), .bloom = pass.Resolve(glow).GetBindlessHandle(), .source_size = {float(input.width), float(input.height), float(width), float(height)}, .settings = {request.bloom_threshold, request.bloom ? request.bloom_strength : 0, request.exposure, 0}, .operation = operation, .tonemapping = static_cast<std::uint32_t>(request.tonemapping), .encode_srgb = request.encode_srgb};
            auto& cmd = pass.GetCmd();
            cmd.SetPipeline(*pipeline);
            cmd.SetViewPort({.width = float(width), .height = float(height)});
            cmd.SetScissorRect({.width = width, .height = height});
            cmd.PushBindlessMetaInfo({.handle = pass.Resolve(args).GetBindlessHandle()});
            cmd.Draw(3);
        });
        builder.Finish();
        return target;
    };
    auto glow = request.color;
    if (request.bloom) {
        const auto width = (desc.width + 1) / 2, height = (desc.height + 1) / 2;
        glow = add(request.color, request.color, 0, width, height);
        glow = add(glow, glow, 1, width, height);
        glow = add(glow, glow, 2, width, height);
    }
    auto output = add(request.color, glow, 3, desc.width, desc.height);
    if (request.fxaa) output = add(output, output, 4, desc.width, desc.height);
    return output;
}
}  // namespace hitagi::render::postprocess
