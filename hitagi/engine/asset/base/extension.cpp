export module asset.base:extension;
import std;
import core;
import ecs;
import :cooked_format;
import :extension_data;
import :texture;
import :material;
import :mesh;
import :skin;
import :animation;
import :scene;
import :motion;

export namespace hitagi::asset {

using EntityRemapFn = std::function<ecs::Entity(ecs::Entity)>;

// Read-only view of one decoded HTGC ExtensionRecord handed to a registered CookedExtensionCodec.
struct CookedExtensionView {
    std::string_view                       type_id;
    std::uint32_t                          version      = 0;
    std::uint32_t                          flags        = kCookedExtensionOptional;
    ExtensionTargetKind                    target_kind  = ExtensionTargetKind::Asset;
    std::uint32_t                          target_index = kCookedInvalidIndex;
    std::span<const std::filesystem::path> external_refs;  // resolved relative to asset_root_path
    std::span<const std::byte>             payload;        // 16-byte aligned slice in HTGC blob
};

// Read-only index-to-runtime-object mapping exposed to extension decoders during ParseCooked*.
struct CookedAssetRefMap {
    CookedAssetType                                      asset_type{};
    std::filesystem::path                                asset_root_path;
    std::shared_ptr<Scene>                               scene;
    std::shared_ptr<Material>                            material;
    std::shared_ptr<MotionDefinition>                    motion;
    std::span<const ecs::Entity>                         nodes;
    std::span<const std::shared_ptr<Mesh>>               meshes;
    std::span<const std::shared_ptr<Material>>           materials;
    std::span<const std::shared_ptr<Skin>>               skins;
    std::span<const std::shared_ptr<const AnimationClip>> clips;

    std::function<std::shared_ptr<Texture>(const std::filesystem::path&, std::string_view)> acquire_texture;

    auto NodeEntity(std::uint32_t index) const -> ecs::Entity {
        if (index >= nodes.size()) {
            throw std::out_of_range(std::format("HTGC extension node index {} out of range ({})", index, nodes.size()));
        }
        return nodes[index];
    }

    auto MeshAt(std::uint32_t index) const -> const std::shared_ptr<Mesh>& {
        if (index >= meshes.size()) {
            throw std::out_of_range(std::format("HTGC extension mesh index {} out of range ({})", index, meshes.size()));
        }
        return meshes[index];
    }

    auto MaterialAt(std::uint32_t index) const -> const std::shared_ptr<Material>& {
        if (index >= materials.size()) {
            throw std::out_of_range(std::format("HTGC extension material index {} out of range ({})", index, materials.size()));
        }
        return materials[index];
    }

    auto SkinAt(std::uint32_t index) const -> const std::shared_ptr<Skin>& {
        if (index >= skins.size()) {
            throw std::out_of_range(std::format("HTGC extension skin index {} out of range ({})", index, skins.size()));
        }
        return skins[index];
    }

    auto ClipAt(std::uint32_t index) const -> const std::shared_ptr<const AnimationClip>& {
        if (index >= clips.size()) {
            throw std::out_of_range(std::format("HTGC extension clip index {} out of range ({})", index, clips.size()));
        }
        return clips[index];
    }
};

// Runtime codec for one HTGC extension type_id (e.g. "hitagi.physics.physbone" or "app.yachiyo.cloth").
struct CookedExtensionCodec {
    std::string type_id;

    // Called during ParseCookedScene / Material / Motion for every ExtensionRecord matching type_id.
    // Decoders should validate view.version and payload layout and throw std::runtime_error on mismatch.
    std::function<void(const CookedExtensionView&, const CookedAssetRefMap&)> decode;

    // Optional: called during InstantiateScene for every (source_entity, target_entity) pair after core
    // components are cloned and before AnimationPose binding. Use remap(entity) to remap Entity handles.
    std::function<void(ecs::Entity /*source*/, ecs::Entity /*target*/, const EntityRemapFn& /*remap*/)> instantiate;
};

class CookedExtensionRegistry final {
public:
    void Register(CookedExtensionCodec codec) {
        if (codec.type_id.empty()) {
            throw std::invalid_argument("HTGC extension codec type_id cannot be empty.");
        }
        if (!codec.decode && !codec.instantiate) {
            throw std::invalid_argument(std::format("HTGC extension codec '{}' must provide decode or instantiate.", codec.type_id));
        }
        std::unique_lock lock(m_Mutex);
        auto key = codec.type_id;
        m_Codecs.insert_or_assign(std::move(key), std::move(codec));
    }

    void Unregister(std::string_view type_id) {
        std::unique_lock lock(m_Mutex);
        if (const auto iter = m_Codecs.find(type_id); iter != m_Codecs.end()) {
            m_Codecs.erase(iter);
        }
    }

    auto Find(std::string_view type_id) const -> std::optional<CookedExtensionCodec> {
        std::shared_lock lock(m_Mutex);
        const auto       iter = m_Codecs.find(type_id);
        if (iter == m_Codecs.end()) return std::nullopt;
        return iter->second;
    }

    void CloneEntityExtensions(ecs::Entity source, ecs::Entity target, const EntityRemapFn& remap) const {
        std::vector<std::function<void(ecs::Entity, ecs::Entity, const EntityRemapFn&)>> hooks;
        {
            std::shared_lock lock(m_Mutex);
            hooks.reserve(m_Codecs.size());
            for (const auto& [_, codec] : m_Codecs) {
                if (codec.instantiate) hooks.push_back(codec.instantiate);
            }
        }
        for (const auto& hook : hooks) {
            hook(source, target, remap);
        }
    }

    auto Empty() const noexcept -> bool {
        std::shared_lock lock(m_Mutex);
        return m_Codecs.empty();
    }

private:
    mutable std::shared_mutex                                       m_Mutex;
    std::map<std::string, CookedExtensionCodec, std::less<>>        m_Codecs;
};

}  // namespace hitagi::asset
