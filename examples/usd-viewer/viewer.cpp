module;
#include "interop/tracy_macros.hpp"

export module viewer:application;
import interop.tracy;

import std;
import core;
import platform;
import asset;
import ecs;
import engine;
import math;
import hid;
import gfx;
import gui;
import render;
import editor;

import :options;
import :scene;
import :camera;

export namespace hitagi::examples {

// Flattened scene-tree presentation; ECS remains the authority for hierarchy and names.
struct SceneTreeRow {
    ecs::Entity entity;
    std::string path; // UI command/display path only, never used for ancestry.
    unsigned depth = 0;
};

struct EntityViewState {
    // Last observed ECS topology, used only to invalidate derived view caches.
    ecs::Entity observed_parent;
    std::string observed_name;
    std::vector<ecs::Entity> observed_children;
    bool observed = false;
    bool hidden = false;
    bool visible = true;
    math::AABBf bounds;
    math::AABBf local_bounds;
    std::shared_ptr<const asset::VertexArray> bounds_vertices;
};

struct UiControl {
    math::vec4f rect;
    bool        enabled = true;
};

class USDViewer final {
public:
    USDViewer(platform::PlatformHost& app, asset::ResourceLoadContext resources, core::IOService& file_io,
              core::JobSystem& job_system, SceneImportService& importer, render::RenderContext& rendering,
              render::pbr::PbrRenderer& pbr, render::toon::ToonRenderer& toon, render::deferred::DeferredRenderer& deferred,
              const std::filesystem::path& path, RendererType renderer, bool deterministic = false);
    void ConfigureSchedule(ecs::Schedule& schedule);
    void SetRenderer(RendererType renderer);
    void FinishFrame();

    // Layout and snapshots let the replay driver inspect actual UI/GPU results.
    auto Controls() const -> const std::map<std::string, UiControl>& { return m_Controls; }
    auto Snapshot() const -> std::string;
    auto Capture() -> asset::ImageData;
    auto FrameIndex() const noexcept { return m_Frame; }
    auto FrameTimings() const noexcept -> const std::array<double, 4>& { return m_FrameTimings; }
    void SetVisibilityQueryBypass(bool enabled) { m_BypassVisibilityQuery = enabled; }
    void SetGpuPalette(bool enabled) {
        m_GpuPalette = enabled;
        if (!m_Scene) return;
        for (auto entity : m_Scene->GetWorld().GetEntityManager().GetEntities<asset::SkinnedMesh>())
            entity.Get<asset::SkinnedMesh>().gpu_palette = enabled;
    }
    // Test-only reference path for controlled CPU/GPU skinning comparisons.
    void SetCpuSkinningReference(bool enabled) {
        if (!m_Scene) return;
        for (auto entity : m_Scene->GetWorld().GetEntityManager().GetEntities<asset::SkinnedMesh>())
            entity.Get<asset::SkinnedMesh>().cpu_deformation = enabled;
    }


private:
    void                                  PrepareFrame();
    void                                  UpdateScene();
    void                                  PublishFrame();
    void                                  Measure(unsigned phase);
    std::chrono::steady_clock::time_point m_PhaseStart;
    void                                  OpenScene(const std::filesystem::path& path);
    void                                  IndexScene(ecs::Entity entity, std::string parent, unsigned depth);
    void                                  RefreshSceneView();
    void                                  UpdateVisibility();
    auto                                  EntityKey(ecs::Entity entity) const -> std::string;
    void                                  UpdateBounds();
    void                                  ApplyCommand(std::string_view command);
    void                                  BuildUi();
    void                                  RenderFrame();
    auto                                  BuildFrame(rg::RenderGraph& graph, rg::TextureHandle output) -> rg::TextureHandle;
    auto                                  Visible(ecs::Entity entity) const -> bool;

