export module editor:cook;
import engine;
import :pipeline;
import interop.magic_enum;

export namespace hitagi {

enum struct MaterialSourceType : std::uint8_t {
    Builtin,
    Imported,
    MDL,
    JSON,
    Generated,
    Unknown,
};

struct MaterialSourceParameter {
    std::pmr::string name;
    std::pmr::string value;

    inline bool operator==(const MaterialSourceParameter&) const noexcept = default;
};

struct MaterialSourceInfo {
    MaterialSourceType                        type = MaterialSourceType::Unknown;
    std::filesystem::path                     source_asset;
    std::string                               source_material_path;
    std::string                               source_shader_id;
    std::pmr::vector<std::filesystem::path>   source_texture_paths;
    std::pmr::vector<MaterialSourceParameter> source_parameters;
    std::pmr::vector<std::string>             unsupported_inputs;
    std::pmr::vector<std::string>             unsupported_nodes;

    inline bool operator==(const MaterialSourceInfo&) const noexcept = default;
};

struct EditorMaterial {
    std::shared_ptr<asset::Material> material;
    MaterialSourceInfo               source_info;
};

class EditorCookContext {
public:
    void Clear() noexcept;
    void SetMaterialSourceInfo(const std::shared_ptr<asset::Material>& material, MaterialSourceInfo source_info);
    auto FindMaterialSourceInfo(const asset::Material& material) const noexcept -> const MaterialSourceInfo*;
    auto MakeEditorMaterial(const std::shared_ptr<asset::Material>& material) const -> EditorMaterial;

private:
    std::pmr::unordered_map<const asset::Material*, MaterialSourceInfo> m_MaterialSourceInfo;
};

// Initial rejects nonzero player times. Current explicitly captures the supplied
// local TRS/player state as load-time defaults; neither mode runs simulation.
enum class SceneCookState { Initial,
                            Current };

struct CookedExtensionInput {
    std::string                        type_id;
    std::uint32_t                      version      = 1;
    std::uint32_t                      flags        = asset::kCookedExtensionOptional;
    asset::ExtensionTargetKind         target_kind  = asset::ExtensionTargetKind::Asset;
    std::uint32_t                      target_index = asset::kCookedInvalidIndex;
    std::vector<std::filesystem::path> external_refs;
    std::vector<std::byte>             payload;
};

struct CookedSceneIndexMap {
    const std::unordered_map<ecs::Entity, std::uint32_t>&        nodes;
    std::span<const std::shared_ptr<asset::Mesh>>                meshes;
    std::span<const std::shared_ptr<asset::Material>>            materials;
    std::span<const std::shared_ptr<const asset::Skin>>          skins;
    std::span<const std::shared_ptr<const asset::AnimationClip>> clips;

    auto NodeIndex(ecs::Entity entity) const -> std::uint32_t {
        const auto iter = nodes.find(entity);
        if (iter == nodes.end()) throw std::out_of_range("Entity is not part of the cooked scene.");
        return iter->second;
    }

    auto MeshIndex(const std::shared_ptr<asset::Mesh>& mesh) const -> std::uint32_t {
        const auto iter = std::ranges::find(meshes, mesh);
        if (iter == meshes.end()) throw std::out_of_range("Mesh is not part of the cooked scene.");
        return static_cast<std::uint32_t>(iter - meshes.begin());
    }

    auto MaterialIndex(const std::shared_ptr<asset::Material>& material) const -> std::uint32_t {
        const auto iter = std::ranges::find(materials, material);
        if (iter == materials.end()) throw std::out_of_range("Material is not part of the cooked scene.");
        return static_cast<std::uint32_t>(iter - materials.begin());
    }

    auto SkinIndex(const std::shared_ptr<const asset::Skin>& skin) const -> std::uint32_t {
        const auto iter = std::ranges::find(skins, skin);
        if (iter == skins.end()) throw std::out_of_range("Skin is not part of the cooked scene.");
        return static_cast<std::uint32_t>(iter - skins.begin());
    }

    auto ClipIndex(const std::shared_ptr<const asset::AnimationClip>& clip) const -> std::uint32_t {
        const auto iter = std::ranges::find(clips, clip);
        if (iter == clips.end()) throw std::out_of_range("AnimationClip is not part of the cooked scene.");
        return static_cast<std::uint32_t>(iter - clips.begin());
    }
};

using EditorSceneExtensionCooker =
    std::function<void(const asset::Scene&, const CookedSceneIndexMap&, std::vector<CookedExtensionInput>&)>;

struct EditorCookOptions {
    std::filesystem::path                   asset_root_path;
    const EditorCookContext*                context                        = nullptr;
    SceneCookState                          scene_state                    = SceneCookState::Initial;
    bool                                    weld_vertices                  = false;
    bool                                    preserve_unconsumed_extensions = true;
    std::vector<CookedExtensionInput>       extensions;
    std::vector<EditorSceneExtensionCooker> scene_extension_cookers;
};

// HTGC binary writers, the cooked output consumed by the runtime (see docs/assets/cooked_binary_format.md).
auto CookEditorMaterial(const EditorMaterial& material, const EditorCookOptions& options = {}) -> core::Buffer;
auto CookEditorScene(asset::Scene& scene, EditorCookOptions options = {}) -> core::Buffer;
auto CookEditorMotion(const asset::MotionDefinition& motion, const EditorCookOptions& options = {}) -> core::Buffer;
auto SliceAnimationClip(const asset::AnimationClip& source, double start, double end, std::string_view name) -> std::shared_ptr<asset::AnimationClip>;

}  // namespace hitagi

