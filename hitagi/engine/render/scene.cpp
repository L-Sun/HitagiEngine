export module render:scene;
import std;
import asset;
import ecs;
import math;

export namespace hitagi::render {
struct RenderView {
    math::vec3f camera_position = {};
    math::mat4f view            = math::mat4f::identity();
    math::mat4f projection      = math::mat4f::identity();
};

struct RenderDrawItem {
    std::shared_ptr<asset::Mesh>        mesh;
    math::mat4f                         transform = math::mat4f::identity();
    std::shared_ptr<asset::VertexArray> deformed_vertices;
    std::shared_ptr<const asset::SkinPose> skin_pose;

    std::vector<std::shared_ptr<asset::Material>> material_overrides;
    auto                                          SubMeshes() const { return asset::ResolveSubMeshes(*mesh, material_overrides); }

    static auto FromEntity(ecs::Entity entity) -> RenderDrawItem {
        RenderDrawItem item{.mesh      = entity.Get<asset::MeshComponent>().mesh,
                            .transform = entity.Get<asset::Transform>().world_matrix};
        item.material_overrides = entity.Get<asset::MeshComponent>().material_overrides;
        if (entity.Has<asset::SkinnedMesh>()) {
            item.deformed_vertices = entity.Get<asset::SkinnedMesh>().deformed_vertices;
            item.skin_pose = entity.Get<asset::SkinnedMesh>().pose;
            if (!item.deformed_vertices && !item.skin_pose) throw std::logic_error("Update the skinned scene before extracting draws");
        }
        return item;
    }
};

// A batch is a run in the original item/submesh draw order. Instance records
// keep their original indices; no transparent or multi-submesh reordering occurs.
struct RenderBatch {
    asset::Mesh::SubMesh sub_mesh;
    std::size_t          submesh_index  = 0;
    std::uint32_t        first_instance = 0;
    std::uint32_t        instance_count = 1;
};

// The predicate selects one renderer pass. Within that pass a material owns its
// pipeline, so material identity also preserves pipeline and parameter identity.
template <typename Item, typename Predicate>
auto BuildRenderBatches(std::span<const Item> items, Predicate participates) -> std::pmr::vector<RenderBatch> {
    if (items.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("Too many render instances");
    std::pmr::vector<RenderBatch> batches;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        if (!item.mesh || item.mesh->Empty()) continue;
        std::size_t submesh_index = 0;
        for (const auto& sub_mesh : item.SubMeshes()) {
            const auto ordinal = submesh_index++;
            if (!participates(sub_mesh.material)) continue;
            if (!batches.empty() && !item.deformed_vertices && !item.skin_pose) {
                auto&       previous = batches.back();
                const auto& first    = items[previous.first_instance];
                if (!first.deformed_vertices && !first.skin_pose && first.mesh == item.mesh &&
                    previous.submesh_index == ordinal && previous.sub_mesh.material == sub_mesh.material &&
                    std::size_t(previous.first_instance) + previous.instance_count == i) {
                    ++previous.instance_count;
                    continue;
                }
            }
            batches.push_back({.sub_mesh = sub_mesh, .submesh_index = ordinal, .first_instance = static_cast<std::uint32_t>(i)});
        }
    }
    return batches;
}

}  // namespace hitagi::render
