module viewer;
import std;
import gui;
import asset;
import math;
import physics;
import render;

namespace hitagi::examples {

void USDViewer::BuildUi() {
    using gui::Length;
    const auto  full  = Length::Grow();
    const float width = m_App.GetWindowWidth() / std::max(1.f, m_App.GetDpiRatio());

    // Neutral graphite / charcoal palette (UE5 / Blender 4 workstation style).
    const math::Color bg_seam{.055f, .055f, .055f, 1};       // #0E0E0E hard docked splitters
    const math::Color bg_chrome{.094f, .094f, .094f, 1};     // #181818 window toolbar / status bar
    const math::Color bg_tabbar{.082f, .082f, .082f, 1};     // #151515 pane tab strip
    const math::Color bg_panel{.118f, .118f, .118f, 1};      // #1E1E1E docked pane body
    const math::Color bg_subbar{.106f, .106f, .106f, 1};     // #1B1B1B viewport sub-toolbar
    const math::Color bg_section{.157f, .157f, .157f, 1};    // #282828 collapsible Details section header
    const math::Color bg_row_alt{.133f, .133f, .133f, 1};    // #222222 Outliner zebra row
    const math::Color bg_input{.071f, .071f, .071f, 1};      // #121212 recessed input / scrub field
    const math::Color border_dark{.040f, .040f, .040f, 1};   // #0A0A0A
    const math::Color border_subtle{.220f, .220f, .220f, 1}; // #383838
    const math::Color accent_bar{.255f, .475f, .705f, 1};    // #4179B4 muted engine steel-blue
    const math::Color text_primary{.865f, .865f, .865f, 1};  // #DCDCDC
    const math::Color text_muted{.565f, .565f, .565f, 1};    // #909090
    const math::Color text_dim{.400f, .400f, .400f, 1};      // #666666

    const gui::BoxStyle tray{
        .bg = {.078f, .078f, .078f, 1}, .border_color = {.165f, .165f, .165f, 1}, .border_width = 1, .corner_radius = {3, 3, 3, 3}};
    const gui::BoxStyle input_box{
        .bg = bg_input, .border_color = {.195f, .195f, .195f, 1}, .border_width = 1, .corner_radius = {2, 2, 2, 2}};
    const gui::UiOptions tool_btn{
        .layout       = {.height = Length::Px(22)},
        .box          = {.bg = {.185f, .185f, .185f, 1}, .bg_end = {.162f, .162f, .162f, 1}, .border_color = {.250f, .250f, .250f, 1}, .border_width = 1, .corner_radius = {2, 2, 2, 2}},
        .text         = {.font_size = 11, .color = text_primary, .align = gui::Align::Center},
        .text_padding = {7, 2}};
    const gui::UiOptions seg_btn{
        .layout       = {.height = Length::Px(20)},
        .box          = {.bg = {.155f, .155f, .155f, 1}, .border_color = {0, 0, 0, 0}, .border_width = 0, .corner_radius = {2, 2, 2, 2}},
        .text         = {.font_size = 11, .color = text_primary, .align = gui::Align::Center},
        .text_padding = {7, 1}};

    const auto command = [&](const char* id, std::string_view label, std::string_view action,
                             const gui::UiOptions& base, bool enabled = true, bool active = false, bool grow = false) {
        auto options    = base;
        options.enabled = enabled;
        options.active  = active;
        if (grow) options.layout.width = full;
        if (m_Gui.Button(id, label, options)) ApplyCommand(action);
    };
    const auto open = [&](const std::filesystem::path& path) { OpenScene(path); };

    const auto pane_tab_header = [&](std::string_view title, auto&& right_slot) {
        m_Gui.BeginRow({.width = full, .height = Length::Px(24), .padding = {.right = 6}, .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween},
                       {.bg = bg_tabbar});
        // Active docked tab with 2px steel-blue top accent bar.
        m_Gui.BeginColumn({.height = full}, {.bg = bg_panel});
        m_Gui.BeginRow({.width = full, .height = Length::Px(2)}, {.bg = accent_bar});
        m_Gui.End();
        m_Gui.BeginRow({.height = full, .padding = {.left = 10, .right = 12}, .align = gui::Align::Center});
        m_Gui.Label(title, {.font_size = 11, .color = text_primary});
        m_Gui.End();
        m_Gui.End();
        right_slot();
        m_Gui.End();
    };

    const auto section_header = [&](std::string_view title) {
        m_Gui.BeginRow({.width = full, .height = Length::Px(22), .padding = {.left = 8, .right = 8}, .align = gui::Align::Center},
                       {.bg = bg_section, .border_color = border_dark, .border_width = 1});
        m_Gui.Label(title, {.font_size = 10, .color = text_muted});
        m_Gui.End();
    };

    const auto wrap_text = [&](std::string_view text, float max_width, float font_size, math::Color color) {
        while (!text.empty()) {
            std::size_t end = 0, next = 0;
            while (next < text.size()) {
                ++next;
                while (next < text.size() && (static_cast<unsigned char>(text[next]) & 0xc0) == 0x80) ++next;
                if (end && m_TextShaper.MeasureText(text.substr(0, next), font_size).x > max_width) break;
                end = next;
            }
            m_Gui.Label(text.substr(0, end), {.font_size = font_size, .color = color});
            text.remove_prefix(end);
        }
    };

    m_Gui.BeginFrame();
    m_Gui.BeginColumn({.width = full, .height = full, .gap = 1}, {.bg = bg_seam});

    // ── Single-row Main Engine Toolbar (32px) ──────────────────────────────
    m_Gui.BeginRow({.width = full, .height = Length::Px(32), .padding = {.left = 8, .right = 8}, .gap = 8, .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween},
                   {.bg = bg_chrome});

    // Left: Engine badge + File actions
    m_Gui.BeginRow({.gap = 6, .align = gui::Align::Center});
    m_Gui.BeginRow({.height = Length::Px(20), .padding = {.left = 6, .right = 6}, .align = gui::Align::Center},
                   {.bg = {.14f, .14f, .14f, 1}, .border_color = {.24f, .24f, .24f, 1}, .border_width = 1, .corner_radius = {2, 2, 2, 2}});
    m_Gui.Label("HITAGI", {.font_size = 10, .color = accent_bar});
    m_Gui.End();
    m_Gui.BeginRow({.padding = gui::Insets::All(2), .gap = 2, .align = gui::Align::Center}, tray);
    auto open_btn   = seg_btn;
    open_btn.active = m_OpenPanel;
    if (m_Gui.Button("file.open", "Open USD", open_btn)) {
        m_OpenPanel = !m_OpenPanel;
        m_OpenPath  = m_Path.generic_string();
    }
    command("file.reload", "Reload", "reload", seg_btn);
    m_Gui.End();
    m_Gui.End();

    // Center: Transport & Physics controls
    m_Gui.BeginRow({.padding = gui::Insets::All(2), .gap = 2, .align = gui::Align::Center}, tray);
    command("animation.toggle", m_Playing ? "Pause" : "Play", "animation toggle", seg_btn, !m_AnimationPlayers.empty());
    command("animation.restart", "Restart", "animation restart", seg_btn, !m_AnimationPlayers.empty());
    bool has_physics = false, physics_enabled = false;
    if (m_Scene)
        for (auto entity : m_Scene->GetWorld().GetEntityManager().GetEntities<physics::CharacterPhysics>()) {
            has_physics = true;
            physics_enabled |= entity.Get<physics::CharacterPhysics>().enabled;
        }
    command("physics.toggle", physics_enabled ? "Physics On" : "Physics Off", "physics", seg_btn, has_physics, physics_enabled);
    m_Gui.End();

    // Right: Renderer & G-Buffer Debug segmented switches
    m_Gui.BeginRow({.gap = 6, .align = gui::Align::Center});
    m_Gui.BeginRow({.padding = gui::Insets::All(2), .gap = 2, .align = gui::Align::Center}, tray);
    command("renderer.pbr", "PBR", "renderer pbr", seg_btn, true, m_Renderer == RendererType::Pbr);
    command("renderer.toon", "Toon", "renderer toon", seg_btn, true, m_Renderer == RendererType::Toon);
    command("renderer.deferred", "Deferred", "renderer deferred", seg_btn, true, m_Renderer == RendererType::Deferred);
    m_Gui.End();
    m_Gui.BeginRow({.padding = gui::Insets::All(2), .gap = 2, .align = gui::Align::Center}, tray);
    const bool deferred = m_Renderer == RendererType::Deferred;
    command("debug.final", "Lit", "debug final", seg_btn, deferred, deferred && m_Debug == render::deferred::RenderGraphDebugView::Final);
    command("debug.normal", "Normal", "debug normal", seg_btn, deferred, deferred && m_Debug == render::deferred::RenderGraphDebugView::Normal);
    command("debug.roughness", "Roughness", "debug roughness", seg_btn, deferred, deferred && m_Debug == render::deferred::RenderGraphDebugView::Roughness);
    m_Gui.End();
    m_Gui.End();

    m_Gui.End();  // End Main Engine Toolbar

    // ── Optional Open USD Stage Drawer ─────────────────────────────────────
    if (m_OpenPanel) {
        const gui::BoxStyle drawer{
            .bg = {.145f, .145f, .145f, 1}, .border_color = border_subtle, .border_width = 1, .corner_radius = {3, 3, 3, 3}, .shadow_color = {0, 0, 0, .50f}, .shadow_blur = 10, .shadow_offset = {0, 3}};
        m_Gui.BeginColumn({.width = full, .padding = {.left = 10, .top = 8, .right = 10, .bottom = 8}, .margin = {.left = 6, .top = 4, .right = 6, .bottom = 4}, .gap = 6}, drawer);
        m_Gui.Label("OPEN USD STAGE", {.font_size = 10, .color = text_muted});
        m_Gui.BeginRow({.width = full, .gap = 6, .align = gui::Align::Center});
        m_Gui.TextField("file.path", m_OpenPath, {.layout = {.width = full, .height = Length::Px(26)}, .box = input_box, .text = {.font_size = 12, .color = text_primary}});
        auto confirm          = tool_btn;
        confirm.layout.height = Length::Px(26);
        confirm.active        = true;
        if (m_Gui.Button("file.confirm", "Open", confirm)) open(m_OpenPath);
        m_Gui.End();
        if (!m_Error.empty()) {
            m_Gui.BeginColumn({.width = full, .padding = {.left = 8, .top = 5, .right = 8, .bottom = 5}},
                              {.bg = {.27f, .09f, .09f, 1}, .border_color = {.55f, .20f, .20f, 1}, .border_width = 1, .corner_radius = {2, 2, 2, 2}});
            wrap_text(m_Error, width - 56, 11, {.98f, .62f, .62f, 1});
            m_Gui.End();
        }
        m_Gui.BeginRow({.gap = 6, .align = gui::Align::Center});
        m_Gui.Label("SAMPLES", {.font_size = 10, .color = text_dim});
        if (m_Gui.Button("sample.studio", "Studio", tool_btn)) open("examples/usd-viewer/assets/studio.usda");
        if (m_Gui.Button("sample.texture", "Texture", tool_btn)) open("tests/fixtures/pbr_texture_golden.usda");
        if (m_Gui.Button("sample.skinned", "Skinned", tool_btn)) open("examples/usd-viewer/assets/skinned.usda");
        m_Gui.End();
        m_Gui.End();
    }

    // ── Main Docked Workspace (Outliner | Viewport | Details) ──────────────
    m_Gui.BeginRow({.width = full, .height = full, .gap = 2});

    // Left Docked Pane: Outliner (236px)
    m_Gui.BeginColumn({.width = Length::Px(236), .height = full}, {.bg = bg_panel});
    pane_tab_header("Outliner", [&] {
        auto show_all          = tool_btn;
        show_all.layout.height = Length::Px(18);
        show_all.text.font_size = 10;
        show_all.text_padding  = {6, 1};
        if (m_Gui.Button("tree.show-all", "Show All", show_all)) {
            m_Search.clear();
            m_Collapsed.clear();
            ApplyCommand("show-all");
        }
    });
    // Compact filter bar
    m_Gui.BeginRow({.width = full, .padding = {.left = 6, .top = 5, .right = 6, .bottom = 5}},
                   {.bg = bg_subbar, .border_color = border_dark, .border_width = 1});
    m_Gui.TextField("tree.search", m_Search, {.layout = {.width = full, .height = Length::Px(24)}, .box = input_box, .text = {.font_size = 11, .color = text_primary}});
    m_Gui.End();

    // Alternating-row hierarchy tree
    m_Gui.BeginScrollArea("tree.scroll", {.layout = {.width = full, .height = full, .gap = 0}, .box = {}});
    const auto lowercase = [](std::string_view text) {
        std::string result(text);
        for (auto& c : result)
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        return result;
    };
    const auto search       = lowercase(m_Search);
    unsigned   hidden_depth = std::numeric_limits<unsigned>::max();
    unsigned   visible_row  = 0;
    for (const auto& node : m_TreeRows) {
        if (node.depth > hidden_depth) continue;
        hidden_depth               = std::numeric_limits<unsigned>::max();
        const auto             key = EntityKey(node.entity);
        const std::pmr::string stored_key(key);
        bool                   collapsed = m_Collapsed.contains(stored_key);
        const bool             children  = !node.entity.Get<asset::RelationShip>().GetChildren().empty();
        if (search.empty() && collapsed) hidden_depth = node.depth;
        const auto& name = node.entity.Get<asset::MetaInfo>().name;
        if (!search.empty() && !lowercase(name).contains(search)) continue;
        gui::UiOptions row_opt{
            .layout       = {.width = full, .height = Length::Px(22)},
            .box          = {.bg = (visible_row % 2 == 1) ? bg_row_alt : bg_panel, .corner_radius = {0, 0, 0, 0}},
            .text         = {.font_size = 11, .color = Visible(node.entity) ? text_primary : text_dim, .align = gui::Align::Start},
            .text_padding = {6, 1}};
        ++visible_row;
        const auto result = m_Gui.TreeRow("node:" + key, name, node.depth, node.entity == m_Selected, children, collapsed, row_opt);
        if (result.clicked) m_Selected = node.entity;
        if (result.toggle_collapse) {
            if (collapsed)
                m_Collapsed.erase(stored_key);
            else
                m_Collapsed.insert(stored_key);
            hidden_depth = collapsed ? std::numeric_limits<unsigned>::max() : node.depth;
        }
    }
    m_Gui.End();
    m_Gui.End();  // End Outliner Pane

    // Center Docked Pane: Viewport + Viewport Sub-Toolbar
    m_Gui.BeginColumn({.width = full, .height = full, .gap = 1}, {.bg = bg_seam});
    m_Gui.BeginRow({.width = full, .height = Length::Px(24), .padding = {.left = 8, .right = 6}, .gap = 6, .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween},
                   {.bg = bg_subbar});
    m_Gui.BeginRow({.gap = 6, .align = gui::Align::Center});
    m_Gui.Label("Perspective", {.font_size = 11, .color = text_muted});
    m_Gui.BeginRow({.padding = gui::Insets::All(1), .gap = 2, .align = gui::Align::Center}, tray);
    command("camera.home", "Home", "home", seg_btn);
    command("camera.fit", "Fit", "fit", seg_btn);
    command("camera.front", "Front", "view front", seg_btn);
    command("camera.right", "Right", "view right", seg_btn);
    m_Gui.End();
    m_Gui.End();
    m_Gui.BeginRow({.padding = gui::Insets::All(1), .gap = 2, .align = gui::Align::Center}, tray);
    command("light.down", "Light −", "light down", seg_btn);
    command("light.up", "+", "light up", seg_btn);
    m_Gui.End();
    m_Gui.End();
    // Viewport canvas fills 100% of remaining center pane cleanly.
    m_Gui.Viewport("viewport", {}, {.layout = {.width = full, .height = full}, .box = {}});
    m_Gui.End();  // End Viewport Pane

    // Right Docked Pane: Details (260px, hidden on compact widths < 900)
    if (width >= 900) {
        m_Gui.BeginColumn({.width = Length::Px(260), .height = full}, {.bg = bg_panel});
        pane_tab_header("Details", [] {});
        if (m_Selected.Valid()) {
            m_Gui.BeginScrollArea("inspector.scroll", {.layout = {.width = full, .height = full, .gap = 0}, .box = {}});
            const auto row       = std::ranges::find(m_TreeRows, m_Selected, &SceneTreeRow::entity);
            const bool mesh_node = m_Selected.Has<asset::MeshComponent>();

            // Object Identity Summary Strip
            m_Gui.BeginColumn({.width = full, .padding = {.left = 10, .top = 8, .right = 10, .bottom = 8}, .gap = 3},
                              {.bg = {.140f, .140f, .140f, 1}});
            m_Gui.BeginRow({.width = full, .gap = 6, .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween});
            wrap_text(m_Selected.Get<asset::MetaInfo>().name, 165, 13, {.94f, .94f, .94f, 1});
            m_Gui.BeginRow({.padding = {.left = 6, .top = 1, .right = 6, .bottom = 1}},
                           {.bg = mesh_node ? math::Color{.15f, .24f, .34f, 1} : math::Color{.22f, .20f, .28f, 1}, .border_color = {.28f, .38f, .50f, .5f}, .border_width = 1, .corner_radius = {2, 2, 2, 2}});
            m_Gui.Label(mesh_node ? "Mesh" : "Xform", {.font_size = 10, .color = {.78f, .86f, .96f, 1}});
            m_Gui.End();
            m_Gui.End();
            if (row != m_TreeRows.end()) wrap_text(row->path, 236, 10, text_muted);
            m_Gui.End();

            // Transform Property Section (UE5-style 3px colored axis bars)
            section_header("▾  TRANSFORM");
            const auto& transform  = m_Selected.Get<asset::Transform>();
            const auto  vector_row = [&](std::string_view label, const math::vec3f& value) {
                m_Gui.BeginRow({.width = full, .padding = {.left = 8, .top = 5, .right = 8, .bottom = 5}, .gap = 6, .align = gui::Align::Center});
                m_Gui.BeginRow({.width = Length::Px(54), .align = gui::Align::Center});
                m_Gui.Label(label, {.font_size = 11, .color = text_muted});
                m_Gui.End();
                m_Gui.BeginRow({.width = full, .gap = 3});
                const std::array axis_colors{
                    math::Color{.784f, .235f, .235f, 1},  // X Red
                    math::Color{.302f, .651f, .212f, 1},  // Y Green
                    math::Color{.212f, .471f, .816f, 1},  // Z Blue
                };
                for (unsigned axis = 0; axis < 3; ++axis) {
                    m_Gui.BeginRow({.width = full, .height = Length::Px(22), .align = gui::Align::Center}, input_box);
                    // 3px solid colored axis edge bar (UE5 / Blender style)
                    m_Gui.BeginRow({.width = Length::Px(3), .height = full}, {.bg = axis_colors[axis], .corner_radius = {2, 0, 0, 2}});
                    m_Gui.End();
                    m_Gui.BeginRow({.width = full, .padding = {.left = 5, .right = 4}, .align = gui::Align::Center});
                    m_Gui.Label(std::format("{:.2f}", value[axis]), {.font_size = 11, .color = text_primary});
                    m_Gui.End();
                    m_Gui.End();
                }
                m_Gui.End();
                m_Gui.End();
            };
            vector_row("Location", transform.position);
            vector_row("Scale", transform.scaling);

            // Geometry & Material Section
            if (mesh_node) {
                unsigned         faces = 0;
                std::pmr::string materials;
                for (const auto& part : m_Selected.Get<asset::MeshComponent>().mesh->sub_meshes) {
                    faces += static_cast<unsigned>(part.index_count / 3);
                    if (part.material) {
                        if (!materials.empty()) materials += ", ";
                        materials += part.material->GetName();
                    }
                }
                section_header("▾  MESH & MATERIALS");
                m_Gui.BeginRow({.width = full, .padding = {.left = 8, .top = 5, .right = 8, .bottom = 4}, .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween});
                m_Gui.Label("Triangles", {.font_size = 11, .color = text_muted});
                m_Gui.BeginRow({.padding = {.left = 6, .top = 2, .right = 6, .bottom = 2}}, input_box);
                m_Gui.Label(std::to_string(faces), {.font_size = 11, .color = text_primary});
                m_Gui.End();
                m_Gui.End();
                m_Gui.BeginRow({.width = full, .padding = {.left = 8, .top = 4, .right = 8, .bottom = 6}, .gap = 6, .align = gui::Align::Start});
                m_Gui.BeginRow({.width = Length::Px(64)});
                m_Gui.Label("Materials", {.font_size = 11, .color = text_muted});
                m_Gui.End();
                m_Gui.BeginColumn({.width = full, .padding = {.left = 6, .top = 3, .right = 6, .bottom = 3}}, input_box);
                wrap_text(materials.empty() ? "None" : std::string_view(materials), 156, 11, text_primary);
                m_Gui.End();
                m_Gui.End();
            }

            m_Gui.End();  // End scrollable inspector properties

            // Pinned Bottom Action Strip
            m_Gui.BeginRow({.width = full, .padding = {.left = 8, .top = 6, .right = 8, .bottom = 6}, .gap = 6},
                           {.bg = bg_subbar, .border_color = border_dark, .border_width = 1});
            auto action_btn          = tool_btn;
            action_btn.layout.height = Length::Px(24);
            command("selection.frame", "Frame", "fit", action_btn, true, true, true);
            command("selection.visibility", Visible(m_Selected) ? "Hide" : "Show", "visibility", action_btn, true, false, true);
            m_Gui.End();
        } else {
            m_Gui.BeginColumn({.width = full, .padding = gui::Insets::All(12)});
            m_Gui.Label("Select an object in Outliner to inspect.", {.font_size = 11, .color = text_dim});
            m_Gui.End();
        }
        m_Gui.End();  // End Details Pane
    }

    m_Gui.End();  // End Main Docked Workspace

    // ── Bottom Engine Status Bar (22px) ────────────────────────────────────
    unsigned meshes = 0, triangles = 0;
    for (const auto& node : m_TreeRows) {
        if (!node.entity.Has<asset::MeshComponent>()) continue;
        ++meshes;
        for (const auto& part : node.entity.Get<asset::MeshComponent>().mesh->sub_meshes)
            triangles += static_cast<unsigned>(part.index_count / 3);
    }
    m_Gui.BeginRow({.width = full, .height = Length::Px(22), .padding = {.left = 8, .right = 8}, .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween},
                   {.bg = bg_tabbar});
    auto status = std::format("{}  |  {}", m_Path.filename().string(), m_Status);
    while (!status.empty() && m_TextShaper.MeasureText(status, 10).x > width - 260) {
        auto end = status.size() - 1;
        while (end && (static_cast<unsigned char>(status[end]) & 0xc0) == 0x80) --end;
        status.resize(end);
    }
    m_Gui.Label(status, {.font_size = 10, .color = text_muted});
    m_Gui.Label(std::format("{} Meshes  |  {} Tris  |  {:.1f} FPS", meshes, triangles, m_Fps), {.font_size = 10, .color = text_muted});
    m_Gui.End();

    m_Gui.End();  // End Root

    m_Gui.SetActive("renderer.pbr", m_Renderer == RendererType::Pbr);
    m_Gui.SetActive("renderer.toon", m_Renderer == RendererType::Toon);
    m_Gui.SetActive("renderer.deferred", m_Renderer == RendererType::Deferred);
    m_Gui.SetActive("debug.final", m_Renderer == RendererType::Deferred && m_Debug == render::deferred::RenderGraphDebugView::Final);
    m_Gui.SetActive("debug.normal", m_Renderer == RendererType::Deferred && m_Debug == render::deferred::RenderGraphDebugView::Normal);
    m_Gui.SetActive("debug.roughness", m_Renderer == RendererType::Deferred && m_Debug == render::deferred::RenderGraphDebugView::Roughness);
    m_Gui.EndFrame();

    m_Controls.clear();
    for (const auto& [id, control] : m_Gui.Controls()) m_Controls.emplace(id, UiControl{.rect = control.rect, .enabled = control.enabled});
    for (const auto& node : m_TreeRows) {
        if (node.entity.Get<asset::RelationShip>().GetChildren().empty()) continue;
        const auto key = EntityKey(node.entity);
        if (const auto found = m_Controls.find("node:" + key); found != m_Controls.end()) {
            auto control = found->second;
            control.rect.x += node.depth * 16.f;
            control.rect.z = 20;
            m_Controls.emplace("collapse:" + key, control);
        }
    }
    m_Viewport = m_Controls.at("viewport").rect;
}

}  // namespace hitagi::examples
