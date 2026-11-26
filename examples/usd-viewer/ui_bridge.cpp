module viewer;

import std;
import asset;
import math;
import physics;
import interop.magic_enum;

namespace hitagi::examples {

auto JsonString(std::string_view value) -> std::string {
    std::string result = "\"";
    for (const unsigned char c : value) {
        if (c == '"' || c == '\\') {
            result += '\\';
            result += c;
        } else if (c < 32)
            result += std::format("\\u{:04x}", c);
        else
            result += c;
    }
    return result + '"';
}

auto USDViewer::Snapshot() const -> std::string {
    std::string nodes  = "[";
    unsigned    meshes = 0, visible = 0, triangles = 0;
    std::string inspector = "null";
    for (const auto& node : m_TreeRows) {
        const bool  mesh_node = node.entity.Has<asset::MeshComponent>();
        unsigned    faces     = 0;
        std::string materials;
        if (mesh_node) {
            ++meshes;
            if (Visible(node.entity)) ++visible;
            const auto& mesh = node.entity.Get<asset::MeshComponent>().mesh;
            for (const auto& part : mesh->sub_meshes) {
                faces += static_cast<unsigned>(part.index_count / 3);
                if (part.material) {
                    if (!materials.empty()) materials += ", ";
                    materials += part.material->GetName();
                }
            }
            triangles += faces;
        }
        if (nodes.size() > 1) nodes += ',';
        nodes +=
            std::format(R"({{"id":{},"parent":{},"name":{},"depth":{},"mesh":{},"visible":{}}})", JsonString(EntityKey(node.entity)),
                        JsonString(EntityKey(node.entity.Get<asset::RelationShip>().parent)), JsonString(node.entity.Get<asset::MetaInfo>().name), node.depth, mesh_node, Visible(node.entity));
        if (node.entity == m_Selected) {
            const auto& transform = node.entity.Get<asset::Transform>();
            inspector             = std::format(
                R"({{"name":{},"path":{},"type":"{}","visible":{},"triangles":{},"materials":{},"position":[{},{},{}],"scale":[{},{},{}]}})",
                JsonString(node.entity.Get<asset::MetaInfo>().name), JsonString(node.path), mesh_node ? "Mesh" : "Transform", Visible(node.entity),
                faces, JsonString(materials), transform.position.x, transform.position.y,
                transform.position.z, transform.scaling.x, transform.scaling.y, transform.scaling.z);
        }
    }
    nodes += ']';
    double      animation_time = 0.0, animation_duration = 0.0;
    unsigned    physics_bodies = 0;
    bool        physics        = false;
    std::string solver         = "";
    if (m_Scene) for (auto entity : m_Scene->GetWorld().GetEntityManager().GetEntities<physics::CharacterPhysics>()) {
        {
            const auto& rig = entity.Get<physics::CharacterPhysics>();
            physics_bodies += static_cast<unsigned>(rig.bodies.size());
            solver  = "Jolt";
            physics = physics || rig.enabled;
        }
    }
    if (!m_AnimationPlayers.empty()) {
        const auto& player = m_AnimationPlayers.front().Get<asset::AnimationPlayer>();
        animation_time     = player.time;
        animation_duration = player.clip ? player.clip->GetDuration() : 0.0;
    }
    const auto& eye = m_Orbit.Eye();
    return std::format(
        R"({{"kind":"viewer","path":{},"file":{},"renderer":"{}","backend":{},"debug":{},"light":{},"selected":{},"nodes":{},"inspector":{},"meshes":{},"visible":{},"triangles":{},"error":{},"status":{},"eye":[{},{},{}],"animations":{},"playing":{},"animationTime":{},"animationDuration":{},"physicsBodies":{},"physics":{},"physicsBackend":{},"fps":{:.1f}}})",
        JsonString(m_Path.generic_string()), JsonString(m_Path.filename().string()),
        RendererName(m_Renderer), JsonString(magic_enum::enum_name(m_Resources.device.device_type)),
        static_cast<unsigned>(m_Debug), m_Light, JsonString(EntityKey(m_Selected)), nodes, inspector, meshes, visible,
        triangles, JsonString(m_Error), JsonString(m_Status), eye.x, eye.y, eye.z,
        m_AnimationPlayers.size(), m_Playing, animation_time, animation_duration, physics_bodies, physics, JsonString(solver), m_Fps);
}

}  // namespace hitagi::examples
