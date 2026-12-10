module;
#include <cstddef>
#include "interop/tracy_macros.hpp"

export module render:skinning;
import interop.tracy;
import std;
import asset;
import gfx;
import math;
import utils;

export namespace hitagi::render {

void ValidateSkinShaderLayouts(const gfx::ShaderProgram& program);

// Per-renderer pipeline and per-Build graph handles. Graph owns buffers through
// GPU completion and pools the transient output buffers between executions.
class GpuSkinning {
public:
    using Streams = utils::EnumArray<rg::GPUBufferHandle, asset::VertexAttribute>;
    struct BatchItem {
        std::shared_ptr<asset::VertexArray>      vertices;
        std::shared_ptr<const asset::SkinPose>   pose;
    };
    void BeginFrame() {
        m_Streams.clear();
        m_Worlds.clear();
        m_CpuPalettes.clear();
        std::erase_if(m_Bindings, [](const auto& entry) { return entry.second.owner.expired(); });
    }
    void BuildBatch(rg::RenderGraph& graph, const asset::ResourceLoadContext& context,
                    std::span<const BatchItem> items);
    auto Build(rg::RenderGraph& graph, const asset::ResourceLoadContext& context,
               const std::shared_ptr<asset::VertexArray>& vertices,
               const std::shared_ptr<const asset::SkinPose>& pose) -> const Streams&;
private:
    auto BuildPalette(rg::RenderGraph& graph, const asset::ResourceLoadContext& context,
                      const std::shared_ptr<const asset::SkinPose>& pose) -> rg::GPUBufferHandle;
    struct BindingBuffer {
        std::weak_ptr<const asset::Skin> owner;
        std::shared_ptr<gfx::GPUBuffer> buffer;
    };
    std::pmr::unordered_map<const asset::Skin*, BindingBuffer> m_Bindings;
    std::pmr::unordered_map<const void*, rg::GPUBufferHandle> m_Worlds;
    std::pmr::unordered_map<const void*, rg::GPUBufferHandle> m_CpuPalettes;
    std::shared_ptr<gfx::ComputePipeline> m_PalettePipeline;
    std::shared_ptr<gfx::ComputePipeline> m_Pipeline;
    std::pmr::map<std::pair<const asset::VertexArray*, const asset::SkinPose*>, Streams> m_Streams;
};
}

