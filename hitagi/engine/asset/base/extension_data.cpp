export module asset.base:extension_data;
import std;
import core;
import :cooked_format;

export namespace hitagi::asset {

// Unconsumed optional extension preserved on a loaded root asset (Scene, Material, MotionDefinition)
// when no matching CookedExtensionCodec was registered at load time.
struct CookedExtensionBlob {
    std::pmr::string                        type_id;
    std::uint32_t                           version      = 0;
    std::uint32_t                           flags        = kCookedExtensionOptional;
    ExtensionTargetKind                     target_kind  = ExtensionTargetKind::Asset;
    std::uint32_t                           target_index = kCookedInvalidIndex;
    std::pmr::vector<std::filesystem::path> external_refs;
    core::Buffer                            payload;
};

class CookedExtensionStore {
public:
    auto All() const noexcept -> std::span<const CookedExtensionBlob> { return m_Extensions; }
    auto Empty() const noexcept -> bool { return m_Extensions.empty(); }
    auto Size() const noexcept -> std::size_t { return m_Extensions.size(); }

    void Add(CookedExtensionBlob extension) { m_Extensions.emplace_back(std::move(extension)); }
    void Clear() noexcept { m_Extensions.clear(); }

    auto Find(std::string_view type_id) const noexcept -> const CookedExtensionBlob* {
        for (const auto& ext : m_Extensions) {
            if (ext.type_id == type_id) return std::addressof(ext);
        }
        return nullptr;
    }

    auto Find(std::string_view type_id, ExtensionTargetKind target_kind, std::uint32_t target_index) const noexcept
        -> const CookedExtensionBlob* {
        for (const auto& ext : m_Extensions) {
            if (ext.type_id == type_id && ext.target_kind == target_kind && ext.target_index == target_index) {
                return std::addressof(ext);
            }
        }
        return nullptr;
    }

    auto Clone() const -> CookedExtensionStore {
        CookedExtensionStore copy;
        copy.m_Extensions.reserve(m_Extensions.size());
        for (const auto& ext : m_Extensions) {
            copy.m_Extensions.push_back({
                .type_id       = ext.type_id,
                .version       = ext.version,
                .flags         = ext.flags,
                .target_kind   = ext.target_kind,
                .target_index  = ext.target_index,
                .external_refs = ext.external_refs,
                .payload       = core::Buffer(ext.payload.Span<const std::byte>()),
            });
        }
        return copy;
    }

private:
    std::pmr::vector<CookedExtensionBlob> m_Extensions;
};

// Lightweight static summary produced by InspectCookedAsset without decoding payloads or building runtime objects.
struct CookedExtensionSummary {
    std::string              type_id;
    std::uint32_t            version      = 0;
    std::uint32_t            flags        = kCookedExtensionOptional;
    ExtensionTargetKind      target_kind  = ExtensionTargetKind::Asset;
    std::uint32_t            target_index = kCookedInvalidIndex;
    std::vector<std::string> external_refs;
    std::uint64_t            payload_size = 0;
};

struct CookedAssetInspection {
    std::uint32_t                       version = 0;
    CookedAssetType                     asset_type{};
    std::vector<CookedExtensionSummary> extensions;
    // Deduplicated union of all external asset paths (textures, shaders, and extension external_refs).
    std::vector<std::string>            external_refs;
};

// Validates container header, extension directory, and target bounds, returning extension metadata and
// the complete external dependency closure without instantiating ECS worlds or decoding extension payloads.
auto InspectCookedAsset(std::span<const std::byte> data) -> CookedAssetInspection;

// Shared target-bounds validator used by cook writer, inspector, and runtime loader.
void ValidateExtensionTarget(
    CookedAssetType     asset_type,
    ExtensionTargetKind target_kind,
    std::uint32_t       target_index,
    std::uint64_t       node_count,
    std::uint64_t       mesh_count,
    std::uint64_t       material_count,
    std::uint64_t       skin_count,
    std::uint64_t       clip_count);

}  // namespace hitagi::asset