    platform::PlatformHost&               m_App;
    asset::ResourceLoadContext            m_Resources;
    core::IOService&                      m_FileIO;
    core::JobSystem&                      m_Jobs;
    SceneImportService&                   m_Importer;
    std::shared_ptr<asset::Scene>         m_Scene;
    std::vector<SceneTreeRow>             m_TreeRows;
    std::unordered_map<ecs::Entity, EntityViewState> m_ViewStates;
    std::uint64_t                         m_SceneRevision = 0;
    std::filesystem::path                 m_Path;
    math::AABBf                           m_Bounds;
    asset::CameraComponent                m_Camera{};
    OrbitController                       m_Orbit;
    ecs::Entity                           m_Selected;
    std::string                           m_Error;
    std::string                           m_Status = "Ready";
    std::string                           m_Search, m_OpenPath;
    std::pmr::set<std::pmr::string>        m_Collapsed;
    bool                                  m_OpenPanel = false;
    float                                 m_Light = 1.0f;
    std::uint64_t                         m_Frame = 0;
    std::array<double, 4>                 m_FrameTimings{};
    std::chrono::steady_clock::time_point m_FpsSampleStart{};
    unsigned                              m_FpsSampleFrames = 0;
    double                                m_Fps             = 0.0;
    std::vector<ecs::Entity>              m_AnimationPlayers;
    bool                                  m_Playing           = true;
    bool                                  m_Deterministic     = false;
    bool                                  m_BypassVisibilityQuery = false;
    bool                                  m_GpuPalette = false;
    std::chrono::steady_clock::time_point m_LastAnimationTick = std::chrono::steady_clock::now();

    RendererType                           m_Renderer = RendererType::Pbr;
    render::deferred::RenderGraphDebugView m_Debug    = render::deferred::RenderGraphDebugView::Final;
    render::RenderContext&                 m_Rendering;
    render::pbr::PbrRenderer&              m_Pbr;
    render::toon::ToonRenderer&            m_Toon;
    render::deferred::DeferredRenderer&    m_Deferred;

    gui::GlyphAtlas                  m_GlyphAtlas;
    gui::GlyphAtlasTextShaper        m_TextShaper{m_GlyphAtlas};
    gui::UiContext                   m_Gui;
    gui::UiRenderer                  m_GuiDraw;
    math::vec4f                      m_Viewport{};
    std::map<std::string, UiControl> m_Controls;
};

// Installs the viewer without hiding its service dependencies.
struct USDViewerPlugin {
    platform::PlatformHost&    platform;
    asset::ResourceLoadContext resources;
    core::IOService&           files;
    core::JobSystem&           jobs;
    asset::AssetService&       assets;
    std::filesystem::path      scene;
    RendererType               renderer;
    bool                       deterministic = false;
    void                       Build(App& app) const {
        app.AddPlugin(UsdImportPlugin{.assets = assets, .jobs = jobs, .usd = MakeSceneImportPolicy()});
        app.AddPlugin(render::RenderPlugin{
            .device      = resources.device,
            .queues      = resources.queues,
            .bindings    = resources.bindings,
            .window      = &platform,
            .clear_color = math::Color(0.067f, 0.082f, 0.11f, 1.0f),
        });
        app.AddPlugins(render::pbr::PbrPlugin{.resources = resources},
                       render::toon::ToonPlugin{.resources = resources},
                       render::deferred::DeferredPlugin{.resources = resources, .files = files});
        auto& render_world = app.GetWorld().GetResource<render::RenderApp>().app.GetWorld();
        auto& viewer       = app.GetWorld().RegisterSystem<USDViewer>(
            platform, resources, files, jobs, app.GetWorld().GetResource<SceneImportService>(), render_world.GetResource<render::RenderContext>(),
            render_world.GetResource<render::pbr::PbrRenderer>(), render_world.GetResource<render::toon::ToonRenderer>(),
            render_world.GetResource<render::deferred::DeferredRenderer>(), scene, renderer, deterministic);
        app.GetWorld().BorrowResource(viewer);
        render_world.AddTask("Viewer.Publish", [&viewer] { viewer.FinishFrame(); }, FrameStage::Last);
    }
};

}  // namespace hitagi::examples