namespace hitagi::render {
struct SkinArguments {
    std::array<gfx::BindlessHandle, 4> inputs, outputs;
    gfx::BindlessHandle indices, weights, palette;
    gfx::BindlessHandle morph_ranges, morph_deltas, morph_weights;
    std::uint32_t count = 0, attributes = 0, morph_target_count = 0, _pad = 0;
};

void ValidateSkinShaderLayouts(const gfx::ShaderProgram& program) {
    {
        const std::array fields{
            gfx::MakeShaderField<decltype(asset::BlendShapeVertexRange::offset)>("offset", offsetof(asset::BlendShapeVertexRange, offset)),
            gfx::MakeShaderField<decltype(asset::BlendShapeVertexRange::count)>("count", offsetof(asset::BlendShapeVertexRange, count)),
        };
        program.ReflectStorageStruct("BlendShapeVertexRange").Validate(fields, sizeof(asset::BlendShapeVertexRange));
    }
    {
        const std::array fields{
            gfx::MakeShaderField<decltype(asset::BlendShapeDelta::target_index)>("target_index", offsetof(asset::BlendShapeDelta, target_index)),
            gfx::MakeShaderField<decltype(asset::BlendShapeDelta::position_delta)>("position_delta", offsetof(asset::BlendShapeDelta, position_delta)),
            gfx::MakeShaderField<decltype(asset::BlendShapeDelta::normal_delta)>("normal_delta", offsetof(asset::BlendShapeDelta, normal_delta)),
            gfx::MakeShaderField<decltype(asset::BlendShapeDelta::_pad)>("_pad", offsetof(asset::BlendShapeDelta, _pad)),
        };
        program.ReflectStorageStruct("BlendShapeDelta").Validate(fields, sizeof(asset::BlendShapeDelta));
    }
    {
        const std::array fields{
            gfx::ShaderField{.name = "inputs", .slang_type = "hitagi::SimpleBuffer[4]", .offset = offsetof(SkinArguments, inputs), .size = sizeof(SkinArguments::inputs)},
            gfx::ShaderField{.name = "outputs", .slang_type = "hitagi::RWSimpleBuffer[4]", .offset = offsetof(SkinArguments, outputs), .size = sizeof(SkinArguments::outputs)},
            gfx::MakeShaderField<decltype(SkinArguments::indices)>("indices", offsetof(SkinArguments, indices)),
            gfx::MakeShaderField<decltype(SkinArguments::weights)>("weights", offsetof(SkinArguments, weights)),
            gfx::MakeShaderField<decltype(SkinArguments::palette)>("palette", offsetof(SkinArguments, palette)),
            gfx::MakeShaderField<decltype(SkinArguments::morph_ranges)>("morph_ranges", offsetof(SkinArguments, morph_ranges)),
            gfx::MakeShaderField<decltype(SkinArguments::morph_deltas)>("morph_deltas", offsetof(SkinArguments, morph_deltas)),
            gfx::MakeShaderField<decltype(SkinArguments::morph_weights)>("morph_weights", offsetof(SkinArguments, morph_weights)),
            gfx::MakeShaderField<decltype(SkinArguments::count)>("count", offsetof(SkinArguments, count)),
            gfx::MakeShaderField<decltype(SkinArguments::attributes)>("attributes", offsetof(SkinArguments, attributes)),
            gfx::MakeShaderField<decltype(SkinArguments::morph_target_count)>("morph_target_count", offsetof(SkinArguments, morph_target_count)),
            gfx::MakeShaderField<decltype(SkinArguments::_pad)>("_pad", offsetof(SkinArguments, _pad)),
        };
        program.ReflectStorageStruct("SkinArguments").Validate(fields, sizeof(SkinArguments));
    }
}

struct PaletteArguments {
    math::mat4f world_to_mesh;
    gfx::BindlessHandle worlds, inverse_bind, output;
    std::uint32_t count;
};

auto GpuSkinning::BuildPalette(rg::RenderGraph& graph, const asset::ResourceLoadContext& context,
                              const std::shared_ptr<const asset::SkinPose>& pose) -> rg::GPUBufferHandle {
    ZoneScopedNS("GpuSkin.BuildPalettePass", 0);
    const auto count = pose->joint_worlds->size();
    if (!pose->skin || !count || count != pose->skin->GetInverseBindMatrices().size() ||
        count > std::numeric_limits<std::uint32_t>::max()) throw std::invalid_argument("Invalid GPU palette binding");
    if (!m_PalettePipeline) {
        auto shader = gfx::Shader::Create(context.device, context.shader_compiler,
            {.name = "SkinPalette", .type = gfx::ShaderType::Compute, .entry = "main", .program = {.modules = {{.name = "skin_palette", .path = "engine://shaders/render/skin_palette.slang"}}}});
        if (!shader) throw std::runtime_error("Skin palette shader compilation failed");
        m_PalettePipeline = gfx::ComputePipeline::Create(context.device, context.bindings, {.name = "SkinPalette"}, shader);
    }
    auto& binding = m_Bindings[pose->skin.get()];
    if (binding.owner.expired()) {
        ZoneScopedNS("GpuSkin.UploadInverseBind", 0);
        binding.owner = pose->skin;
        binding.buffer = gfx::GPUBuffer::Create(context.device,
            {.name = "InverseBind", .size = count * sizeof(math::mat4f),
             .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::CopyDst},
            std::as_bytes(pose->skin->GetInverseBindMatrices()));
    }
    auto [world, inserted] = m_Worlds.try_emplace(pose->joint_worlds.get());
    bool upload_worlds = false;
    if (inserted) {
        ZoneScopedNS("GpuSkin.UploadJointWorlds", 0);
        world->second = graph.Create({
            .name   = "JointWorlds",
            .size   = count * sizeof(math::mat4f),
            .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
        });
        upload_worlds = true;
    }
    const auto output = graph.Create({.name = "ComputedSkinPalette", .size = count * sizeof(math::mat4f),
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::StorageWrite});
    const auto arguments = graph.Create({.name = "PaletteArguments", .size = sizeof(PaletteArguments),
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite});
    rg::ComputePassBuilder builder(graph);
    builder.SetName(std::format("GpuSkinPalette-{}", arguments.index));
    const auto worlds = builder.Read(world->second, {.element_size = sizeof(math::mat4f), .element_count = count});
    const auto inverse = builder.Read(graph.Import(binding.buffer), {.element_size = sizeof(math::mat4f), .element_count = count});
    const auto result = builder.Write(output, {.element_size = sizeof(math::mat4f), .element_count = count});
    const auto args = builder.Read(arguments, {.element_size = sizeof(PaletteArguments), .element_count = 1});
    builder.SetExecutor([pose, pipeline = m_PalettePipeline, worlds, inverse, result, args, count, upload_worlds]
        (const rg::RenderGraph&, const rg::ComputePassNode& pass) {
        if (upload_worlds) {
            auto mapped = pass.Resolve(worlds).GetMappedSpan<math::mat4f>();
            std::memcpy(mapped.data(), pose->joint_worlds->data(), count * sizeof(math::mat4f));
        }
        PaletteArguments data{pose->world_to_mesh, pass.Resolve(worlds).GetBindlessHandle(),
            pass.Resolve(inverse).GetBindlessHandle(), pass.Resolve(result).GetBindlessHandle(), static_cast<std::uint32_t>(count)};
        { auto mapped = pass.Resolve(args).GetMappedSpan<PaletteArguments>(); mapped[0] = data; }
        auto& cmd = pass.GetCmd();
        cmd.SetPipeline(*pipeline);
        cmd.PushBindlessMetaInfo({.handle = pass.Resolve(args).GetBindlessHandle()});
        cmd.Dispatch({static_cast<std::uint32_t>((count + 63) / 64), 1, 1});
    });
    builder.Finish();
    return output;
}

void GpuSkinning::BuildBatch(rg::RenderGraph& graph, const asset::ResourceLoadContext& context,
                             std::span<const BatchItem> items) {
    ZoneScopedNS("GpuSkin.BuildBatch", 0);
    if (items.empty()) return;

    struct DispatchEntry {
        std::shared_ptr<const asset::SkinPose>  pose;
        std::size_t                             count = 0;
        std::uint32_t                           flags = 0;
        bool                                    has_morph = false;
        rg::GPUBufferEdgeHandle                 palette_access{};
        rg::GPUBufferEdgeHandle                 indices{};
        rg::GPUBufferEdgeHandle                 weights{};
        std::array<rg::GPUBufferEdgeHandle, 4>  inputs{};
        std::array<rg::GPUBufferEdgeHandle, 4>  outputs{};
        rg::GPUBufferEdgeHandle                 morph_ranges_access{};
        rg::GPUBufferEdgeHandle                 morph_deltas_access{};
        rg::GPUBufferEdgeHandle                 morph_weights_access{};
    };
    struct PaletteUpload {
        std::shared_ptr<const asset::SkinPose> pose;
        rg::GPUBufferEdgeHandle                access{};
    };

    std::pmr::vector<std::pair<BatchItem, Streams*>> pending;
    pending.reserve(items.size());
    for (const auto& item : items) {
        if (!item.vertices || !item.pose || item.vertices->Size() == 0) continue;
        auto [it, inserted] = m_Streams.try_emplace({item.vertices.get(), item.pose.get()});
        if (!inserted) continue;
        pending.emplace_back(item, &it->second);
    }
    if (pending.empty()) return;

    if (!m_Pipeline) {
        auto shader = gfx::Shader::Create(context.device, context.shader_compiler,
            {.name = "Skinning", .type = gfx::ShaderType::Compute, .entry = "main", .program = {.modules = {{.name = "skinning", .path = "engine://shaders/render/skinning.slang"}}}});
        if (!shader) throw std::runtime_error("Skinning shader compilation failed");
        m_Pipeline = gfx::ComputePipeline::Create(context.device, context.bindings, {.name = "Skinning"}, shader);
    }

    const auto storage_req = gfx::GPUBuffer::GetStorageViewRequirements(context.device);
    const auto arguments = graph.Create({
        .name   = "SkinArgumentsBatch",
        .size   = utils::align(sizeof(SkinArguments) * pending.size(), storage_req.size_alignment),
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
    });

    // Resolve palettes first (GPU palette passes must be built before the batch compute pass).
    std::pmr::vector<rg::GPUBufferHandle> palette_handles;
    std::pmr::vector<bool>                palette_needs_upload;
    palette_handles.reserve(pending.size());
    palette_needs_upload.reserve(pending.size());
    for (const auto& [item, streams] : pending) {
        const auto& pose = item.pose;
        const auto  count = item.vertices->Size();
        const auto& pose_mats = pose->shared_matrices ? *pose->shared_matrices : pose->matrices;
        if ((!pose->joint_worlds && pose_mats.empty()) || count > std::numeric_limits<std::uint32_t>::max())
            throw std::invalid_argument("Invalid GPU skin pose");
        item.vertices->Load(context);
        const bool has_morph = pose->blend_shapes && !pose->morph_weights.empty();
        if (has_morph) {
            if (pose->blend_shapes->VertexCount() != count || pose->morph_weights.size() != pose->blend_shapes->TargetCount())
                throw std::invalid_argument("Invalid GPU blend shape pose");
            const_cast<asset::BlendShapes&>(*pose->blend_shapes).Load(context);
        }
        if (pose->joint_worlds) {
            palette_handles.push_back(BuildPalette(graph, context, pose));
            palette_needs_upload.push_back(false);
        } else {
            const void* key = pose->shared_matrices ? static_cast<const void*>(pose->shared_matrices.get())
                                                    : static_cast<const void*>(pose.get());
            auto [pit, pinserted] = m_CpuPalettes.try_emplace(key);
            if (pinserted) {
                const auto joint_count = pose_mats.size();
                pit->second = graph.Create({
                    .name   = "SkinPalette",
                    .size   = joint_count * sizeof(math::mat4f),
                    .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
                });
            }
            palette_handles.push_back(pit->second);
            palette_needs_upload.push_back(pinserted);
        }
    }

    rg::ComputePassBuilder builder(graph);
    builder.SetName("GpuSkinningBatch");
    const auto arguments_access = builder.Read(
        arguments,
        {.element_size = sizeof(SkinArguments), .element_count = pending.size()});

    std::pmr::unordered_map<std::size_t, rg::GPUBufferEdgeHandle> palette_edges;
    std::pmr::vector<PaletteUpload>                               palette_uploads;
    std::pmr::vector<DispatchEntry>                               dispatches;
    dispatches.reserve(pending.size());

    constexpr std::array attributes{asset::VertexAttribute::Position, asset::VertexAttribute::Normal,
        asset::VertexAttribute::Tangent, asset::VertexAttribute::Bitangent};

    for (std::size_t idx = 0; idx < pending.size(); ++idx) {
        const auto& item     = pending[idx].first;
        auto&       streams  = *pending[idx].second;
        const auto& vertices = item.vertices;
        const auto& pose     = item.pose;
        const auto  count    = vertices->Size();
        const auto& pose_mats   = pose->shared_matrices ? *pose->shared_matrices : pose->matrices;
        const auto  joint_count = pose->joint_worlds ? pose->joint_worlds->size() : pose_mats.size();
        const bool  has_morph = pose->blend_shapes && !pose->morph_weights.empty();

        const auto palette_handle = palette_handles[idx];
        rg::GPUBufferEdgeHandle palette_access{};
        if (const auto found = palette_edges.find(palette_handle.index); found != palette_edges.end()) {
            palette_access = found->second;
        } else {
            palette_access = builder.Read(palette_handle, {.element_size = sizeof(math::mat4f), .element_count = joint_count});
            palette_edges.emplace(palette_handle.index, palette_access);
            if (palette_needs_upload[idx]) {
                palette_uploads.push_back({pose, palette_access});
            }
        }

        const auto read_attribute = [&](asset::VertexAttribute attribute, std::size_t stride) {
            const auto data = vertices->GetAttributeData(attribute);
            if (!data || !data->get().gpu_buffer) throw std::invalid_argument("Missing GPU skin attribute");
            return builder.Read(graph.Import(data->get().gpu_buffer), {.element_size = stride, .element_count = count});
        };

        DispatchEntry entry{
            .pose           = pose,
            .count          = count,
            .has_morph      = has_morph,
            .palette_access = palette_access,
            .indices        = read_attribute(asset::VertexAttribute::BlendIndex, 16),
            .weights        = read_attribute(asset::VertexAttribute::BlendWeight, 16),
        };
        if (has_morph) {
            const auto morph_weights_buf = graph.Create({
                .name   = "MorphWeights",
                .size   = utils::align(pose->morph_weights.size() * sizeof(float), storage_req.size_alignment),
                .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
            });
            entry.morph_ranges_access = builder.Read(graph.Import(pose->blend_shapes->RangesGpu()),
                {.element_size = sizeof(asset::BlendShapeVertexRange), .element_count = count});
            entry.morph_deltas_access = builder.Read(graph.Import(pose->blend_shapes->DeltasGpu()),
                {.element_size = sizeof(asset::BlendShapeDelta), .element_count = std::max<std::size_t>(1, pose->blend_shapes->Deltas().size())});
            entry.morph_weights_access = builder.Read(morph_weights_buf,
                {.element_size = sizeof(float), .element_count = pose->morph_weights.size()});
        }

        for (std::size_t i = 0; i < attributes.size(); ++i) {
            if (!vertices->GetAttributeData(attributes[i])) continue;
            entry.flags |= 1u << i;
            entry.inputs[i] = read_attribute(attributes[i], sizeof(math::vec3f));
            streams[attributes[i]] = graph.Create({
                .name   = "SkinnedStream",
                .size   = count * sizeof(math::vec3f),
                .usages = gfx::GPUBufferUsageFlags::StorageWrite | gfx::GPUBufferUsageFlags::Vertex | gfx::GPUBufferUsageFlags::CopySrc,
            });
            entry.outputs[i] = builder.Write(streams[attributes[i]], {.element_size = sizeof(math::vec3f), .element_count = count});
        }
        dispatches.emplace_back(std::move(entry));
    }

    builder.SetExecutor([pipeline = m_Pipeline, arguments_access,
                         uploads = std::move(palette_uploads),
                         entries = std::move(dispatches)]
                        (const rg::RenderGraph&, const rg::ComputePassNode& pass) {
        for (const auto& up : uploads) {
            const auto& mats   = up.pose->shared_matrices ? *up.pose->shared_matrices : up.pose->matrices;
            auto        mapped = pass.Resolve(up.access).GetMappedSpan<math::mat4f>();
            std::memcpy(mapped.data(), mats.data(), mats.size() * sizeof(math::mat4f));
        }
        {
            auto mapped_args = pass.Resolve(arguments_access).GetMappedSpan<SkinArguments>();
            for (std::size_t idx = 0; idx < entries.size(); ++idx) {
                const auto& e = entries[idx];
                SkinArguments data{
                    .indices            = pass.Resolve(e.indices).GetBindlessHandle(),
                    .weights            = pass.Resolve(e.weights).GetBindlessHandle(),
                    .palette            = pass.Resolve(e.palette_access).GetBindlessHandle(),
                    .count              = static_cast<std::uint32_t>(e.count),
                    .attributes         = e.flags,
                    .morph_target_count = e.has_morph ? static_cast<std::uint32_t>(e.pose->morph_weights.size()) : 0u,
                };
                if (e.has_morph) {
                    auto mapped_w = pass.Resolve(e.morph_weights_access).GetMappedSpan<float>();
                    std::memcpy(mapped_w.data(), e.pose->morph_weights.data(), e.pose->morph_weights.size() * sizeof(float));
                    data.morph_ranges  = pass.Resolve(e.morph_ranges_access).GetBindlessHandle();
                    data.morph_deltas  = pass.Resolve(e.morph_deltas_access).GetBindlessHandle();
                    data.morph_weights = pass.Resolve(e.morph_weights_access).GetBindlessHandle();
                }
                for (std::size_t i = 0; i < e.inputs.size(); ++i) {
                    if (!(e.flags & (1u << i))) continue;
                    data.inputs[i]  = pass.Resolve(e.inputs[i]).GetBindlessHandle();
                    data.outputs[i] = pass.Resolve(e.outputs[i]).GetBindlessHandle();
                }
                mapped_args[idx] = data;
            }
        }
        auto&      cmd         = pass.GetCmd();
        const auto args_handle = pass.Resolve(arguments_access).GetBindlessHandle();
        cmd.SetPipeline(*pipeline);
        for (std::size_t idx = 0; idx < entries.size(); ++idx) {
            cmd.PushBindlessMetaInfo({
                .handle        = args_handle,
                .record_index  = static_cast<std::uint32_t>(idx),
                .record_stride = sizeof(SkinArguments),
            });
            cmd.Dispatch({static_cast<std::uint32_t>((entries[idx].count + 63) / 64), 1, 1});
        }
    });
    builder.Finish();
}

auto GpuSkinning::Build(rg::RenderGraph& graph, const asset::ResourceLoadContext& context,
                       const std::shared_ptr<asset::VertexArray>& vertices,
                       const std::shared_ptr<const asset::SkinPose>& pose) -> const Streams& {
    ZoneScopedNS("GpuSkin.BuildDeformationPass", 0);
    auto [it, inserted] = m_Streams.try_emplace({vertices.get(), pose.get()});
    if (!inserted) return it->second;
    auto& streams = it->second;
    if (!pose || vertices->Size() == 0) return streams;
    const auto& pose_mats = pose->shared_matrices ? *pose->shared_matrices : pose->matrices;
    if ((!pose->joint_worlds && pose_mats.empty()) || vertices->Size() > std::numeric_limits<std::uint32_t>::max())
        throw std::invalid_argument("Invalid GPU skin pose");
    if (!m_Pipeline) {
        auto shader = gfx::Shader::Create(context.device, context.shader_compiler,
            {.name = "Skinning", .type = gfx::ShaderType::Compute, .entry = "main", .program = {.modules = {{.name = "skinning", .path = "engine://shaders/render/skinning.slang"}}}});
        if (!shader) throw std::runtime_error("Skinning shader compilation failed");
        m_Pipeline = gfx::ComputePipeline::Create(context.device, context.bindings, {.name = "Skinning"}, shader);
    }
    vertices->Load(context);
    const auto count = vertices->Size();
    const auto joint_count = pose->joint_worlds ? pose->joint_worlds->size() : pose_mats.size();
    const bool has_morph = pose->blend_shapes && !pose->morph_weights.empty();
    if (has_morph) {
        if (pose->blend_shapes->VertexCount() != count || pose->morph_weights.size() != pose->blend_shapes->TargetCount())
            throw std::invalid_argument("Invalid GPU blend shape pose");
        const_cast<asset::BlendShapes&>(*pose->blend_shapes).Load(context);
    }
    auto palette = pose->joint_worlds ? BuildPalette(graph, context, pose) :
        graph.Create({.name = "SkinPalette", .size = joint_count * sizeof(math::mat4f),
            .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite});
    auto arguments = graph.Create({.name = "SkinArguments", .size = sizeof(SkinArguments),
        .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite});
    rg::GPUBufferHandle morph_weights_buf;
    if (has_morph) {
        morph_weights_buf = graph.Create({
            .name   = "MorphWeights",
            .size   = utils::align(pose->morph_weights.size() * sizeof(float), gfx::GPUBuffer::GetStorageViewRequirements(context.device).size_alignment),
            .usages = gfx::GPUBufferUsageFlags::StorageRead | gfx::GPUBufferUsageFlags::MapWrite,
        });
    }
    rg::ComputePassBuilder builder(graph);
    builder.SetName(std::format("GpuSkinning-{}", arguments.index));
    const auto palette_access = builder.Read(palette, {.element_size = sizeof(math::mat4f), .element_count = joint_count});
    const auto arguments_access = builder.Read(arguments, {.element_size = sizeof(SkinArguments), .element_count = 1});
    rg::GPUBufferEdgeHandle morph_ranges_access{}, morph_deltas_access{}, morph_weights_access{};
    if (has_morph) {
        morph_ranges_access = builder.Read(graph.Import(pose->blend_shapes->RangesGpu()),
            {.element_size = sizeof(asset::BlendShapeVertexRange), .element_count = count});
        morph_deltas_access = builder.Read(graph.Import(pose->blend_shapes->DeltasGpu()),
            {.element_size = sizeof(asset::BlendShapeDelta), .element_count = std::max<std::size_t>(1, pose->blend_shapes->Deltas().size())});
        morph_weights_access = builder.Read(morph_weights_buf,
            {.element_size = sizeof(float), .element_count = pose->morph_weights.size()});
    }
    const auto read_attribute = [&](asset::VertexAttribute attribute, std::size_t stride) {
        const auto data = vertices->GetAttributeData(attribute);
        if (!data || !data->get().gpu_buffer) throw std::invalid_argument("Missing GPU skin attribute");
        return builder.Read(graph.Import(data->get().gpu_buffer), {.element_size = stride, .element_count = count});
    };
    const auto indices = read_attribute(asset::VertexAttribute::BlendIndex, 16);
    const auto weights = read_attribute(asset::VertexAttribute::BlendWeight, 16);
    std::array<rg::GPUBufferEdgeHandle, 4> inputs{}, outputs{};
    constexpr std::array attributes{asset::VertexAttribute::Position, asset::VertexAttribute::Normal,
        asset::VertexAttribute::Tangent, asset::VertexAttribute::Bitangent};
    std::uint32_t flags = 0;
    for (std::size_t i = 0; i < attributes.size(); ++i) {
        if (!vertices->GetAttributeData(attributes[i])) continue;
        flags |= 1u << i;
        inputs[i] = read_attribute(attributes[i], sizeof(math::vec3f));
        streams[attributes[i]] = graph.Create({.name = "SkinnedStream", .size = count * sizeof(math::vec3f),
            .usages = gfx::GPUBufferUsageFlags::StorageWrite | gfx::GPUBufferUsageFlags::Vertex | gfx::GPUBufferUsageFlags::CopySrc});
        outputs[i] = builder.Write(streams[attributes[i]], {.element_size = sizeof(math::vec3f), .element_count = count});
    }
    builder.SetExecutor([pose, pipeline = m_Pipeline, palette_access, arguments_access, indices, weights, inputs, outputs,
                         flags, count, has_morph, morph_ranges_access, morph_deltas_access, morph_weights_access]
                        (const rg::RenderGraph&, const rg::ComputePassNode& pass) {
        if (!pose->joint_worlds) {
            const auto& mats   = pose->shared_matrices ? *pose->shared_matrices : pose->matrices;
            auto        mapped = pass.Resolve(palette_access).GetMappedSpan<math::mat4f>();
            std::memcpy(mapped.data(), mats.data(), mats.size() * sizeof(math::mat4f));
        }
        SkinArguments data{.indices = pass.Resolve(indices).GetBindlessHandle(),
            .weights = pass.Resolve(weights).GetBindlessHandle(), .palette = pass.Resolve(palette_access).GetBindlessHandle(),
            .count = static_cast<std::uint32_t>(count), .attributes = flags,
            .morph_target_count = has_morph ? static_cast<std::uint32_t>(pose->morph_weights.size()) : 0u};
        if (has_morph) {
            auto mapped = pass.Resolve(morph_weights_access).GetMappedSpan<float>();
            for (std::size_t i = 0; i < pose->morph_weights.size(); ++i) mapped[i] = pose->morph_weights[i];
            data.morph_ranges  = pass.Resolve(morph_ranges_access).GetBindlessHandle();
            data.morph_deltas  = pass.Resolve(morph_deltas_access).GetBindlessHandle();
            data.morph_weights = pass.Resolve(morph_weights_access).GetBindlessHandle();
        }
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            if (!(flags & (1u << i))) continue;
            data.inputs[i] = pass.Resolve(inputs[i]).GetBindlessHandle();
            data.outputs[i] = pass.Resolve(outputs[i]).GetBindlessHandle();
        }
        { auto mapped = pass.Resolve(arguments_access).GetMappedSpan<SkinArguments>(); mapped[0] = data; }
        auto& cmd = pass.GetCmd();
        cmd.SetPipeline(*pipeline);
        cmd.PushBindlessMetaInfo({.handle = pass.Resolve(arguments_access).GetBindlessHandle()});
        cmd.Dispatch({static_cast<std::uint32_t>((count + 63) / 64), 1, 1});
    });
    builder.Finish();
    return streams;
}
}