// Non-exported helpers below have module linkage: internal to the editor
// module, invisible to importers.
namespace hitagi {

using namespace math;

auto SliceAnimationClip(const asset::AnimationClip& source, double start, double end, std::string_view name) -> std::shared_ptr<asset::AnimationClip> {
    if (!std::isfinite(start) || !std::isfinite(end) || start < 0 || end <= start || end > source.GetDuration())
        throw std::invalid_argument("Invalid animation clip range");
    std::vector<asset::AnimationTrack> tracks;
    for (const auto& track : source.GetTracks()) {
        const auto            first = asset::SampleAnimationTrack(track, start, {});
        const auto            last  = asset::SampleAnimationTrack(track, end, {});
        asset::AnimationTrack sliced{.target = track.target};
        const auto            copy = [&](const auto& input, auto& output, const auto& a, const auto& b) {
            if (input.keys.empty()) return;
            output.interpolation = input.interpolation;
            output.keys.push_back({0, a});
            for (const auto& key : input.keys)
                if (key.time > start && key.time < end) output.keys.push_back({key.time - start, key.value});
            output.keys.push_back({end - start, b});
        };
        copy(track.positions, sliced.positions, first.position, last.position);
        copy(track.rotations, sliced.rotations, first.rotation, last.rotation);
        copy(track.scales, sliced.scales, first.scaling, last.scaling);
        tracks.push_back(std::move(sliced));
    }
    return std::make_shared<asset::AnimationClip>(end - start, std::move(tracks), name);
}

auto CookedPath(const std::filesystem::path& path, const std::filesystem::path& root) -> std::string {
    if (path.empty()) return {};
    if (root.empty() || core::IOService::HasMountScheme(path)) return path.generic_string();

    std::error_code error;
    const auto      absolute_path = std::filesystem::absolute(path, error).lexically_normal();
    if (error) return path.generic_string();
    const auto absolute_root = std::filesystem::absolute(root, error).lexically_normal();
    if (error) return path.generic_string();

    const auto relative_path = std::filesystem::relative(absolute_path, absolute_root, error);
    if (!error && !relative_path.empty() && *relative_path.begin() != std::filesystem::path("..")) {
        if (relative_path == ".") return {};
        return relative_path.generic_string();
    }
    return path.generic_string();
}

auto ParameterTypeName(const asset::MaterialParameterValue& value) -> std::string {
    return std::visit(
        utils::Overloaded{
            [](const float&) { return std::string("Float"); },
            [](const std::int32_t&) { return std::string("Int32"); },
            [](const std::uint32_t&) { return std::string("UInt32"); },
            [](const vec2i&) { return std::string("Vec2i"); },
            [](const vec2u&) { return std::string("Vec2u"); },
            [](const vec2f&) { return std::string("Vec2f"); },
            [](const vec3i&) { return std::string("Vec3i"); },
            [](const vec3u&) { return std::string("Vec3u"); },
            [](const vec3f&) { return std::string("Vec3f"); },
            [](const vec4i&) { return std::string("Vec4i"); },
            [](const vec4u&) { return std::string("Vec4u"); },
            [](const vec4f&) { return std::string("Vec4f"); },
            [](const Color&) { return std::string("Color"); },
            [](const mat4f&) { return std::string("Mat4f"); },
            [](const std::shared_ptr<asset::Texture>&) { return std::string("Texture2D"); },
        },
        value);
}

auto EntityName(ecs::Entity entity) -> std::string {
    if (entity && entity.Has<asset::MetaInfo>()) return std::string(entity.Get<asset::MetaInfo>().name);
    return entity ? std::format("Entity {}", entity.GetId()) : std::string{};
}

struct SceneCookAssets {
    std::pmr::vector<std::shared_ptr<asset::Mesh>>     meshes;
    std::pmr::vector<std::shared_ptr<asset::Material>> materials;
};

// --- HTGC binary writer -------------------------------------------------------

class StringTableBuilder {
public:
    auto Add(std::string_view value) -> asset::StringRef {
        if (value.empty()) return {};
        if (const auto iter = m_Lookup.find(value); iter != m_Lookup.end()) return iter->second;
        const asset::StringRef ref{
            .offset = static_cast<std::uint32_t>(m_Data.size()),
            .length = static_cast<std::uint32_t>(value.size()),
        };
        m_Data.append(value);
        m_Lookup.emplace(std::pmr::string(value), ref);
        return ref;
    }

    auto Data() const noexcept -> std::span<const std::byte> {
        return std::as_bytes(std::span{m_Data.data(), m_Data.size()});
    }

private:
    std::pmr::string                                               m_Data;
    std::pmr::map<std::pmr::string, asset::StringRef, std::less<>> m_Lookup;
};

class SectionBuilder {
public:
    void Align(std::size_t alignment) {
        m_Data.resize((m_Data.size() + alignment - 1) / alignment * alignment);
    }

    template <asset::CookedRecord T>
    auto Append(const T& record) -> std::uint64_t {
        Align(asset::kCookedRecordAlignment);
        const auto offset = m_Data.size();
        AppendRaw(&record, sizeof(T));
        return offset;
    }

    template <asset::CookedRecord T>
    auto AppendArray(std::span<const T> records) -> asset::ArrayRef {
        Align(asset::kCookedRecordAlignment);
        const asset::ArrayRef ref{.offset = m_Data.size(), .count = records.size()};
        AppendRaw(records.data(), records.size_bytes());
        return ref;
    }

    auto AppendBytes(std::span<const std::byte> bytes, std::size_t alignment) -> asset::BufferView {
        Align(alignment);
        const asset::BufferView view{.offset = m_Data.size(), .size = bytes.size()};
        AppendRaw(bytes.data(), bytes.size());
        return view;
    }

    auto Data() const noexcept -> std::span<const std::byte> { return m_Data; }

private:
    void AppendRaw(const void* data, std::size_t size) {
        if (size == 0) return;
        const auto offset = m_Data.size();
        m_Data.resize(offset + size);
        std::memcpy(m_Data.data() + offset, data, size);
    }

