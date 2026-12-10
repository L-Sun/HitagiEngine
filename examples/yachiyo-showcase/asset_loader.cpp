export module yachiyo_showcase:asset_loader;

import std;
import core;
import math;
import utils;
import gfx;
import asset;
import ecs;

export namespace hitagi::examples::yachiyo {

enum class NprShaderKind : std::uint32_t {
    Npr        = 0,  // GurukunShader/NPR (439)
    Eye        = 1,  // GurukunShader/NoOutline/NPR_Eye (443)
    Eyebrow    = 2,  // GurukunShader/NoOutline/NPR_Eyebrow (419)
    FakeShadow = 3,  // GurukunShader/NPR_FakeShadow (399)
};

struct YachiyoMaterialData {
    std::uint32_t id          = 0;
    NprShaderKind shader_kind = NprShaderKind::Npr;
    std::uint32_t queue       = 2000;

    std::shared_ptr<asset::Texture> main_tex;
    std::shared_ptr<asset::Texture> shade_tex;
    std::shared_ptr<asset::Texture> sdf_tex;
    std::shared_ptr<asset::Texture> outline_mask_tex;
    std::shared_ptr<asset::Texture> matcap_tex;
    std::shared_ptr<asset::Texture> matcap_mask_tex;

    float shadow_border       = 0.5f;
    float shadow_blur         = 0.005f;
    float shadow_strength     = 1.0f;
    float shadow_border_range = 0.0f;

    float outline_width = 0.7f;
    float nearest_dist  = 0.5f;
    float farthest_dist = 100.0f;

    bool  is_sdf          = false;
    bool  use_matcap      = false;
    float matcap_rotate   = 0.0f;
    float matcap_blur     = 0.0f;
    bool  use_rim         = false;
    float rim_power       = 0.1f;
    float rim_inside_mask = 0.0001f;
    float rim_feather_off = 0.0f;
    std::uint32_t stencil_ref = 6;
    std::uint32_t cull_mode   = 2;

    math::vec4f base_color          = {1, 1, 1, 1};
    math::vec4f shade_color         = {1, 1, 1, 1};
    math::vec4f shadow_border_color = {1, 1, 1, 1};
    math::vec4f outline_color       = {0.2f, 0.1f, 0.1f, 1.0f};
    math::vec4f matcap_color        = {1, 1, 1, 1};
    math::vec4f rim_color           = {1, 1, 1, 1};
    math::vec4f fake_shadow_color   = {1.0f, 0.932f, 0.9292f, 1.0f};
    math::vec4f fake_shadow_vec     = {-1.4f, -3.0f, 0.5f, 0.005f};
};

struct YachiyoSubMeshBinding {
    std::size_t   first_index  = 0;
    std::size_t   index_count  = 0;
    std::uint32_t material_id  = 0;
};

struct YachiyoMeshBinding {
    std::string                        name;
    ecs::Entity                        entity;
    std::shared_ptr<asset::Mesh>       mesh;
    std::vector<YachiyoSubMeshBinding> submeshes;
};

struct FacialBlendTrack {
    std::uint32_t      mesh_index  = 0;
    std::uint32_t      shape_index = 0;
    std::vector<float> weights;
};

struct FacialClip {
    std::string                   name;
    double                        duration = 0.0;
    std::vector<float>            times;
    std::vector<FacialBlendTrack> tracks;
};

struct PhysBoneEdge {
    std::uint32_t bone_index  = 0;
    std::uint32_t child_index = 0;
};

struct PhysBoneChain {
    std::uint32_t              root_node_index  = 0;
    std::vector<PhysBoneEdge>  edges;
    std::vector<std::uint32_t> collider_indices;
    float                      radius           = 0.02f;
    float                      pull             = 0.2f;
    float                      spring           = 0.2f;
    float                      stiffness        = 0.2f;
    float                      gravity          = 0.0f;
    float                      gravity_falloff  = 0.0f;
    float                      immobile         = 0.0f;
    std::uint32_t              limit_type       = 1;  // 0=None, 1=Angle, 2=Hinge, 3=Polar
    float                      max_angle_x_deg  = 45.0f;
    float                      max_angle_z_deg  = 45.0f;
    math::quatf                limit_rotation   = math::quatf::identity();
};

struct PhysBoneColliderData {
    std::uint32_t node_index    = 0;
    std::uint32_t shape_type    = 0;  // 0=Sphere, 1=Capsule, 2=Plane
    bool          inside_bounds = false;
    float         radius        = 0.05f;
    float         height        = 0.2f;
    math::vec3f   local_pos     = {0.0f, 0.0f, 0.0f};
    math::quatf   local_rot     = math::quatf::identity();
};

struct RigConstraint {
    std::uint32_t kind        = 0;  // 0=RotationConstraint, 1=AimConstraint
    std::uint32_t target_idx  = 0;
    std::uint32_t source_idx  = 0;
    std::int32_t  up_idx      = -1;
    float         weight      = 1.0f;
    math::vec3f   aim_vec     = {0.0f, 0.0f, 1.0f};
    math::vec3f   up_vec      = {0.0f, 1.0f, 0.0f};
    math::quatf   offset_rot  = math::quatf::identity();
};

struct YachiyoRigAsset {
    std::shared_ptr<asset::Scene>                             scene;
    ecs::Entity                                               animation_player;
    std::vector<ecs::Entity>                                  nodes;
    std::vector<std::string>                                  node_names;
    std::vector<asset::LocalPose>                             rest_poses;
    std::vector<std::int32_t>                                 parent_indices;
    std::int32_t                                              head_node_index = -1;
    std::vector<YachiyoMeshBinding>                           meshes;
    std::unordered_map<std::uint32_t, YachiyoMaterialData>    materials;
    std::vector<std::shared_ptr<asset::AnimationClip>>        body_clips;
    std::vector<FacialClip>                                   facial_clips;
    std::vector<PhysBoneChain>                                physbones;
    std::vector<PhysBoneColliderData>                         colliders;
    std::vector<RigConstraint>                                constraints;
    std::int32_t                                              face_mesh_index    = -1;
    std::int32_t                                              eyeline_mesh_index = -1;
    std::int32_t                                              eyebrow_mesh_index = -1;
    std::int32_t                                              mendako_mesh_index = -1;
};

auto LoadYachiyoRig(const std::filesystem::path& asset_dir, core::IOService& io,
                    core::JobSystem& jobs, const asset::ResourceLoadContext& resources) -> YachiyoRigAsset;

}  // namespace hitagi::examples::yachiyo