namespace hitagi::asset {

namespace extension_inspect_detail {

void CheckRange(std::span<const std::byte> section, std::uint64_t offset, std::uint64_t size) {
    if (offset > section.size() || size > section.size() - offset) {
        throw std::runtime_error("Cooked binary reference is out of range.");
    }
}

template <CookedRecord T>
auto ReadFrom(std::span<const std::byte> section, std::uint64_t offset) -> T {
    CheckRange(section, offset, sizeof(T));
    T value;
    std::memcpy(&value, section.data() + offset, sizeof(T));
    return value;
}

template <CookedRecord T>
auto ReadArray(std::span<const std::byte> meta, ArrayRef ref) -> std::vector<T> {
    if (ref.offset > meta.size() || ref.count > (meta.size() - ref.offset) / sizeof(T)) {
        throw std::runtime_error("Cooked array reference is out of range.");
    }
    std::vector<T> out(static_cast<std::size_t>(ref.count));
    for (std::uint64_t i = 0; i < ref.count; ++i) {
        out[static_cast<std::size_t>(i)] = ReadFrom<T>(meta, ref.offset + i * sizeof(T));
    }
    return out;
}

auto GetString(std::span<const std::byte> strings, StringRef ref) -> std::string_view {
    if (ref.length == 0) return {};
    CheckRange(strings, ref.offset, ref.length);
    return {reinterpret_cast<const char*>(strings.data() + ref.offset), ref.length};
}

void AddUniqueRef(std::vector<std::string>& out, std::unordered_set<std::string>& seen, std::string_view ref) {
    if (ref.empty()) return;
    std::string s(ref);
    if (seen.insert(s).second) out.emplace_back(std::move(s));
}

void CollectMaterialExternalRefs(
    std::span<const std::byte>       meta,
    std::span<const std::byte>       strings,
    const MaterialRecord&            mat,
    std::vector<std::string>&        out,
    std::unordered_set<std::string>& seen) {
    const auto collect_param = [&](const ParameterRecord& param) {
        if (GetString(strings, param.type) == "Texture2D" && (param.flags & kCookedParameterNullTexture) == 0u) {
            AddUniqueRef(out, seen, GetString(strings, param.texture_path));
        }
    };
    for (const auto& param : ReadArray<ParameterRecord>(meta, mat.parameters)) collect_param(param);
    for (const auto& pass : ReadArray<PassRecord>(meta, mat.passes)) {
        for (const auto& binding : ReadArray<ParameterRecord>(meta, pass.bindings)) collect_param(binding);
        for (const auto& shader : ReadArray<ShaderRecord>(meta, pass.shaders)) {
            for (const auto& mod : ReadArray<ShaderModuleRecord>(meta, shader.modules)) {
                AddUniqueRef(out, seen, GetString(strings, mod.path));
            }
        }
    }
}

}  // namespace extension_inspect_detail

void ValidateExtensionTarget(
    CookedAssetType     asset_type,
    ExtensionTargetKind target_kind,
    std::uint32_t       target_index,
    std::uint64_t       node_count,
    std::uint64_t       mesh_count,
    std::uint64_t       material_count,
    std::uint64_t       skin_count,
    std::uint64_t       clip_count) {
    switch (target_kind) {
        case ExtensionTargetKind::Asset:
            if (target_index != kCookedInvalidIndex) {
                throw std::runtime_error("Asset-level HTGC extension must use kCookedInvalidIndex target_index.");
            }
            return;
        case ExtensionTargetKind::Node:
            if (asset_type != CookedAssetType::Scene || target_index >= node_count) {
                throw std::runtime_error("HTGC extension Node target_index is invalid or out of range.");
            }
            return;
        case ExtensionTargetKind::Mesh:
            if (asset_type != CookedAssetType::Scene || target_index >= mesh_count) {
                throw std::runtime_error("HTGC extension Mesh target_index is invalid or out of range.");
            }
            return;
        case ExtensionTargetKind::Material:
            if (asset_type != CookedAssetType::Scene || target_index >= material_count) {
                throw std::runtime_error("HTGC extension Material target_index is invalid or out of range.");
            }
            return;
        case ExtensionTargetKind::Skin:
            if (asset_type != CookedAssetType::Scene || target_index >= skin_count) {
                throw std::runtime_error("HTGC extension Skin target_index is invalid or out of range.");
            }
            return;
        case ExtensionTargetKind::Clip:
            if ((asset_type != CookedAssetType::Scene && asset_type != CookedAssetType::Motion) || target_index >= clip_count) {
                throw std::runtime_error("HTGC extension Clip target_index is invalid or out of range.");
            }
            return;
        default:
            throw std::runtime_error("Unknown HTGC extension target kind.");
    }
}

auto InspectCookedAsset(std::span<const std::byte> data) -> CookedAssetInspection {
    using namespace extension_inspect_detail;

    if (data.size() < sizeof(CookedFileHeader)) {
        throw std::runtime_error("Cooked binary is truncated.");
    }
    const auto header = ReadFrom<CookedFileHeader>(data, 0);
    if (!std::ranges::equal(std::span{header.magic}, kCookedMagic)) {
        throw std::runtime_error("Cooked binary has an invalid magic.");
    }
    if (header.version != kCookedVersion) {
        throw std::runtime_error(std::format(
            "Cooked binary version mismatch (file: {}, engine: {}); re-cook the asset.",
            header.version, kCookedVersion));
    }

    CheckRange(data, header.meta.offset, header.meta.size);
    CheckRange(data, header.strings.offset, header.strings.size);
    CheckRange(data, header.blob.offset, header.blob.size);
    const auto meta    = data.subspan(header.meta.offset, header.meta.size);
    const auto strings = data.subspan(header.strings.offset, header.strings.size);
    const auto blob    = data.subspan(header.blob.offset, header.blob.size);

    CookedAssetInspection result{
        .version    = header.version,
        .asset_type = header.asset_type,
    };
    std::unordered_set<std::string> seen_refs;

    std::uint64_t node_count = 0, mesh_count = 0, material_count = 0, skin_count = 0, clip_count = 0;
    switch (header.asset_type) {
        case CookedAssetType::Material: {
            const auto root = ReadFrom<MaterialRecord>(meta, header.root_offset);
            CollectMaterialExternalRefs(meta, strings, root, result.external_refs, seen_refs);
            break;
        }
        case CookedAssetType::Scene: {
            const auto root = ReadFrom<SceneRecord>(meta, header.root_offset);
            node_count      = root.nodes.count;
            mesh_count      = root.meshes.count;
            material_count  = root.materials.count;
            skin_count      = root.skins.count;
            clip_count      = root.clips.count;
            for (const auto& mat : ReadArray<MaterialRecord>(meta, root.materials)) {
                CollectMaterialExternalRefs(meta, strings, mat, result.external_refs, seen_refs);
            }
            break;
        }
        case CookedAssetType::Motion: {
            const auto root = ReadFrom<MotionRecord>(meta, header.root_offset);
            clip_count      = root.clips.count;
            break;
        }
        default:
            throw std::runtime_error("Unknown cooked asset type.");
    }

    const auto ext_records = ReadArray<ExtensionRecord>(meta, header.extensions);
    result.extensions.reserve(ext_records.size());
    for (const auto& rec : ext_records) {
        const auto type_id = GetString(strings, rec.type_id);
        if (type_id.empty()) {
            throw std::runtime_error("HTGC extension record has an empty type_id.");
        }
        if ((rec.flags & ~kCookedExtensionRequired) != 0u) {
            throw std::runtime_error(std::format("HTGC extension '{}' has unknown flags.", type_id));
        }
        ValidateExtensionTarget(
            header.asset_type, rec.target_kind, rec.target_index,
            node_count, mesh_count, material_count, skin_count, clip_count);

        CheckRange(blob, rec.payload.offset, rec.payload.size);
        if (rec.payload.size > 0 && (rec.payload.offset % kCookedBlobAlignment) != 0) {
            throw std::runtime_error(std::format("HTGC extension '{}' payload is not 16-byte aligned.", type_id));
        }

        CookedExtensionSummary summary{
            .type_id      = std::string(type_id),
            .version      = rec.version,
            .flags        = rec.flags,
            .target_kind  = rec.target_kind,
            .target_index = rec.target_index,
            .payload_size = rec.payload.size,
        };
        for (const auto& ref : ReadArray<StringRef>(meta, rec.external_refs)) {
            const auto path = GetString(strings, ref);
            if (!path.empty()) {
                summary.external_refs.emplace_back(path);
                AddUniqueRef(result.external_refs, seen_refs, path);
            }
        }
        result.extensions.emplace_back(std::move(summary));
    }

    return result;
}

}  // namespace hitagi::asset