    std::pmr::vector<std::byte> m_Data;
};

auto BuildExtensionRecords(
    SectionBuilder&                        meta,
    StringTableBuilder&                    strings,
    SectionBuilder&                        blob,
    asset::CookedAssetType                 asset_type,
    std::span<const CookedExtensionInput>  inputs,
    const asset::CookedExtensionStore*     unconsumed,
    const EditorCookOptions&               options,
    std::uint64_t                          node_count,
    std::uint64_t                          mesh_count,
    std::uint64_t                          material_count,
    std::uint64_t                          skin_count,
    std::uint64_t                          clip_count) -> asset::ArrayRef {
    std::vector<asset::ExtensionRecord> records;
    const auto append_one = [&](std::string_view type_id, std::uint32_t version, std::uint32_t flags,
                                asset::ExtensionTargetKind target_kind, std::uint32_t target_index,
                                std::span<const std::filesystem::path> ext_refs,
                                std::span<const std::byte> payload) {
        if (type_id.empty()) {
            throw std::invalid_argument("HTGC extension type_id cannot be empty.");
        }
        if ((flags & ~asset::kCookedExtensionRequired) != 0u) {
            throw std::invalid_argument(std::format("HTGC extension '{}' has unknown flags.", type_id));
        }
        asset::ValidateExtensionTarget(
            asset_type, target_kind, target_index,
            node_count, mesh_count, material_count, skin_count, clip_count);

        std::vector<asset::StringRef> ref_strings;
        ref_strings.reserve(ext_refs.size());
        for (const auto& path : ext_refs) {
            const auto normalized = CookedPath(path, options.asset_root_path);
            if (!normalized.empty()) ref_strings.push_back(strings.Add(normalized));
        }

        records.push_back({
            .type_id       = strings.Add(type_id),
            .version       = version,
            .flags         = flags,
            .target_kind   = target_kind,
            .target_index  = target_index,
            .external_refs = meta.AppendArray(std::span<const asset::StringRef>{ref_strings}),
            .payload       = blob.AppendBytes(payload, asset::kCookedBlobAlignment),
        });
    };

    if (options.preserve_unconsumed_extensions && unconsumed && !unconsumed->Empty()) {
        for (const auto& ext : unconsumed->All()) {
            append_one(ext.type_id, ext.version, ext.flags, ext.target_kind, ext.target_index,
                       ext.external_refs, ext.payload.Span<const std::byte>());
        }
    }
    for (const auto& ext : inputs) {
        append_one(ext.type_id, ext.version, ext.flags, ext.target_kind, ext.target_index,
                   ext.external_refs, ext.payload);
    }

    return meta.AppendArray(std::span<const asset::ExtensionRecord>{records});
}

auto AssembleCookedFile(
    asset::CookedAssetType    asset_type,
    std::uint64_t             root_offset,
    asset::ArrayRef           extensions,
    const SectionBuilder&     meta,
    const StringTableBuilder& strings,
    const SectionBuilder&     blob) -> core::Buffer {
    constexpr auto align_up = [](std::uint64_t value, std::uint64_t alignment) {
        return (value + alignment - 1) / alignment * alignment;
    };

    const std::uint64_t meta_offset    = sizeof(asset::CookedFileHeader);
    const std::uint64_t strings_offset = meta_offset + meta.Data().size();
    const std::uint64_t blob_offset    = align_up(strings_offset + strings.Data().size(), asset::kCookedBlobAlignment);

    const asset::CookedFileHeader header{
        .magic       = asset::kCookedMagic,
        .version     = asset::kCookedVersion,
        .asset_type  = asset_type,
        .meta        = {.offset = meta_offset, .size = meta.Data().size()},
        .strings     = {.offset = strings_offset, .size = strings.Data().size()},
        .blob        = {.offset = blob_offset, .size = blob.Data().size()},
        .root_offset = root_offset,
        .extensions  = extensions,
    };

    core::Buffer buffer(blob_offset + blob.Data().size());
    std::ranges::fill(buffer.Span<std::byte>(), std::byte{});
    const auto write = [&](std::uint64_t offset, const void* data, std::size_t size) {
        if (size != 0) std::memcpy(buffer.GetData() + offset, data, size);
    };
    write(0, &header, sizeof(header));
    write(meta_offset, meta.Data().data(), meta.Data().size());
    write(strings_offset, strings.Data().data(), strings.Data().size());
    write(blob_offset, blob.Data().data(), blob.Data().size());
    return buffer;
}

auto BuildParameterRecord(StringTableBuilder& strings, const asset::MaterialParameter& parameter, const EditorCookOptions& options) -> asset::ParameterRecord {
    asset::ParameterRecord record{
        .name = strings.Add(parameter.name),
        .type = strings.Add(ParameterTypeName(parameter.value)),
    };
    std::visit(
        utils::Overloaded{
            [&](const std::shared_ptr<asset::Texture>& texture) {
                if (!texture) {
                    record.flags |= asset::kCookedParameterNullTexture;
                    return;
                }
                if (texture->GetPath().empty()) {
                    throw std::invalid_argument(std::format(
                        "Texture parameter/default '{}' must be exported before cook", parameter.name));
                }
                record.texture_name = strings.Add(texture->GetName());
                record.texture_path = strings.Add(CookedPath(texture->GetPath(), options.asset_root_path));
            },
            [&](const auto& value) {
                static_assert(sizeof(value) <= asset::kCookedParameterPayloadSize);
                std::memcpy(record.payload.data(), std::addressof(value), sizeof(value));
            },
        },
        parameter.value);
    return record;
}

auto BuildShaderRecord(SectionBuilder& meta, StringTableBuilder& strings, const gfx::ShaderDesc& shader, const EditorCookOptions& options) -> asset::ShaderRecord {
    std::vector<asset::ShaderModuleRecord> modules;
    for (const auto& module : shader.program.modules) modules.push_back({
        .name   = strings.Add(module.name),
        .path   = strings.Add(CookedPath(module.path, options.asset_root_path)),
        .source = strings.Add(module.source_code),
    });
    std::vector<asset::StringRef> types;
    for (const auto& type : shader.specialization_types) types.emplace_back(strings.Add(type));
    return {
        .name                 = strings.Add(shader.name),
        .type                 = strings.Add(magic_enum::enum_name(shader.type)),
        .entry                = strings.Add(shader.entry),
        .modules              = meta.AppendArray(std::span<const asset::ShaderModuleRecord>{modules}),
        .specialization_types = meta.AppendArray(std::span<const asset::StringRef>{types}),
    };
}

auto BuildPipelineRecord(SectionBuilder& meta, StringTableBuilder& strings, const gfx::RenderPipelineDesc& pipeline) -> asset::PipelineRecord {
    std::vector<asset::VertexInputRecord> layout;
    for (const auto& attribute : pipeline.vertex_input_layout) layout.push_back({
        .semantic     = strings.Add(attribute.semantic),
        .format       = strings.Add(magic_enum::enum_name(attribute.format)),
        .binding      = attribute.binding,
        .location     = attribute.location,
        .offset       = attribute.offset,
        .stride       = attribute.stride,
        .per_instance = attribute.per_instance ? 1u : 0u,
    });
    return {
        .name                     = strings.Add(pipeline.name),
        .primitive                = strings.Add(magic_enum::enum_name(pipeline.assembly_state.primitive)),
        .cull_mode                = strings.Add(magic_enum::enum_name(pipeline.rasterization_state.cull_mode)),
        .depth_compare            = strings.Add(magic_enum::enum_name(pipeline.depth_stencil_state.depth_compare_op)),
        .render_format            = strings.Add(magic_enum::enum_name(pipeline.render_format)),
        .depth_stencil_format     = strings.Add(magic_enum::enum_name(pipeline.depth_stencil_format)),
        .vertex_input_layout      = meta.AppendArray(std::span<const asset::VertexInputRecord>{layout}),
        .front_counter_clockwise  = pipeline.rasterization_state.front_counter_clockwise ? 1u : 0u,
        .depth_test               = pipeline.depth_stencil_state.depth_test_enable ? 1u : 0u,
        .depth_write              = pipeline.depth_stencil_state.depth_write_enable ? 1u : 0u,
        .restart_enable           = pipeline.assembly_state.restart_enable ? 1u : 0u,
        .fill_mode                = strings.Add(magic_enum::enum_name(pipeline.rasterization_state.fill_mode)),
        .depth_clamp_enable       = pipeline.rasterization_state.depth_clamp_enable ? 1u : 0u,
        .depth_bias_enable        = pipeline.rasterization_state.depth_bias_enable ? 1u : 0u,
        .depth_bias               = pipeline.rasterization_state.depth_bias,
        .depth_bias_clamp         = pipeline.rasterization_state.depth_bias_clamp,
        .depth_bias_slope_factor  = pipeline.rasterization_state.depth_bias_slope_factor,
        .stencil_test_enable      = pipeline.depth_stencil_state.stencil_test_enable ? 1u : 0u,
        .front_fail_op            = strings.Add(magic_enum::enum_name(pipeline.depth_stencil_state.front.fail_op)),
        .front_pass_op            = strings.Add(magic_enum::enum_name(pipeline.depth_stencil_state.front.pass_op)),
        .front_depth_fail_op      = strings.Add(magic_enum::enum_name(pipeline.depth_stencil_state.front.depth_fail_op)),
        .front_compare_op         = strings.Add(magic_enum::enum_name(pipeline.depth_stencil_state.front.compare_op)),
        .front_compare_mask       = pipeline.depth_stencil_state.front.compare_mask,
        .front_write_mask         = pipeline.depth_stencil_state.front.write_mask,
        .front_reference          = pipeline.depth_stencil_state.front.reference,
        .back_fail_op             = strings.Add(magic_enum::enum_name(pipeline.depth_stencil_state.back.fail_op)),
        .back_pass_op             = strings.Add(magic_enum::enum_name(pipeline.depth_stencil_state.back.pass_op)),
        .back_depth_fail_op       = strings.Add(magic_enum::enum_name(pipeline.depth_stencil_state.back.depth_fail_op)),
        .back_compare_op          = strings.Add(magic_enum::enum_name(pipeline.depth_stencil_state.back.compare_op)),
        .back_compare_mask        = pipeline.depth_stencil_state.back.compare_mask,
        .back_write_mask          = pipeline.depth_stencil_state.back.write_mask,
        .back_reference           = pipeline.depth_stencil_state.back.reference,
        .depth_bounds_test_enable = pipeline.depth_stencil_state.depth_bounds_test_enable ? 1u : 0u,
        .depth_bounds             = pipeline.depth_stencil_state.depth_bounds,
        .blend_enable             = pipeline.blend_state.blend_enable ? 1u : 0u,
        .src_color_blend_factor   = strings.Add(magic_enum::enum_name(pipeline.blend_state.src_color_blend_factor)),
        .dst_color_blend_factor   = strings.Add(magic_enum::enum_name(pipeline.blend_state.dst_color_blend_factor)),
        .color_blend_op           = strings.Add(magic_enum::enum_name(pipeline.blend_state.color_blend_op)),
        .src_alpha_blend_factor   = strings.Add(magic_enum::enum_name(pipeline.blend_state.src_alpha_blend_factor)),
        .dst_alpha_blend_factor   = strings.Add(magic_enum::enum_name(pipeline.blend_state.dst_alpha_blend_factor)),
        .alpha_blend_op           = strings.Add(magic_enum::enum_name(pipeline.blend_state.alpha_blend_op)),
        .blend_constants          = pipeline.blend_state.blend_constants,
        .color_write_mask         = static_cast<std::uint32_t>(pipeline.blend_state.color_write_mask),
        .logic_operation_enable   = pipeline.blend_state.logic_operation_enable ? 1u : 0u,
        .logic_op                 = strings.Add(magic_enum::enum_name(pipeline.blend_state.logic_op)),
    };
}

auto BuildPassRecord(SectionBuilder& meta, StringTableBuilder& strings, const asset::MaterialPass& pass, const EditorCookOptions& options) -> asset::PassRecord {
    std::pmr::vector<asset::ShaderRecord> shaders;
    if (pass.pipeline) {
        for (const auto& shader : pass.pipeline->GetShaders()) {
            if (shader) shaders.emplace_back(BuildShaderRecord(meta, strings, shader->GetDesc(), options));
        }
    }

    const auto bindings = pass.bindings |
                          std::views::transform([&](const auto& binding) { return BuildParameterRecord(strings, {.name = binding.name, .value = binding.default_value}, options); }) |
                          std::ranges::to<std::pmr::vector<asset::ParameterRecord>>();

    return {
        .contract     = strings.Add(pass.pass_contract),
        .has_pipeline = pass.pipeline ? 1u : 0u,
        .shaders      = meta.AppendArray(std::span<const asset::ShaderRecord>{shaders}),
        .bindings     = meta.AppendArray(std::span<const asset::ParameterRecord>{bindings}),
        .pipeline     = pass.pipeline ? BuildPipelineRecord(meta, strings, CompilePipelineLayout(pass.pipeline->GetDesc(), pass.pipeline->GetShaders())) : asset::PipelineRecord{},
    };
}

auto BuildMaterialRecord(SectionBuilder& meta, StringTableBuilder& strings, const asset::Material& material, const EditorCookOptions& options) -> asset::MaterialRecord {
    const auto errors = material.ValidateBindings();
    if (!errors.empty()) {
        std::string message = "Material cook validation failed:";
        for (const auto& error : errors) message += std::format("\n{}", error);
        throw std::invalid_argument(message);
    }
    const auto parameters = material.GetParameters() |
                            std::views::transform([&](const auto& parameter) { return BuildParameterRecord(strings, parameter, options); }) |
                            std::ranges::to<std::pmr::vector<asset::ParameterRecord>>();

    const auto passes = material.GetPasses() |
                        std::views::transform([&](const auto& pass) { return BuildPassRecord(meta, strings, pass, options); }) |
                        std::ranges::to<std::pmr::vector<asset::PassRecord>>();

    return {
        .name       = strings.Add(material.GetName()),
        .parameters = meta.AppendArray(std::span<const asset::ParameterRecord>{parameters}),
        .passes     = meta.AppendArray(std::span<const asset::PassRecord>{passes}),
    };
}

auto BuildMeshRecord(
    SectionBuilder&                                   meta,
    StringTableBuilder&                               strings,
    SectionBuilder&                                   blob,
    const asset::Mesh&                                mesh,
    std::span<const std::shared_ptr<asset::Material>> materials,
    bool                                              weld_vertices = false) -> asset::MeshRecord {
    const bool can_weld =
        weld_vertices && mesh.vertices && mesh.indices && mesh.vertices->Size() > 0 && mesh.indices->Size() > 0 &&
        std::ranges::all_of(mesh.sub_meshes, [](const asset::Mesh::SubMesh& sm) { return sm.vertex_offset == 0; });

    std::pmr::vector<asset::VertexAttributeRecord> attributes;
    auto              index_type   = asset::IndexType::UINT16;
    std::uint64_t     index_count  = 0;
    asset::BufferView index_view{};
    std::uint64_t     vertex_count = mesh.vertices ? mesh.vertices->Size() : 0;

    asset::ArrayRef   blend_shape_names{};
    asset::BufferView blend_shape_ranges{};
    asset::BufferView blend_shape_deltas{};

    if (can_weld) {
        struct RawAttrView {
            asset::VertexAttribute attr;
            const std::byte*       base   = nullptr;
            std::size_t            stride = 0;
        };
        std::vector<RawAttrView> raw_attrs;
        magic_enum::enum_for_each<asset::VertexAttribute>([&](auto attr) {
            constexpr asset::VertexAttribute Attr = attr;
            const auto                       data = std::as_const(*mesh.vertices).Span<Attr>();
            if (data.empty()) return;
            raw_attrs.push_back({
                .attr   = Attr,
                .base   = reinterpret_cast<const std::byte*>(data.data()),
                .stride = sizeof(asset::VertexDataType<Attr>),
            });
        });

        const bool has_bs = mesh.blend_shapes && mesh.blend_shapes->TargetCount() > 0 &&
                            mesh.blend_shapes->Ranges().size() == mesh.vertices->Size();
        const auto bs_ranges = has_bs ? mesh.blend_shapes->Ranges() : std::span<const asset::BlendShapeVertexRange>{};
        const auto bs_deltas = has_bs ? mesh.blend_shapes->Deltas() : std::span<const asset::BlendShapeDelta>{};

        const std::size_t orig_vcount = mesh.vertices->Size();
        const std::size_t orig_icount = mesh.indices->Size();
        std::vector<std::uint32_t> remapped_indices(orig_icount);
        std::vector<std::uint32_t> old_to_new(orig_vcount, std::numeric_limits<std::uint32_t>::max());
        std::vector<std::uint32_t> unique_old_verts;
        unique_old_verts.reserve(orig_vcount / 3 + 1);

        const auto hash_bytes = [](std::uint64_t h, const void* ptr, std::size_t len) noexcept {
            const auto* p = static_cast<const std::uint8_t*>(ptr);
            for (std::size_t i = 0; i < len; ++i) {
                h ^= static_cast<std::uint64_t>(p[i]);
                h *= 1099511628211ull;
            }
            return h;
        };

        const auto hash_vertex = [&](std::uint32_t v) noexcept {
            std::uint64_t h = 14695981039346656037ull;
            for (const auto& a : raw_attrs) {
                h = hash_bytes(h, a.base + static_cast<std::size_t>(v) * a.stride, a.stride);
            }
            if (has_bs) {
                const auto r = bs_ranges[v];
                h            = hash_bytes(h, &r.count, sizeof(r.count));
                if (r.count > 0) {
                    h = hash_bytes(h, bs_deltas.data() + r.offset, static_cast<std::size_t>(r.count) * sizeof(asset::BlendShapeDelta));
                }
            }
            return h;
        };

        const auto same_vertex = [&](std::uint32_t a, std::uint32_t b) noexcept {
            for (const auto& attr : raw_attrs) {
                if (std::memcmp(attr.base + static_cast<std::size_t>(a) * attr.stride,
                                attr.base + static_cast<std::size_t>(b) * attr.stride, attr.stride) != 0) {
                    return false;
                }
            }
            if (has_bs) {
                const auto ra = bs_ranges[a];
                const auto rb = bs_ranges[b];
                if (ra.count != rb.count) return false;
                if (ra.count > 0 &&
                    std::memcmp(bs_deltas.data() + ra.offset, bs_deltas.data() + rb.offset,
                                static_cast<std::size_t>(ra.count) * sizeof(asset::BlendShapeDelta)) != 0) {
                    return false;
                }
            }
            return true;
        };

        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> buckets;
        buckets.reserve(orig_vcount / 2 + 1);

        const auto read_index = [&](std::size_t i) -> std::uint32_t {
            if (mesh.indices->Type() == asset::IndexType::UINT16) {
                return std::as_const(*mesh.indices).Span<asset::IndexType::UINT16>()[i];
            }
            return std::as_const(*mesh.indices).Span<asset::IndexType::UINT32>()[i];
        };

        for (std::size_t i = 0; i < orig_icount; ++i) {
            const std::uint32_t old_v = read_index(i);
            std::uint32_t       new_v = old_to_new[old_v];
            if (new_v == std::numeric_limits<std::uint32_t>::max()) {
                const std::uint64_t h      = hash_vertex(old_v);
                auto&               bucket = buckets[h];
                for (const std::uint32_t cand_new : bucket) {
                    if (same_vertex(unique_old_verts[cand_new], old_v)) {
                        new_v = cand_new;
                        break;
                    }
                }
                if (new_v == std::numeric_limits<std::uint32_t>::max()) {
                    new_v = static_cast<std::uint32_t>(unique_old_verts.size());
                    unique_old_verts.push_back(old_v);
                    bucket.push_back(new_v);
                }
                old_to_new[old_v] = new_v;
            }
            remapped_indices[i] = new_v;
        }

        vertex_count = unique_old_verts.size();
        for (const auto& a : raw_attrs) {
            std::vector<std::byte> packed(vertex_count * a.stride);
            for (std::size_t nv = 0; nv < vertex_count; ++nv) {
                std::memcpy(packed.data() + nv * a.stride,
                            a.base + static_cast<std::size_t>(unique_old_verts[nv]) * a.stride, a.stride);
            }
            attributes.emplace_back(asset::VertexAttributeRecord{
                .attribute = strings.Add(magic_enum::enum_name(a.attr)),
                .data      = blob.AppendBytes(packed, asset::kCookedBlobAlignment),
            });
        }

        index_count = remapped_indices.size();
        if (vertex_count <= std::numeric_limits<std::uint16_t>::max()) {
            index_type = asset::IndexType::UINT16;
            std::vector<std::uint16_t> idx16(remapped_indices.size());
            for (std::size_t i = 0; i < remapped_indices.size(); ++i) idx16[i] = static_cast<std::uint16_t>(remapped_indices[i]);
            index_view = blob.AppendBytes(std::as_bytes(std::span<const std::uint16_t>{idx16}), asset::kCookedBlobAlignment);
        } else {
            index_type = asset::IndexType::UINT32;
            index_view = blob.AppendBytes(std::as_bytes(std::span<const std::uint32_t>{remapped_indices}), asset::kCookedBlobAlignment);
        }

        if (has_bs) {
            std::pmr::vector<asset::StringRef> names;
            names.reserve(mesh.blend_shapes->TargetCount());
            for (const auto& target_name : mesh.blend_shapes->TargetNames())
                names.push_back(strings.Add(target_name));
            blend_shape_names = meta.AppendArray(std::span<const asset::StringRef>{names});

            std::vector<asset::BlendShapeVertexRange> new_ranges(vertex_count);
            std::vector<asset::BlendShapeDelta>       new_deltas;
            new_deltas.reserve(bs_deltas.size() / 3 + 1);
            for (std::size_t nv = 0; nv < vertex_count; ++nv) {
                const auto r   = bs_ranges[unique_old_verts[nv]];
                new_ranges[nv] = {.offset = static_cast<std::uint32_t>(new_deltas.size()), .count = r.count};
                if (r.count > 0) {
                    new_deltas.insert(new_deltas.end(), bs_deltas.begin() + r.offset, bs_deltas.begin() + r.offset + r.count);
                }
            }
            blend_shape_ranges = blob.AppendBytes(std::as_bytes(std::span<const asset::BlendShapeVertexRange>{new_ranges}), asset::kCookedBlobAlignment);
            blend_shape_deltas = blob.AppendBytes(std::as_bytes(std::span<const asset::BlendShapeDelta>{new_deltas}), asset::kCookedBlobAlignment);
        }
    } else {
        if (mesh.vertices) {
            magic_enum::enum_for_each<asset::VertexAttribute>([&](auto attr) {
                constexpr asset::VertexAttribute Attr = attr;
                const auto                       data = std::as_const(*mesh.vertices).Span<Attr>();
                if (data.empty()) return;
                attributes.emplace_back(asset::VertexAttributeRecord{
                    .attribute = strings.Add(magic_enum::enum_name(Attr)),
                    .data      = blob.AppendBytes(std::as_bytes(data), asset::kCookedBlobAlignment),
                });
            });
        }

        if (mesh.indices) {
            index_type  = mesh.indices->Type();
            index_count = mesh.indices->Size();
            index_view  = index_type == asset::IndexType::UINT16
                              ? blob.AppendBytes(std::as_bytes(std::as_const(*mesh.indices).Span<asset::IndexType::UINT16>()), asset::kCookedBlobAlignment)
                              : blob.AppendBytes(std::as_bytes(std::as_const(*mesh.indices).Span<asset::IndexType::UINT32>()), asset::kCookedBlobAlignment);
        }

        if (mesh.blend_shapes && mesh.blend_shapes->TargetCount() > 0) {
            std::pmr::vector<asset::StringRef> names;
            names.reserve(mesh.blend_shapes->TargetCount());
            for (const auto& target_name : mesh.blend_shapes->TargetNames())
                names.push_back(strings.Add(target_name));
            blend_shape_names  = meta.AppendArray(std::span<const asset::StringRef>{names});
            blend_shape_ranges = blob.AppendBytes(std::as_bytes(mesh.blend_shapes->Ranges()), asset::kCookedBlobAlignment);
            blend_shape_deltas = blob.AppendBytes(std::as_bytes(mesh.blend_shapes->Deltas()), asset::kCookedBlobAlignment);
        }
    }

    const auto sub_meshes = mesh.sub_meshes |
                            std::views::transform([&](const asset::Mesh::SubMesh& sub_mesh) {
                                const auto iter = std::ranges::find(materials, sub_mesh.material);
                                return asset::SubMeshRecord{
                                    .index_count    = sub_mesh.index_count,
                                    .index_offset   = sub_mesh.index_offset,
                                    .vertex_offset  = sub_mesh.vertex_offset,
                                    .material_index = iter != materials.end()
                                                          ? static_cast<std::uint32_t>(std::ranges::distance(materials.begin(), iter))
                                                          : asset::kCookedInvalidIndex,
                                };
                            }) |
                            std::ranges::to<std::pmr::vector<asset::SubMeshRecord>>();

    return {
        .name               = strings.Add(mesh.GetName()),
        .vertex_count       = vertex_count,
        .attributes         = meta.AppendArray(std::span<const asset::VertexAttributeRecord>{attributes}),
        .index_type         = strings.Add(magic_enum::enum_name(index_type)),
        .index_count        = index_count,
        .indices            = index_view,
        .sub_meshes         = meta.AppendArray(std::span<const asset::SubMeshRecord>{sub_meshes}),
        .blend_shape_names  = blend_shape_names,
        .blend_shape_ranges = blend_shape_ranges,
        .blend_shape_deltas = blend_shape_deltas,
    };
}

void EditorCookContext::Clear() noexcept {
    m_MaterialSourceInfo.clear();
}

void EditorCookContext::SetMaterialSourceInfo(const std::shared_ptr<asset::Material>& material, MaterialSourceInfo source_info) {
    if (!material) return;
    m_MaterialSourceInfo.insert_or_assign(material.get(), std::move(source_info));
}

auto EditorCookContext::FindMaterialSourceInfo(const asset::Material& material) const noexcept -> const MaterialSourceInfo* {
    const auto iter = m_MaterialSourceInfo.find(std::addressof(material));
    return iter == m_MaterialSourceInfo.end() ? nullptr : std::addressof(iter->second);
}

auto EditorCookContext::MakeEditorMaterial(const std::shared_ptr<asset::Material>& material) const -> EditorMaterial {
    EditorMaterial result{.material = material};
    if (material) {
        if (const auto* source_info = FindMaterialSourceInfo(*material)) result.source_info = *source_info;
    }
    return result;
}

auto CookEditorMaterial(const EditorMaterial& material, const EditorCookOptions& options) -> core::Buffer {
    if (!material.material) {
        throw std::runtime_error("Cannot cook an empty editor material.");
    }

    SectionBuilder     meta;
    SectionBuilder     blob;
    StringTableBuilder strings;

    const auto record      = BuildMaterialRecord(meta, strings, *material.material, options);
    const auto root_offset = meta.Append(record);
    const auto extensions  = BuildExtensionRecords(
        meta, strings, blob, asset::CookedAssetType::Material,
        options.extensions, &material.material->GetCookedExtensions(), options,
        0, 0, 0, 0, 0);
    return AssembleCookedFile(asset::CookedAssetType::Material, root_offset, extensions, meta, strings, blob);
}

// A channel is omitted when empty, or reduced to one key when all values are
// identical. Uniform time encoding is used only when it reproduces every double
// exactly. Irregular time arrays are interned across all clips in this scene.
template <typename T>
auto BuildCurveRecord(SectionBuilder& blob, std::map<std::vector<double>, asset::BufferView>& time_arrays,
                      const asset::AnimationCurve<T>& curve, asset::CurveProperty property) -> asset::CurveRecord {
    auto keys = std::span(curve.keys);
    if (std::ranges::all_of(keys, [&](const auto& key) { return key.value == keys.front().value; })) keys = keys.first(1);
    if (keys.size() >= asset::kCookedInvalidIndex) throw std::runtime_error("Too many animation keys");
    std::vector<T>      values;
    std::vector<double> times;
    for (const auto& key : keys) {
        values.emplace_back(key.value);
        times.emplace_back(key.time);
    }
    asset::CurveRecord record{.property      = property,
                              .interpolation = curve.interpolation == asset::AnimationInterpolation::Step ? asset::CurveInterpolation::Step : asset::CurveInterpolation::Linear,
                              .key_count     = static_cast<std::uint32_t>(keys.size()),
                              .time_encoding = asset::CurveTimeEncoding::Uniform,
                              .start         = times.front(),
                              .step          = times.size() > 1 ? times[1] - times[0] : 0};
    for (std::size_t i = 0; i < times.size(); ++i) {
        if (std::fma(double(i), record.step, record.start) != times[i]) {
            record.time_encoding   = asset::CurveTimeEncoding::Explicit;
            auto [entry, inserted] = time_arrays.try_emplace(times);
            if (inserted) entry->second = blob.AppendBytes(std::as_bytes(std::span(times)), 8);
            record.times = entry->second;
            record.start = record.step = 0;
            break;
        }
    }
    static_assert(sizeof(T) == 12 || sizeof(T) == 16);
    record.values = blob.AppendBytes(std::as_bytes(std::span(values)), 4);
    return record;
}

auto BuildClipRecord(SectionBuilder& meta, StringTableBuilder& strings, SectionBuilder& blob,
                     std::map<std::vector<double>, asset::BufferView>& time_arrays,
                     const asset::AnimationClip&                       clip) -> asset::AnimationClipRecord {
    std::vector<asset::AnimationTrackRecord> tracks;
    for (const auto& track : clip.GetTracks()) {
        std::vector<asset::CurveRecord> curves;
        if (!track.positions.keys.empty()) curves.emplace_back(BuildCurveRecord(blob, time_arrays, track.positions, asset::CurveProperty::Translation));
        if (!track.rotations.keys.empty()) curves.emplace_back(BuildCurveRecord(blob, time_arrays, track.rotations, asset::CurveProperty::Rotation));
        if (!track.scales.keys.empty()) curves.emplace_back(BuildCurveRecord(blob, time_arrays, track.scales, asset::CurveProperty::Scale));
        tracks.push_back({.target = track.target, .curves = meta.AppendArray(std::span<const asset::CurveRecord>(curves))});
    }
    return {.name = strings.Add(clip.GetName()), .duration = clip.GetDuration(), .tracks = meta.AppendArray(std::span<const asset::AnimationTrackRecord>(tracks))};
}

auto CookEditorMotion(const asset::MotionDefinition& motion, const EditorCookOptions& options) -> core::Buffer {
    SectionBuilder                                                  meta, blob;
    StringTableBuilder                                              strings;
    std::map<std::vector<double>, asset::BufferView>                time_arrays;
    std::pmr::unordered_map<const asset::AnimationClip*, std::uint32_t> clip_indices;
    std::pmr::vector<asset::AnimationClipRecord>                    clips;
    std::pmr::vector<asset::MotionStateRecord>                      states;
    for (const auto& state : motion.States()) {
        if (state.root_target == asset::kCookedInvalidIndex)
            throw std::invalid_argument("Motion root target uses HTGC's reserved sentinel");
        auto [it, inserted] = clip_indices.emplace(state.clip.get(), static_cast<std::uint32_t>(clips.size()));
        if (inserted) {
            if (clips.size() >= asset::kCookedInvalidIndex)
                throw std::runtime_error("Motion clip count exceeds HTGC index capacity");
            clips.push_back(BuildClipRecord(meta, strings, blob, time_arrays, *state.clip));
        }
        std::pmr::vector<asset::MotionEventRecord> events;
        for (const auto& e : state.events) events.push_back({.name = strings.Add(e.name), .time = e.time, .duration = e.duration});
        states.push_back({.name = strings.Add(state.name), .next = strings.Add(state.next), .clip = it->second, .root_target = state.root_target.value_or(asset::kCookedInvalidIndex), .blend = state.blend, .looping = state.looping, .events = meta.AppendArray(std::span<const asset::MotionEventRecord>(events))});
    }
    std::pmr::vector<asset::MotionTransitionRecord> edges;
    for (const auto& e : motion.Transitions()) edges.push_back({.from = strings.Add(e.from), .to = strings.Add(e.to), .blend = e.blend});
    const asset::MotionRecord root{.name = strings.Add(motion.GetName()), .initial = strings.Add(motion.Initial()), .clips = meta.AppendArray(std::span<const asset::AnimationClipRecord>(clips)), .states = meta.AppendArray(std::span<const asset::MotionStateRecord>(states)), .transitions = meta.AppendArray(std::span<const asset::MotionTransitionRecord>(edges))};
    const auto                root_offset = meta.Append(root);
    const auto                extensions  = BuildExtensionRecords(
        meta, strings, blob, asset::CookedAssetType::Motion,
        options.extensions, &motion.GetCookedExtensions(), options,
        0, 0, 0, 0, clips.size());
    return AssembleCookedFile(asset::CookedAssetType::Motion, root_offset, extensions, meta, strings, blob);
}

auto CookEditorScene(asset::Scene& scene, EditorCookOptions options) -> core::Buffer {
    // Enumerate storage rather than cached child lists: newly authored entities
    // and direct parent edits must cook without an animation/transform update.
    const auto entities = scene.GetWorld().GetEntityManager().GetEntities();
    if (entities.size() >= asset::kCookedInvalidIndex) throw std::runtime_error("Invalid scene node count");
    std::unordered_map<ecs::Entity, std::uint32_t> node_indices;
    for (std::size_t i = 0; i < entities.size(); ++i) node_indices.emplace(entities[i], static_cast<std::uint32_t>(i));
    const auto node_index = [&](ecs::Entity entity) {
        const auto found = node_indices.find(entity);
        if (found == node_indices.end()) throw std::runtime_error("Scene reference points to a missing or external entity");
        return found->second;
    };
    SectionBuilder                 meta, blob;
    StringTableBuilder             strings;
    std::vector<asset::NodeRecord> nodes;
    for (auto entity : entities) {
        if (entity.Has<asset::AnimationPose>() || entity.Has<asset::RigInstance>() || entity.Has<asset::MotionPlayer>())
            throw std::runtime_error("HTGC does not yet serialize pose producers or animation rigs; keep the runtime binding in the host");
        if (!entity.Has<asset::Transform>() || !entity.Has<asset::RelationShip>())
            throw std::runtime_error("Cooked scene nodes require Transform and RelationShip");
        const auto& t = entity.Get<asset::Transform>();
        for (float v : t.position.data)
            if (!std::isfinite(v)) throw std::runtime_error("Non-finite node translation");
        for (float v : t.scaling.data)
            if (!std::isfinite(v)) throw std::runtime_error("Non-finite node scale");
        const float length = t.rotation.norm();
        if (!std::isfinite(length) || std::abs(length - 1) > 1e-3f) throw std::runtime_error("Node rotation must be a unit quaternion");
        const auto parent = entity.Get<asset::RelationShip>().parent;
        nodes.push_back({.name        = strings.Add(EntityName(entity)),
                         .parent      = parent ? node_index(parent) : asset::kCookedInvalidIndex,
                         .translation = t.position,
                         .rotation    = t.rotation,
                         .scale       = t.scaling});
    }
    // Validate a forest: any node may be top-level, but references and cycles are invalid.
    std::vector<unsigned char> marks(nodes.size());
    for (std::uint32_t i = 0; i < nodes.size(); ++i) {
        auto                       cursor = i;
        std::vector<std::uint32_t> path;
        while (cursor < nodes.size() && marks[cursor] == 0) {
            marks[cursor] = 1;
            path.emplace_back(cursor);
            cursor = nodes[cursor].parent;
        }
        if (cursor != asset::kCookedInvalidIndex && (cursor >= nodes.size() || marks[cursor] == 1))
            throw std::runtime_error("Invalid or cyclic scene hierarchy");
        for (auto node : path) marks[node] = 2;
    }
    SceneCookAssets                                          assets;
    std::vector<std::shared_ptr<const asset::Skin>>          skin_assets;
    std::vector<std::shared_ptr<const asset::AnimationClip>> clip_assets;
    const auto                                               intern = []<typename T>(auto& list, const T& value) -> std::uint32_t {
        if (!value) throw std::runtime_error("Null scene asset");
        auto found = std::ranges::find(list, value);
        if (found != list.end()) return static_cast<std::uint32_t>(found - list.begin());
        if (list.size() >= asset::kCookedInvalidIndex) throw std::runtime_error("Too many scene assets");
        list.emplace_back(value);
        return static_cast<std::uint32_t>(list.size() - 1);
    };
    std::vector<asset::MeshInstanceRecord>    instances;
    std::vector<asset::CameraRecord>          cameras;
    std::vector<asset::LightRecord>           lights;
    std::vector<asset::AnimationPlayerRecord> players;
    std::vector<asset::AnimationTargetRecord> targets;
    std::vector<asset::SkinnedMeshRecord>     skinned_meshes;
    for (auto entity : entities) {
        const auto node = node_index(entity);
        if (entity.Has<asset::MeshComponent>()) {
            const auto  mesh       = entity.Get<asset::MeshComponent>().mesh;
            const auto  mesh_index = intern(assets.meshes, mesh);
            const auto& overrides  = entity.Get<asset::MeshComponent>().material_overrides;
            if (overrides.size() > mesh->sub_meshes.size()) throw std::runtime_error("Too many material overrides");
            std::vector<std::uint32_t> material_indices;
            for (const auto& material : overrides)
                material_indices.push_back(material ? intern(assets.materials, material) : asset::kCookedInvalidIndex);
            instances.push_back({.node = node, .mesh_index = mesh_index, .material_overrides = meta.AppendArray(std::span<const std::uint32_t>(material_indices))});
            for (const auto& submesh : mesh->sub_meshes)
                if (submesh.material) intern(assets.materials, submesh.material);
        }
        if (entity.Has<asset::CameraComponent>()) {
            const auto& p = entity.Get<asset::CameraComponent>();
            cameras.push_back({.node = node, .aspect = p.aspect, .near_clip = p.near_clip, .far_clip = p.far_clip, .horizontal_fov = p.horizontal_fov});
        }
        if (entity.Has<asset::LightComponent>()) {
            const auto& p = entity.Get<asset::LightComponent>();
            lights.push_back({.type = strings.Add(magic_enum::enum_name(p.type)), .node = node, .intensity = p.intensity, .color = p.color, .inner_cone_angle = p.inner_cone_angle, .outer_cone_angle = p.outer_cone_angle});
        }
        if (entity.Has<asset::AnimationPlayer>()) {
            const auto& p = entity.Get<asset::AnimationPlayer>();
            if (!std::isfinite(p.time) || !std::isfinite(p.speed)) throw std::runtime_error("Invalid animation player state");
            if (options.scene_state == SceneCookState::Initial && p.time != 0)
                throw std::runtime_error("Initial scene cook requires time zero; use SceneCookState::Current to capture a preview state explicitly");
            players.push_back({.node = node, .clip = p.clip ? intern(clip_assets, p.clip) : asset::kCookedInvalidIndex, .time = p.time, .speed = p.speed, .looping = p.looping, .playing = p.playing});
        }
        if (entity.Has<asset::AnimationTarget>()) {
            const auto& target = entity.Get<asset::AnimationTarget>();
            const auto  player = node_index(target.player);
            if (!target.player.Has<asset::AnimationPlayer>()) throw std::runtime_error("Animation target has no player");
            targets.push_back({.node = node, .player_node = player, .target = target.target});
        }
        if (entity.Has<asset::SkinnedMesh>()) {
            const auto& skin = entity.Get<asset::SkinnedMesh>();
            if (!entity.Has<asset::MeshComponent>() || !skin.skin || skin.joints.size() != skin.skin->GetInverseBindMatrices().size())
                throw std::runtime_error("Invalid skin binding");
            if (!entity.Get<asset::MeshComponent>().mesh->vertices) throw std::runtime_error("Skinned mesh has no vertices");
            const auto& vertices = *entity.Get<asset::MeshComponent>().mesh->vertices;
            const auto  indices  = vertices.Span<asset::VertexAttribute::BlendIndex>();
            const auto  weights  = vertices.Span<asset::VertexAttribute::BlendWeight>();
            if (vertices.Span<asset::VertexAttribute::Position>().size() != vertices.Size() || indices.size() != vertices.Size() || weights.size() != vertices.Size()) throw std::runtime_error("Missing skin influences");
            for (std::size_t v = 0; v < vertices.Size(); ++v) {
                for (unsigned k = 0; k < 4; ++k) {
                    const float w = weights[v][k];
                    if (!std::isfinite(w) || w < 0 || (w > 0 && indices[v][k] >= skin.joints.size())) throw std::runtime_error("Invalid skin influence");
                }
            }
            std::vector<std::uint32_t> joints;
            for (auto joint : skin.joints) joints.emplace_back(node_index(joint));
            skinned_meshes.push_back({.node = node, .skin = intern(skin_assets, skin.skin), .joints = meta.AppendArray(std::span<const std::uint32_t>(joints))});
        }
    }
    std::vector<asset::MaterialRecord> materials;
    for (const auto& material : assets.materials) materials.emplace_back(BuildMaterialRecord(meta, strings, *material, options));
    std::vector<asset::MeshRecord> meshes;
    for (const auto& mesh : assets.meshes) meshes.emplace_back(BuildMeshRecord(meta, strings, blob, *mesh, assets.materials, options.weld_vertices));
    std::vector<asset::SkinRecord> skins;
    for (const auto& skin : skin_assets) {
        std::vector<asset::AffineMatrixRecord> matrices;
        for (const auto& matrix : skin->GetInverseBindMatrices()) {
            // Skin already validates affine transforms with inversion-roundoff tolerance.
            // The compact record canonicalizes the implicit last row to (0,0,0,1).
            asset::AffineMatrixRecord packed;
            for (unsigned row = 0; row < 3; ++row)
                for (unsigned column = 0; column < 4; ++column)
                    packed.values[row * 4 + column] = matrix[row][column];
            matrices.emplace_back(packed);
        }
        skins.push_back({.name = strings.Add(skin->GetName()), .inverse_bind_matrices = blob.AppendBytes(std::as_bytes(std::span(matrices)), 16)});
    }
    std::map<std::vector<double>, asset::BufferView> time_arrays;
    std::vector<asset::AnimationClipRecord>          clips;
    for (const auto& clip : clip_assets) clips.push_back(BuildClipRecord(meta, strings, blob, time_arrays, *clip));
    const asset::SceneRecord root{
        .name           = strings.Add(scene.GetName()),
        .materials      = meta.AppendArray(std::span<const asset::MaterialRecord>(materials)),
        .meshes         = meta.AppendArray(std::span<const asset::MeshRecord>(meshes)),
        .nodes          = meta.AppendArray(std::span<const asset::NodeRecord>(nodes)),
        .instances      = meta.AppendArray(std::span<const asset::MeshInstanceRecord>(instances)),
        .cameras        = meta.AppendArray(std::span<const asset::CameraRecord>(cameras)),
        .lights         = meta.AppendArray(std::span<const asset::LightRecord>(lights)),
        .skins          = meta.AppendArray(std::span<const asset::SkinRecord>(skins)),
        .clips          = meta.AppendArray(std::span<const asset::AnimationClipRecord>(clips)),
        .players        = meta.AppendArray(std::span<const asset::AnimationPlayerRecord>(players)),
        .targets        = meta.AppendArray(std::span<const asset::AnimationTargetRecord>(targets)),
        .skinned_meshes = meta.AppendArray(std::span<const asset::SkinnedMeshRecord>(skinned_meshes)),
    };
    std::vector<CookedExtensionInput> all_extensions = options.extensions;
    if (!options.scene_extension_cookers.empty()) {
        const CookedSceneIndexMap index_map{
            .nodes     = node_indices,
            .meshes    = assets.meshes,
            .materials = assets.materials,
            .skins     = skin_assets,
            .clips     = clip_assets,
        };
        for (const auto& cooker : options.scene_extension_cookers) {
            if (cooker) cooker(scene, index_map, all_extensions);
        }
    }
    const auto root_offset = meta.Append(root);
    const auto extensions  = BuildExtensionRecords(
        meta, strings, blob, asset::CookedAssetType::Scene,
        all_extensions, &scene.GetCookedExtensions(), options,
        nodes.size(), meshes.size(), materials.size(), skins.size(), clips.size());
    return AssembleCookedFile(asset::CookedAssetType::Scene, root_offset, extensions, meta, strings, blob);
}

}  // namespace hitagi