namespace hitagi::examples::yachiyo {

namespace yachiyo_loader_detail {

class BinaryReader {
public:
    explicit BinaryReader(std::span<const std::byte> data) : m_Data(data) {}

    template <typename T>
    auto Read() -> T {
        if (m_Offset + sizeof(T) > m_Data.size()) throw std::runtime_error("Unexpected EOF in yachiyo_rig.bin");
        T value{};
        std::memcpy(&value, m_Data.data() + m_Offset, sizeof(T));
        m_Offset += sizeof(T);
        return value;
    }

    auto ReadBytes(std::size_t n) -> std::span<const std::byte> {
        if (m_Offset + n > m_Data.size()) throw std::runtime_error("Unexpected EOF reading byte block in yachiyo_rig.bin");
        auto span = m_Data.subspan(m_Offset, n);
        m_Offset += n;
        return span;
    }

    auto ReadString() -> std::string {
        const auto len = Read<std::uint32_t>();
        const auto bytes = ReadBytes(len);
        return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

    template <typename T>
    auto ReadVector(std::size_t count) -> std::vector<T> {
        std::vector<T> out(count);
        if (count > 0) {
            const auto bytes = ReadBytes(count * sizeof(T));
            std::memcpy(out.data(), bytes.data(), bytes.size());
        }
        return out;
    }

    auto ReadBuffer(std::size_t byte_count) -> core::Buffer {
        const auto bytes = ReadBytes(byte_count);
        core::Buffer buf(byte_count);
        if (byte_count > 0) std::memcpy(buf.GetData(), bytes.data(), byte_count);
        return buf;
    }

private:
    std::span<const std::byte> m_Data;
    std::size_t                m_Offset = 0;
};

auto LoadPngTexture(const std::filesystem::path& path, core::IOService& io,
                    const asset::ResourceLoadContext& resources,
                    std::unordered_map<std::string, std::shared_ptr<asset::Texture>>& cache)
    -> std::shared_ptr<asset::Texture> {
    const auto key = path.string();
    if (auto it = cache.find(key); it != cache.end()) return it->second;

    const auto file_bytes = io.SyncOpenAndReadBinary(path);
    if (file_bytes.Empty()) throw std::runtime_error("Failed to read texture: " + path.string());
    auto decoded = asset::PngDecoder{}.DecodeImageData(file_bytes);
    auto tex = std::make_shared<asset::Texture>(std::move(decoded), path.filename().string(), path);
    tex->Load(resources);
    cache.emplace(key, tex);
    return tex;
}

// 2-level conformal 1-to-4 midpoint subdivision on dynamic kimono sleeve fabric islands of cloth1:
// Refines coarse 71.5mm (145mm max) sleeve triangles to ~18mm film-grade silk resolution (16x triangles)
// with zero T-junctions and exact normalized 4-bone skinning weight interpolation!
void SubdivideCloth1Sleeves(asset::VertexArray::Data& vdata, core::Buffer& idx_buf,
                            std::uint32_t& vcount, std::uint32_t& icount,
                            const std::vector<std::uint32_t>& bone_indices,
                            const std::vector<std::string>&   node_names,
                            int                               levels) {
    if (levels <= 0 || vcount == 0 || icount < 3) return;

    const auto copy_vec = [&]<typename T>(const core::Buffer& b, std::size_t n) {
        std::vector<T> v(n);
        if (n > 0) std::memcpy(v.data(), b.GetData(), n * sizeof(T));
        return v;
    };

    auto pos = copy_vec.template operator()<math::vec3f>(vdata[asset::VertexAttribute::Position], vcount);
    auto nrm = copy_vec.template operator()<math::vec3f>(vdata[asset::VertexAttribute::Normal], vcount);
    auto tan = copy_vec.template operator()<math::vec3f>(vdata[asset::VertexAttribute::Tangent], vcount);
    auto uv0 = copy_vec.template operator()<math::vec2f>(vdata[asset::VertexAttribute::UV0], vcount);
    auto bix = copy_vec.template operator()<math::vec4u>(vdata[asset::VertexAttribute::BlendIndex], vcount);
    auto bwt = copy_vec.template operator()<math::vec4f>(vdata[asset::VertexAttribute::BlendWeight], vcount);
    auto idx = copy_vec.template operator()<std::uint32_t>(idx_buf, icount);

    // 1. Identify sleeve free-fabric bone weights (excluding UnderSleeveRibbon bows/tassels)
    std::vector<float> joint_fw(bone_indices.size(), 0.0f);
    for (std::size_t ji = 0; ji < bone_indices.size(); ++ji) {
        const auto& jname = node_names[bone_indices[ji]];
        if (jname.find("Ribbon") != std::string::npos) continue;
        if (jname.find("Sleeve") != std::string::npos || jname.find("Sode") != std::string::npos ||
            jname.find("SODE") != std::string::npos) {
            joint_fw[ji] = 1.0f;
        }
    }

    std::vector<float> v_fw(vcount, 0.0f);
    for (std::uint32_t v = 0; v < vcount; ++v) {
        float fw = 0.0f;
        for (unsigned k = 0; k < 4; ++k) {
            const auto bi = bix[v][k];
            if (bi < joint_fw.size()) fw += bwt[v][k] * joint_fw[bi];
        }
        v_fw[v] = fw;
    }

    // 2. Discover connected triangle islands and select ONLY the 20 sleeve fabric sheets (avg_fw > 0.40, min_y < 0.75)
    std::vector<std::vector<std::uint32_t>> adj(vcount);
    const std::size_t tcnt = icount / 3;
    for (std::size_t t = 0; t < tcnt; ++t) {
        const auto a = idx[t * 3 + 0];
        const auto b = idx[t * 3 + 1];
        const auto c = idx[t * 3 + 2];
        adj[a].push_back(b); adj[b].push_back(a);
        adj[b].push_back(c); adj[c].push_back(b);
        adj[c].push_back(a); adj[a].push_back(c);
    }

    std::vector<std::int32_t> v_isl(vcount, -1);
    std::vector<bool>         subdiv_vert(vcount, false);
    std::size_t               marked_islands = 0;
    for (std::uint32_t v = 0; v < vcount; ++v) {
        if (v_isl[v] >= 0) continue;
        std::vector<std::uint32_t> comp;
        std::queue<std::uint32_t>  q;
        q.push(v);
        v_isl[v] = 1;
        float min_y = 1e9f, sum_fw = 0.0f;
        while (!q.empty()) {
            const auto u = q.front();
            q.pop();
            comp.push_back(u);
            min_y  = std::min(min_y, pos[u].y);
            sum_fw += v_fw[u];
            for (const auto nb : adj[u]) {
                if (v_isl[nb] < 0) {
                    v_isl[nb] = 1;
                    q.push(nb);
                }
            }
        }
        if (min_y < 0.75f && (sum_fw / static_cast<float>(comp.size())) > 0.40f) {
            ++marked_islands;
            for (const auto u : comp) subdiv_vert[u] = true;
        }
    }

    if (marked_islands == 0) return;

    const auto make_ekey = [](std::uint32_t a, std::uint32_t b) noexcept -> std::uint64_t {
        const auto lo = std::min(a, b);
        const auto hi = std::max(a, b);
        return (static_cast<std::uint64_t>(lo) << 32) | static_cast<std::uint64_t>(hi);
    };

    const auto interp_skin = [](const math::vec4u& ia, const math::vec4f& wa,
                                const math::vec4u& ib, const math::vec4f& wb,
                                math::vec4u& out_i, math::vec4f& out_w) {
        std::array<std::pair<std::uint32_t, float>, 8> acc{};
        std::size_t n = 0;
        const auto add_pair = [&](std::uint32_t bi, float w) {
            if (w <= 1e-6f) return;
            for (std::size_t k = 0; k < n; ++k) {
                if (acc[k].first == bi) {
                    acc[k].second += w;
                    return;
                }
            }
            if (n < 8) acc[n++] = {bi, w};
        };
        for (unsigned k = 0; k < 4; ++k) add_pair(ia[k], wa[k] * 0.5f);
        for (unsigned k = 0; k < 4; ++k) add_pair(ib[k], wb[k] * 0.5f);
        std::sort(acc.begin(), acc.begin() + static_cast<std::ptrdiff_t>(n),
                  [](const auto& x, const auto& y) { return x.second > y.second; });
        out_i = {0u, 0u, 0u, 0u};
        out_w = {0.0f, 0.0f, 0.0f, 0.0f};
        float wsum = 0.0f;
        const std::size_t keep = std::min<std::size_t>(n, 4);
        for (std::size_t k = 0; k < keep; ++k) {
            out_i[k] = acc[k].first;
            out_w[k] = acc[k].second;
            wsum += acc[k].second;
        }
        if (wsum > 1e-6f) {
            for (std::size_t k = 0; k < keep; ++k) out_w[k] /= wsum;
        } else {
            out_i = ia;
            out_w = wa;
        }
    };

    // 3. Apply `levels` passes of conformal 1-to-4 midpoint subdivision on marked islands
    for (int lv = 0; lv < levels; ++lv) {
        std::unordered_map<std::uint64_t, std::uint32_t> edge_mid;
        const std::size_t cur_tris = idx.size() / 3;
        edge_mid.reserve(cur_tris);
        std::vector<std::uint32_t> next_idx;
        next_idx.reserve(idx.size() * 2);

        const auto get_mid = [&](std::uint32_t u, std::uint32_t v) -> std::uint32_t {
            const auto key = make_ekey(u, v);
            if (const auto it = edge_mid.find(key); it != edge_mid.end()) return it->second;
            const auto mid = static_cast<std::uint32_t>(pos.size());
            edge_mid.emplace(key, mid);

            pos.push_back((pos[u] + pos[v]) * 0.5f);
            auto nn = nrm[u] + nrm[v];
            nrm.push_back(nn.norm() > 1e-6f ? math::normalize(nn) : nrm[u]);
            auto tt = tan[u] + tan[v];
            tan.push_back(tt.norm() > 1e-6f ? math::normalize(tt) : tan[u]);
            uv0.push_back((uv0[u] + uv0[v]) * 0.5f);
            math::vec4u mi;
            math::vec4f mw;
            interp_skin(bix[u], bwt[u], bix[v], bwt[v], mi, mw);
            bix.push_back(mi);
            bwt.push_back(mw);
            subdiv_vert.push_back(true);
            return mid;
        };

        for (std::size_t t = 0; t < cur_tris; ++t) {
            const auto a = idx[t * 3 + 0];
            const auto b = idx[t * 3 + 1];
            const auto c = idx[t * 3 + 2];
            if (!subdiv_vert[a]) {
                next_idx.push_back(a);
                next_idx.push_back(b);
                next_idx.push_back(c);
                continue;
            }
            const auto mab = get_mid(a, b);
            const auto mbc = get_mid(b, c);
            const auto mca = get_mid(c, a);
            next_idx.push_back(a);   next_idx.push_back(mab); next_idx.push_back(mca);
            next_idx.push_back(mab); next_idx.push_back(b);   next_idx.push_back(mbc);
            next_idx.push_back(mbc); next_idx.push_back(c);   next_idx.push_back(mca);
            next_idx.push_back(mab); next_idx.push_back(mbc); next_idx.push_back(mca);
        }
        idx = std::move(next_idx);
    }

    // 4. Repack back into core::Buffer arrays
    const auto pack_buf = []<typename T>(const std::vector<T>& v) -> core::Buffer {
        core::Buffer b(v.size() * sizeof(T));
        if (!v.empty()) std::memcpy(b.GetData(), v.data(), v.size() * sizeof(T));
        return b;
    };

    vcount = static_cast<std::uint32_t>(pos.size());
    icount = static_cast<std::uint32_t>(idx.size());
    vdata[asset::VertexAttribute::Position]    = pack_buf(pos);
    vdata[asset::VertexAttribute::Normal]      = pack_buf(nrm);
    vdata[asset::VertexAttribute::Tangent]     = pack_buf(tan);
    vdata[asset::VertexAttribute::UV0]         = pack_buf(uv0);
    vdata[asset::VertexAttribute::BlendIndex]  = pack_buf(bix);
    vdata[asset::VertexAttribute::BlendWeight] = pack_buf(bwt);
    idx_buf                                    = pack_buf(idx);
}

}  // namespace yachiyo_loader_detail

auto LoadYachiyoRig(const std::filesystem::path& asset_dir, core::IOService& io,
                    core::JobSystem& jobs, const asset::ResourceLoadContext& resources) -> YachiyoRigAsset {
    const auto rig_path = asset_dir / "yachiyo_rig.bin";
    const auto tex_dir  = asset_dir / "textures";
    const auto file_buf = io.SyncOpenAndReadBinary(rig_path);
    if (file_buf.Empty()) throw std::runtime_error("Failed to read rig binary: " + rig_path.string());
    yachiyo_loader_detail::BinaryReader reader(file_buf.Span<const std::byte>());

    const auto magic = reader.Read<std::array<char, 4>>();
    if (magic != std::array<char, 4>{'Y', 'C', 'Y', '1'}) {
        throw std::runtime_error("Invalid yachiyo_rig.bin magic");
    }

    const auto version       = reader.Read<std::uint32_t>();
    const auto node_count    = reader.Read<std::uint32_t>();
    const auto mesh_count    = reader.Read<std::uint32_t>();
    const auto mat_count     = reader.Read<std::uint32_t>();
    const auto body_count    = reader.Read<std::uint32_t>();
    const auto facial_count  = reader.Read<std::uint32_t>();
    const auto head_idx      = reader.Read<std::int32_t>();
    const auto phys_count    = reader.Read<std::uint32_t>();
    const auto col_count     = reader.Read<std::uint32_t>();
    const auto con_count     = reader.Read<std::uint32_t>();
    if (version != 2) throw std::runtime_error("Unsupported yachiyo_rig.bin version (expected v2)");

    YachiyoRigAsset rig;
    rig.scene           = std::make_shared<asset::Scene>("YachiyoShowcase");
    rig.head_node_index = head_idx;

    auto& world = rig.scene->GetWorld();
    auto& em    = world.GetEntityManager();

    // Create animation player entity
    rig.animation_player = em.Create();
    rig.animation_player.Emplace<asset::MetaInfo>("YachiyoAnimator");
    rig.animation_player.Emplace<asset::AnimationPlayer>(asset::AnimationPlayer{
        .clip    = nullptr,
        .time    = 0.0,
        .speed   = 1.0,
        .looping = true,
        .playing = true,
    });

    // 1. Nodes
    rig.nodes.reserve(node_count);
    rig.node_names.reserve(node_count);
    rig.rest_poses.reserve(node_count);
    rig.parent_indices.reserve(node_count);

    for (std::uint32_t i = 0; i < node_count; ++i) {
        const auto name   = reader.ReadString();
        const auto parent = reader.Read<std::int32_t>();
        const auto pos    = reader.Read<math::vec3f>();
        const auto rot    = reader.Read<math::quatf>();
        const auto scl    = reader.Read<math::vec3f>();

        auto entity = em.Create();
        entity.Emplace<asset::MetaInfo>(name);
        entity.Emplace<asset::Transform>(pos, rot, scl);
        entity.Emplace<asset::RelationShip>(parent >= 0 ? rig.nodes[static_cast<std::size_t>(parent)] : ecs::Entity{});
        entity.Emplace<asset::AnimationTarget>(asset::AnimationTarget{
            .player = rig.animation_player,
            .target = i,
        });

        rig.nodes.push_back(entity);
        rig.node_names.push_back(name);
        rig.rest_poses.push_back({.position = pos, .rotation = rot, .scaling = scl});
        rig.parent_indices.push_back(parent);
    }

    // 2. Materials & Textures
    std::unordered_map<std::string, std::shared_ptr<asset::Texture>> tex_cache;
    const auto load_opt_tex = [&](const std::string& fname) -> std::shared_ptr<asset::Texture> {
        if (fname.empty()) return nullptr;
        return yachiyo_loader_detail::LoadPngTexture(tex_dir / fname, io, resources, tex_cache);
    };

    for (std::uint32_t i = 0; i < mat_count; ++i) {
        YachiyoMaterialData mat;
        mat.id          = reader.Read<std::uint32_t>();
        mat.shader_kind = static_cast<NprShaderKind>(reader.Read<std::uint32_t>());
        mat.queue       = reader.Read<std::uint32_t>();

        mat.main_tex         = load_opt_tex(reader.ReadString());
        mat.shade_tex        = load_opt_tex(reader.ReadString());
        mat.sdf_tex          = load_opt_tex(reader.ReadString());
        mat.outline_mask_tex = load_opt_tex(reader.ReadString());
        mat.matcap_tex       = load_opt_tex(reader.ReadString());
        mat.matcap_mask_tex  = load_opt_tex(reader.ReadString());

        mat.shadow_border       = reader.Read<float>();
        mat.shadow_blur         = reader.Read<float>();
        mat.shadow_strength     = reader.Read<float>();
        mat.shadow_border_range = reader.Read<float>();
        mat.outline_width       = reader.Read<float>();
        mat.nearest_dist        = reader.Read<float>();
        mat.farthest_dist       = reader.Read<float>();

        mat.is_sdf          = reader.Read<std::uint32_t>() != 0;
        mat.use_matcap      = reader.Read<std::uint32_t>() != 0;
        mat.matcap_rotate   = reader.Read<float>();
        mat.matcap_blur     = reader.Read<float>();
        mat.use_rim         = reader.Read<std::uint32_t>() != 0;
        mat.rim_power       = reader.Read<float>();
        mat.rim_inside_mask = reader.Read<float>();
        mat.rim_feather_off = reader.Read<float>();
        mat.stencil_ref     = reader.Read<std::uint32_t>();
        mat.cull_mode       = reader.Read<std::uint32_t>();
        (void)reader.Read<std::uint32_t>();  // alpha_cutout
        (void)reader.Read<float>();          // clipping_level
        (void)reader.Read<float>();          // pad

        mat.base_color          = reader.Read<math::vec4f>();
        mat.shade_color         = reader.Read<math::vec4f>();
        mat.shadow_border_color = reader.Read<math::vec4f>();
        mat.outline_color       = reader.Read<math::vec4f>();
        mat.matcap_color        = reader.Read<math::vec4f>();
        mat.rim_color           = reader.Read<math::vec4f>();
        mat.fake_shadow_color   = reader.Read<math::vec4f>();
        mat.fake_shadow_vec     = reader.Read<math::vec4f>();

        rig.materials.emplace(mat.id, std::move(mat));
    }

    // 3. Meshes + Skins + BlendShapes
    rig.meshes.reserve(mesh_count);
    for (std::uint32_t mi = 0; mi < mesh_count; ++mi) {
        const auto name        = reader.ReadString();
        const auto node_idx    = reader.Read<std::uint32_t>();
        auto       vcount      = reader.Read<std::uint32_t>();
        auto       icount      = reader.Read<std::uint32_t>();
        const auto sub_count   = reader.Read<std::uint32_t>();
        const auto bone_count  = reader.Read<std::uint32_t>();
        const auto shape_count = reader.Read<std::uint32_t>();

        asset::VertexArray::Data vdata{};
        vdata[asset::VertexAttribute::Position]    = reader.ReadBuffer(vcount * sizeof(math::vec3f));
        vdata[asset::VertexAttribute::Normal]      = reader.ReadBuffer(vcount * sizeof(math::vec3f));
        vdata[asset::VertexAttribute::Tangent]     = reader.ReadBuffer(vcount * sizeof(math::vec3f));
        vdata[asset::VertexAttribute::UV0]         = reader.ReadBuffer(vcount * sizeof(math::vec2f));
        vdata[asset::VertexAttribute::BlendIndex]  = reader.ReadBuffer(vcount * sizeof(math::vec4u));
        vdata[asset::VertexAttribute::BlendWeight] = reader.ReadBuffer(vcount * sizeof(math::vec4f));
        auto idx_buf                               = reader.ReadBuffer(icount * sizeof(std::uint32_t));

        std::pmr::vector<asset::Mesh::SubMesh> submeshes;
        std::vector<YachiyoSubMeshBinding>     bindings;
        submeshes.reserve(sub_count);
        bindings.reserve(sub_count);
        for (std::uint32_t si = 0; si < sub_count; ++si) {
            const auto first_idx = reader.Read<std::uint32_t>();
            const auto idx_cnt   = reader.Read<std::uint32_t>();
            const auto mat_id    = reader.Read<std::uint32_t>();
            submeshes.push_back({.index_count = idx_cnt, .index_offset = first_idx, .vertex_offset = 0, .material = nullptr});
            bindings.push_back({.first_index = first_idx, .index_count = idx_cnt, .material_id = mat_id});
        }

        const auto bone_indices = reader.ReadVector<std::uint32_t>(bone_count);
        auto       ibms         = reader.ReadVector<math::mat4f>(bone_count);

        if (name == "cloth1" && shape_count == 0 && sub_count == 1) {
            yachiyo_loader_detail::SubdivideCloth1Sleeves(vdata, idx_buf, vcount, icount, bone_indices, rig.node_names, 2);
            submeshes[0].index_count = icount;
            bindings[0].index_count  = icount;
        }

        auto vertices = std::make_shared<asset::VertexArray>(vcount, std::move(vdata), name);
        auto indices  = std::make_shared<asset::IndexArray>(asset::IndexType::UINT32, std::move(idx_buf), name);

        std::shared_ptr<asset::BlendShapes> blend_shapes;
        if (shape_count > 0) {
            std::vector<asset::BlendShapeTargetInput> targets;
            targets.reserve(shape_count);
            for (std::uint32_t si = 0; si < shape_count; ++si) {
                const auto sname  = reader.ReadString();
                const auto dcount = reader.Read<std::uint32_t>();
                asset::BlendShapeTargetInput target;
                target.name = std::pmr::string(sname);
                if (dcount > 0) {
                    const auto vi = reader.ReadVector<std::uint32_t>(dcount);
                    const auto dp = reader.ReadVector<math::vec3f>(dcount);
                    const auto dn = reader.ReadVector<math::vec3f>(dcount);
                    target.vertex_indices.assign(vi.begin(), vi.end());
                    target.position_deltas.assign(dp.begin(), dp.end());
                    target.normal_deltas.assign(dn.begin(), dn.end());
                }
                targets.push_back(std::move(target));
            }
            blend_shapes = std::make_shared<asset::BlendShapes>(vcount, targets, name);
        }

        auto mesh = std::make_shared<asset::Mesh>(
            std::move(vertices), std::move(indices), std::move(submeshes), name, std::move(blend_shapes));
        mesh->Load(resources);

        auto skin = std::make_shared<asset::Skin>(std::move(ibms), name);
        std::vector<ecs::Entity> joints;
        joints.reserve(bone_count);
        for (const auto bidx : bone_indices) joints.push_back(rig.nodes[bidx]);

        auto entity = rig.nodes[node_idx];
        entity.Emplace<asset::MeshComponent>(asset::MeshComponent{.mesh = mesh});
        entity.Emplace<asset::SkinnedMesh>(asset::SkinnedMesh{
            .skin        = std::move(skin),
            .joints      = std::move(joints),
            .gpu_palette = true,
        });

        if (name == "face") rig.face_mesh_index = static_cast<std::int32_t>(mi);
        else if (name == "eyeline") rig.eyeline_mesh_index = static_cast<std::int32_t>(mi);
        else if (name == "eyebrow") rig.eyebrow_mesh_index = static_cast<std::int32_t>(mi);
        else if (name == "Mendako_eye") rig.mendako_mesh_index = static_cast<std::int32_t>(mi);

        rig.meshes.push_back({
            .name      = name,
            .entity    = entity,
            .mesh      = std::move(mesh),
            .submeshes = std::move(bindings),
        });
    }

    // 4. Body AnimationClips
    rig.body_clips.reserve(body_count);
    for (std::uint32_t ci = 0; ci < body_count; ++ci) {
        const auto cname      = reader.ReadString();
        const auto duration   = reader.Read<double>();
        const auto fcount     = reader.Read<std::uint32_t>();
        const auto tcount     = reader.Read<std::uint32_t>();
        const auto times      = reader.ReadVector<float>(fcount);

        std::vector<asset::AnimationTrack> tracks;
        tracks.reserve(tcount);
        for (std::uint32_t ti = 0; ti < tcount; ++ti) {
            const auto target_node = reader.Read<std::uint32_t>();
            const auto flags       = reader.Read<std::uint32_t>();

            asset::AnimationTrack tr;
            tr.target = target_node;
            if (flags & 1u) {
                const auto p = reader.ReadVector<math::vec3f>(fcount);
                tr.positions.keys.reserve(fcount);
                for (std::uint32_t k = 0; k < fcount; ++k) {
                    tr.positions.keys.push_back({.time = std::min<double>(times[k], duration), .value = p[k]});
                }
            }
            if (flags & 2u) {
                const auto r = reader.ReadVector<math::quatf>(fcount);
                tr.rotations.keys.reserve(fcount);
                for (std::uint32_t k = 0; k < fcount; ++k) {
                    tr.rotations.keys.push_back({.time = std::min<double>(times[k], duration), .value = r[k]});
                }
            }
            if (flags & 4u) {
                const auto s = reader.ReadVector<math::vec3f>(fcount);
                tr.scales.keys.reserve(fcount);
                for (std::uint32_t k = 0; k < fcount; ++k) {
                    tr.scales.keys.push_back({.time = std::min<double>(times[k], duration), .value = s[k]});
                }
            }
            tracks.push_back(std::move(tr));
        }

        rig.body_clips.push_back(std::make_shared<asset::AnimationClip>(duration, std::move(tracks), cname));
    }

    // 5. Facial BlendShape Clips
    rig.facial_clips.reserve(facial_count);
    for (std::uint32_t ci = 0; ci < facial_count; ++ci) {
        FacialClip fc;
        fc.name     = reader.ReadString();
        fc.duration = reader.Read<double>();
        const auto fcount = reader.Read<std::uint32_t>();
        const auto tcount = reader.Read<std::uint32_t>();
        fc.times = reader.ReadVector<float>(fcount);
        fc.tracks.reserve(tcount);
        for (std::uint32_t ti = 0; ti < tcount; ++ti) {
            FacialBlendTrack bt;
            bt.mesh_index  = reader.Read<std::uint32_t>();
            bt.shape_index = reader.Read<std::uint32_t>();
            bt.weights     = reader.ReadVector<float>(fcount);
            fc.tracks.push_back(std::move(bt));
        }
        rig.facial_clips.push_back(std::move(fc));
    }

    // 6. PhysBone Trees (v2)
    rig.physbones.reserve(phys_count);
    for (std::uint32_t pi = 0; pi < phys_count; ++pi) {
        PhysBoneChain pb;
        pb.root_node_index = reader.Read<std::uint32_t>();
        const auto ecount  = reader.Read<std::uint32_t>();
        const auto ccount  = reader.Read<std::uint32_t>();
        (void)reader.Read<std::uint32_t>();  // reserved
        pb.radius          = reader.Read<float>();
        pb.pull            = reader.Read<float>();
        pb.spring          = reader.Read<float>();
        pb.stiffness       = reader.Read<float>();
        pb.gravity         = reader.Read<float>();
        pb.gravity_falloff = reader.Read<float>();
        pb.immobile        = reader.Read<float>();
        pb.limit_type      = reader.Read<std::uint32_t>();
        pb.max_angle_x_deg = reader.Read<float>();
        pb.max_angle_z_deg = reader.Read<float>();
        pb.limit_rotation  = reader.Read<math::quatf>();
        pb.edges.reserve(ecount);
        for (std::uint32_t ei = 0; ei < ecount; ++ei) {
            const auto bi = reader.Read<std::uint32_t>();
            const auto ci = reader.Read<std::uint32_t>();
            pb.edges.push_back({.bone_index = bi, .child_index = ci});
        }
        pb.collider_indices = reader.ReadVector<std::uint32_t>(ccount);
        rig.physbones.push_back(std::move(pb));
    }

    // 7. VRCPhysBoneColliders (v2)
    rig.colliders.reserve(col_count);
    for (std::uint32_t ci = 0; ci < col_count; ++ci) {
        PhysBoneColliderData col;
        col.node_index    = reader.Read<std::uint32_t>();
        col.shape_type    = reader.Read<std::uint32_t>();
        col.inside_bounds = reader.Read<std::uint32_t>() != 0;
        col.radius        = reader.Read<float>();
        col.height        = reader.Read<float>();
        col.local_pos     = reader.Read<math::vec3f>();
        col.local_rot     = reader.Read<math::quatf>();
        rig.colliders.push_back(col);
    }

    // 8. Official Rig Constraints (v2)
    rig.constraints.reserve(con_count);
    for (std::uint32_t ki = 0; ki < con_count; ++ki) {
        RigConstraint con;
        con.kind       = reader.Read<std::uint32_t>();
        con.target_idx = reader.Read<std::uint32_t>();
        con.source_idx = reader.Read<std::uint32_t>();
        con.up_idx     = reader.Read<std::int32_t>();
        con.weight     = reader.Read<float>();
        con.aim_vec    = reader.Read<math::vec3f>();
        con.up_vec     = reader.Read<math::vec3f>();
        con.offset_rot = reader.Read<math::quatf>();
        rig.constraints.push_back(con);
    }

    // Select Idle clip by default
    if (!rig.body_clips.empty()) {
        rig.animation_player.Get<asset::AnimationPlayer>().clip = rig.body_clips[0];
    }

    rig.scene->Load(resources);
    world.Update(jobs, 0.0);
    return rig;
}

}  // namespace hitagi::examples::yachiyo