namespace hitagi::examples {

auto LoadViewerFonts(core::IOService& files) -> std::shared_ptr<const gui::IFontRasterizer> {
    auto font = std::make_shared<gui::FreeTypeFontRasterizer>();
    for (const auto* path : {"engine://fonts/NotoSansSC-Regular.otf", "engine://fonts/NotoSansJP-Regular.otf", "engine://fonts/Hasklig-Regular.otf"})
        font->AddFont(files.SyncOpenAndReadBinary(path));
    return font;
}

USDViewer::USDViewer(platform::PlatformHost& app, asset::ResourceLoadContext resources, core::IOService& file_io,
                     core::JobSystem& job_system, SceneImportService& importer, render::RenderContext& rendering,
                     render::pbr::PbrRenderer& pbr, render::toon::ToonRenderer& toon, render::deferred::DeferredRenderer& deferred,
                     const std::filesystem::path& path, RendererType renderer, bool deterministic)
    : m_App(app),
      m_Resources(resources),
      m_FileIO(file_io),
      m_Jobs(job_system),
      m_Importer(importer),
      m_Deterministic(deterministic),
      m_Rendering(rendering),
      m_Pbr(pbr),
      m_Toon(toon),
      m_Deferred(deferred),
      m_GlyphAtlas(2048, 2048, LoadViewerFonts(file_io)),
      m_Gui(app, &m_TextShaper, {.desktop = true, .single_step = deterministic}),
      m_GuiDraw(resources.device, resources.bindings, resources.shader_compiler) {
    SetRenderer(renderer);
    OpenScene(path);
}

void USDViewer::SetRenderer(RendererType renderer) {
    m_Renderer = renderer;
    m_Debug    = render::deferred::RenderGraphDebugView::Final;
    m_Status   = std::format("{} renderer", RendererName(renderer));
}

void USDViewer::ConfigureSchedule(ecs::Schedule& schedule) {
    schedule.Request("Viewer.Input", [this] { PrepareFrame(); }, FrameStage::PreUpdate);
    schedule.Request("Viewer.Scene", [this] { UpdateScene(); }, FrameStage::Update);
    schedule.Request("Viewer.Render", [this] { RenderFrame(); }, FrameStage::Render);
}

void USDViewer::FinishFrame() {
    Measure(2);
    PublishFrame();
}

void USDViewer::Measure(unsigned phase) {
    const auto end        = std::chrono::steady_clock::now();
    m_FrameTimings[phase] = std::chrono::duration<double, std::milli>(end - m_PhaseStart).count();
    m_PhaseStart          = end;
}

void USDViewer::PrepareFrame() {
    ZoneScopedNS("Viewer.PrepareFrame", 0);
    m_PhaseStart = std::chrono::steady_clock::now();
    ++m_Frame;
    BuildUi();
    Measure(0);
}

void USDViewer::UpdateScene() {
    ZoneScopedNS("Viewer.UpdateScene", 0);
    const auto   now     = std::chrono::steady_clock::now();
    const double elapsed = m_Deterministic ? 1.0 / 60.0 : std::chrono::duration<double>(now - m_LastAnimationTick).count();
    m_LastAnimationTick  = now;
    if (m_Scene && !m_AnimationPlayers.empty() && m_Playing) {
        m_Scene->GetWorld().Update(m_Jobs, elapsed);
    }
    if (m_Scene) {
        RefreshSceneView();
        UpdateBounds();
    }
    const auto& input = m_App.GetInputState();
    if (!m_Gui.WantsTextInput()) {
        if (input.GetBoolNew(hid::VirtualKeyCode::KEY_F)) ApplyCommand("fit");
        if (input.GetBoolNew(hid::VirtualKeyCode::KEY_TAB))
            SetRenderer(m_Renderer == RendererType::Pbr ? RendererType::Toon : m_Renderer == RendererType::Toon ? RendererType::Deferred
                                                                                                                : RendererType::Pbr);
        if (input.GetBoolNew(hid::VirtualKeyCode::KEY_ESCAPE)) m_Selected = {};
    }
    if (m_Scene && m_Viewport.z > 0 && m_Viewport.w > 0) {
        const auto rect = m_Gui.DisplayRect(m_Viewport);
        m_Orbit.Update(m_Camera, input, rect.z / rect.w, rect.w,
                       !m_Gui.WantsTextInput() && !m_Gui.ConsumedWheel() && m_Gui.PointerIn(m_Viewport));
    }
    Measure(1);
}

void USDViewer::PublishFrame() {
    ZoneScopedNS("Viewer.PublishFrame", 0);
    // Average completed frame intervals, including event pumping and present waits.
    // Wall-clock metrics stay unavailable during deterministic replay.
    if (!m_Deterministic) {
        const auto completed = std::chrono::steady_clock::now();
        if (m_FpsSampleStart == std::chrono::steady_clock::time_point{}) {
            m_FpsSampleStart = completed;
        } else {
            ++m_FpsSampleFrames;
            const double seconds = std::chrono::duration<double>(completed - m_FpsSampleStart).count();
            if (seconds >= 0.5) {
                m_Fps             = m_FpsSampleFrames / seconds;
                m_FpsSampleFrames = 0;
                m_FpsSampleStart  = completed;
            }
        }
    }
    Measure(3);
}

}  // namespace hitagi::examples
