module;
#include "interop/tracy_macros.hpp"

export module miku_showcase:app;
import interop.tracy;
import interop.magic_enum;

import std;
import core;
import platform;
import asset;
import audio;
import ecs;
import engine;
import math;
import hid;
import gfx;
import gui;
import render;
import physics;
#if !defined(__ANDROID__)
import editor;
#endif

import :expression;
import :cs_protocol;
import :cs_client;
import :acoustic_viz;
#if !defined(__ANDROID__)
import :tts_plugin;
import :cs_server;
import :llm_bridge;
#endif

export namespace hitagi::examples::miku {

enum struct CameraPreset : std::uint8_t {
    CloseUp = 0,
    Bust,
    FullBody,
};

struct UiControl {
    math::vec4f rect{};
    bool        enabled = true;
};

struct OrbitCamera {
    math::vec3f target{0.0f, 1.76f, 0.0f};
    float       yaw      = 0.0f;
    float       pitch    = 0.03f;
    float       distance = 0.56f;
    float       fov_rad  = 0.55f;

    auto Eye() const noexcept -> math::vec3f {
        const float cp = std::cos(pitch);
        return target + math::vec3f{std::sin(yaw) * cp, std::sin(pitch), std::cos(yaw) * cp} * distance;
    }
    auto LookDirection() const noexcept -> math::vec3f { return target - Eye(); }
    void SetPreset(CameraPreset preset, float eye_height = 1.79f) noexcept {
        switch (preset) {
            case CameraPreset::CloseUp:
                target   = {0.0f, eye_height, 0.04f};
                yaw      = 0.0f;
                pitch    = 0.02f;
                distance = 0.64f;
                fov_rad  = 0.50f;
                break;
            case CameraPreset::Bust:
                target   = {0.0f, eye_height - 0.09f, 0.0f};
                yaw      = 0.06f;
                pitch    = 0.03f;
                distance = 1.32f;
                fov_rad  = 0.56f;
                break;
            case CameraPreset::FullBody:
                target   = {0.0f, eye_height * 0.575f, 0.0f};
                yaw      = 0.10f;
                pitch    = 0.04f;
                distance = eye_height * 1.96f;
                fov_rad  = 0.65f;
                break;
        }
    }
};

#if !defined(__ANDROID__)
auto MakeMikuToonMaterial(const asset::Material& source,
                          const std::pmr::vector<asset::MaterialPass>& opaque_passes,
                          const std::pmr::vector<asset::MaterialPass>& transparent_passes) -> std::shared_ptr<asset::Material>;
#endif

class MikuShowcase final {
public:
    MikuShowcase(platform::PlatformHost& app, asset::ResourceLoadContext resources, core::IOService& file_io,
                 core::JobSystem& job_system, render::RenderContext& rendering, render::toon::ToonRenderer& toon,
                 const std::filesystem::path& scene_path, bool deterministic = false,
                 bool enable_llm = false, int web_port = 18391,
                 audio::AudioDevice* audio_device = nullptr,
                 std::string server_host = {}, std::uint16_t server_port = 18392,
                 std::string server_token = {}, std::string cloudflare_host = {}
#if !defined(__ANDROID__)
                 , MikuTtsService* tts = nullptr
#endif
    );

    void ConfigureSchedule(ecs::Schedule& schedule);
    void FinishFrame();

    auto Facial() noexcept -> FacialController& { return m_Facial; }
    auto Facial() const noexcept -> const FacialController& { return m_Facial; }
    auto CsClient() noexcept -> MikuCsClient& { return m_CsClient; }
    void SetShowAcoustics(bool show) noexcept { m_ShowAcoustics = show; }
    bool ShowAcoustics() const noexcept { return m_ShowAcoustics; }
    void SetAcousticSnapshotOverride(std::shared_ptr<const AcousticSnapshot> snap, float playhead_norm = -1.0f) {
        m_AcousticOverride         = std::move(snap);
        m_AcousticOverridePlayhead = playhead_norm;
        ++m_AcousticOverrideRev;
    }
    void SetAcousticRangeSelection(float start_norm, float end_norm, std::string tag = "pop", std::string feedback = {}) {
        const double dur = (m_AcousticOverride && m_AcousticOverride->duration_ms > 0.0) ? (m_AcousticOverride->duration_ms * 0.001) : 1.0;
        m_SelStartSec    = (start_norm >= 0.0f) ? (static_cast<double>(start_norm) * dur) : -1.0;
        m_SelEndSec      = (end_norm >= 0.0f) ? (static_cast<double>(end_norm) * dur) : -1.0;
        m_IssueTag       = std::move(tag);
        m_LocalFeedback  = std::move(feedback);
    }
#if !defined(__ANDROID__)
    auto Tts() noexcept -> MikuTtsService* { return m_Tts; }
    auto LlmBridge() noexcept -> LiveLlmBridge& { return m_LlmBridge; }
#endif
    void SetBilingualSubtitle(std::string user_prompt, std::string zh_translation) {
        m_LastUserPrompt = std::move(user_prompt);
        m_SubtitleZh     = std::move(zh_translation);
    }
    void SetCameraPreset(CameraPreset preset) noexcept {
        m_CameraPreset = preset;
        m_Orbit.SetPreset(preset, m_EyeHeightY);
        m_TargetYaw   = m_Orbit.yaw;
        m_TargetPitch = m_Orbit.pitch;
    }
    void SetOrbitYaw(float yaw) noexcept {
        m_Orbit.yaw = yaw;
        m_TargetYaw = yaw;
    }
    auto GetCameraPreset() const noexcept -> CameraPreset { return m_CameraPreset; }
    void SetPhysicsEnabled(bool enabled) noexcept;
    bool PhysicsEnabled() const noexcept { return m_PhysicsEnabled; }
    void SetAnimationPlaying(bool playing) noexcept { m_AnimationPlaying = playing; }
    bool AnimationPlaying() const noexcept { return m_AnimationPlaying; }

    auto Controls() const noexcept -> const std::map<std::string, UiControl>& { return m_Controls; }
    auto ViewportRect() const noexcept -> math::vec4f { return m_Viewport; }
    auto ViewportDisplayRect() const -> math::vec4f { return m_Gui.DisplayRect(m_Viewport); }
    auto FrameIndex() const noexcept -> std::uint64_t { return m_Frame; }
    auto Snapshot() const -> std::string;
    auto Capture() -> asset::ImageData;

private:
    void LoadMikuScene(const std::filesystem::path& path);
    void PrepareFrame();
    void UpdateScene();
    void BuildUi();
    void RenderFrame();
    auto BuildFrame(rg::RenderGraph& graph, rg::TextureHandle output) -> rg::TextureHandle;
    bool CanSpeakScript() const noexcept;
    bool IsScriptActive() const noexcept { return m_VoicedScriptPlaying || m_Facial.ScriptPlaying(); }
    void StartScript();
    void StopScript(bool interrupt_audio = true);
    void SubmitChatPrompt(std::string prompt);

    platform::PlatformHost&     m_App;
    asset::ResourceLoadContext  m_Resources;
    core::IOService&            m_FileIO;
    core::JobSystem&            m_Jobs;
    render::RenderContext&      m_Rendering;
    render::toon::ToonRenderer& m_Toon;
    std::filesystem::path       m_ScenePath;
    bool                        m_Deterministic = false;

    std::shared_ptr<asset::Scene> m_Scene;
    ecs::Entity                   m_NeckJoint{};
    ecs::Entity                   m_NeckWJoint{};
    ecs::Entity                   m_HeadJoint{};
    ecs::Entity                   m_LeftEyeJoint{};
    ecs::Entity                   m_RightEyeJoint{};
    ecs::Entity                   m_LeftEyeBackJoint{};
    ecs::Entity                   m_RightEyeBackJoint{};

    FacialController m_Facial;
    CameraPreset     m_CameraPreset     = CameraPreset::CloseUp;
    OrbitCamera      m_Orbit{};
    float            m_TargetYaw        = 0.0f;
    float            m_TargetPitch      = 0.03f;
    float            m_EyeHeightY       = 1.79f;
    bool             m_PhysicsEnabled   = true;
    bool             m_AnimationPlaying = true;
    float            m_LightIntensity   = 1.05f;
    std::uint64_t    m_Frame            = 0;
    double           m_Fps              = 0.0;
    unsigned         m_FpsFrames        = 0;
    std::chrono::steady_clock::time_point m_LastTick{};
    std::chrono::steady_clock::time_point m_FpsStart{};

    gui::GlyphAtlas                  m_GlyphAtlas;
    gui::GlyphAtlasTextShaper        m_TextShaper{m_GlyphAtlas};
    gui::UiContext                   m_Gui;
    gui::UiRenderer                  m_GuiDraw;
    math::vec4f                      m_Viewport{};
    std::map<std::string, UiControl> m_Controls;
    bool                             m_DraggingOrbit = false;
    bool                             m_DrawerOpen    = false;
    math::vec2f                      m_LastMouse{};

    MikuCsClient                            m_CsClient;
    std::string                             m_ServerHostEdit;
    bool                                    m_ShowAcoustics = true;
    AcousticCanvasRenderer                  m_AcousticViz;
    std::shared_ptr<const AcousticSnapshot> m_AcousticOverride;
    std::uint64_t                           m_AcousticOverrideRev      = 0;
    float                                   m_AcousticOverridePlayhead = -1.0f;
    double                                  m_AcousticHoverSec         = -1.0;
    double                                  m_SelStartSec              = -1.0;
    double                                  m_SelEndSec                = -1.0;
    enum struct RangeDragMode : std::uint8_t { None = 0, Pan, New, LeftHandle, RightHandle, Move };
    RangeDragMode                           m_SelDragMode              = RangeDragMode::None;
    bool                                    m_MarkMode                 = false;
    bool                                    m_HoldRefActive            = false;
    float                                   m_TimelinePxPerSec         = 0.0f;
    float                                   m_TimelineScrollSec        = 0.0f;
    float                                   m_TimelineCanvasHeight     = 0.0f;
    bool                                    m_DraggingTimelineHeight   = false;
    bool                                    m_TimelineHeightDragged    = false;
    float                                   m_HeightDragStartY         = 0.0f;
    float                                   m_HeightDragStartH         = 0.0f;
    float                                   m_PanStartMouseX           = 0.0f;
    float                                   m_PanStartScrollSec        = 0.0f;
    double                                  m_SelAnchorSec             = -1.0;
    double                                  m_SelDragStartS            = -1.0;
    double                                  m_SelDragStartE            = -1.0;
    int                                     m_InspectorTab             = 0;
    std::string                             m_IssueTag                 = "pop";
    std::string                             m_IssueNote;
    std::string                             m_LocalFeedback;
#if !defined(__ANDROID__)
    MikuTtsService*                         m_Tts = nullptr;
    LiveLlmBridge                           m_LlmBridge;
    std::string                             m_SynthInput               = "こんにちは！ミクだよ、よろしくね！";
#endif
    std::string     m_ChatInput;
    float           m_ImeLiftDp = 0.0f;
    std::string     m_LastUserPrompt;
    std::string     m_SubtitleZh;
    bool            m_VoicedScriptPlaying    = false;
    bool            m_VoicedScriptDispatched = false;
    std::size_t     m_VoicedScriptIndex      = 0;
    double          m_VoicedScriptPauseSec   = 0.0;
    double          m_VoicedScriptWaitMinSec = 0.0;
};

struct MikuShowcasePlugin {
    platform::PlatformHost&    platform;
    asset::ResourceLoadContext resources;
    core::IOService&           files;
    core::JobSystem&           jobs;
    std::filesystem::path      scene_path    = "temp/miku-expression/miku_expression.usda";
    bool                       deterministic = false;
    bool                       enable_llm    = false;
    int                        web_port      = 18391;
    std::string                server_host;
    std::uint16_t              server_port     = 18392;
    std::string                server_token;
    std::string                cloudflare_host;
    bool                       supersampling =
#if defined(__ANDROID__)
        false;
#else
        true;
#endif

    void Build(App& app) const {
        app.AddPlugin(render::RenderPlugin{
            .device      = resources.device,
            .queues      = resources.queues,
            .bindings    = resources.bindings,
            .window      = &platform,
            .clear_color = math::Color(0.055f, 0.058f, 0.070f, 1.0f),
        });
        app.AddPlugin(render::toon::ToonPlugin{
            .resources = resources,
            .settings  = {.supersampling = supersampling},
        });
        auto&               render_world = app.GetWorld().GetResource<render::RenderApp>().app.GetWorld();
        audio::AudioDevice* audio_dev    = app.GetWorld().HasResource<audio::AudioDevice>()
                                               ? &app.GetWorld().GetResource<audio::AudioDevice>()
                                               : nullptr;
#if !defined(__ANDROID__)
        MikuTtsService* tts = app.GetWorld().HasResource<MikuTtsService>()
                                  ? &app.GetWorld().GetResource<MikuTtsService>()
                                  : nullptr;
        auto& showcase = app.GetWorld().RegisterSystem<MikuShowcase>(
            platform, resources, files, jobs,
            render_world.GetResource<render::RenderContext>(),
            render_world.GetResource<render::toon::ToonRenderer>(),
            scene_path, deterministic, enable_llm, web_port,
            audio_dev, server_host, server_port, server_token, cloudflare_host, tts);
#else
        auto& showcase = app.GetWorld().RegisterSystem<MikuShowcase>(
            platform, resources, files, jobs,
            render_world.GetResource<render::RenderContext>(),
            render_world.GetResource<render::toon::ToonRenderer>(),
            scene_path, deterministic, enable_llm, web_port,
            audio_dev, server_host, server_port, server_token, cloudflare_host);
#endif
        app.GetWorld().BorrowResource(showcase);
        render_world.AddTask("MikuShowcase.Publish", [&showcase] { showcase.FinishFrame(); }, FrameStage::Last);
    }
};

}  // namespace hitagi::examples::miku

namespace hitagi::examples::miku {

struct MikuLookAtSystem {
    std::function<void()> callback;
    bool                  has_physics = false;

    void ConfigureSchedule(ecs::Schedule& schedule) {
        schedule.Request("miku_look_at", callback);
        schedule.SetOrder("apply_animation_poses", "miku_look_at");
        if (has_physics) {
            schedule.SetOrder("solve_character_physics", "miku_look_at");
        }
        schedule.SetOrder("miku_look_at", "update_local_matrix");
    }
};

auto LoadShowcaseFonts(core::IOService& files) -> std::shared_ptr<const gui::IFontRasterizer> {
    auto font = std::make_shared<gui::FreeTypeFontRasterizer>();
    for (const auto* path : {"assets/fonts/NotoSansSC-Regular.otf", "assets/fonts/NotoSansJP-Regular.otf", "assets/fonts/Hasklig-Regular.otf"}) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec)) {
            font->AddFont(files.SyncOpenAndReadBinary(path));
        }
    }
    return font;
}

#if !defined(__ANDROID__)
auto MakeMikuToonMaterial(const asset::Material& source,
                          const std::pmr::vector<asset::MaterialPass>& opaque_passes,
                          const std::pmr::vector<asset::MaterialPass>& transparent_passes) -> std::shared_ptr<asset::Material> {
    const auto name = source.GetName();
    render::toon::ToonMaterialDesc desc;
    if (const auto color = source.GetParameter<math::vec3f>("diffuseColor"))
        desc.base_color = math::Color{*color, 1.0f};
    else if (const auto color = source.GetParameter<math::Color>("diffuseColor"))
        desc.base_color = *color;
    if (const auto tex = source.GetParameter<std::shared_ptr<asset::Texture>>("diffuseColor"))
        desc.base_color_texture = *tex;
    if (const auto op = source.GetParameter<float>("opacity"))
        desc.opacity = *op;

    const auto contains_ci = [](std::string_view hay, std::string_view needle) {
        if (needle.size() > hay.size()) return false;
        for (std::size_t i = 0; i + needle.size() <= hay.size(); ++i) {
            bool match = true;
            for (std::size_t j = 0; j < needle.size(); ++j) {
                const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(hay[i + j])));
                const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(needle[j])));
                if (a != b) {
                    match = false;
                    break;
                }
            }
            if (match) return true;
        }
        return false;
    };

    const bool is_hairshadow  = contains_ci(name, "hairshadow");
    const bool is_cheek       = contains_ci(name, "cheek") || contains_ci(name, "blush");
    const bool is_tears       = contains_ci(name, "tear");
    const bool is_lens        = contains_ci(name, "lens");
    const bool is_eye_hi      = contains_ci(name, "eye_hi") || contains_ci(name, "eyehighlight");
    const bool is_decal       = contains_ci(name, "decal") || contains_ci(name, "mark01");
    const bool is_hair_trans  = contains_ci(name, "hair01") || contains_ci(name, "hair_trans");
    const bool is_other_trans = contains_ci(name, "_trans");
    const bool is_transparent = is_hairshadow || is_cheek || is_tears || is_lens || is_eye_hi || is_decal || is_hair_trans || is_other_trans;

    const bool is_face_detail = contains_ci(name, "face01") || contains_ci(name, "face_detail") || contains_ci(name, "eye") || contains_ci(name, "iris") || contains_ci(name, "mouth");
    const bool is_face        = !is_face_detail && !is_transparent && (contains_ci(name, "face00") || name == "Mat00_Face");
    const bool is_skin        = !is_face && !is_transparent && (contains_ci(name, "skin") || name == "Mat05_Body");
    const bool is_hair        = !is_transparent && contains_ci(name, "hair");
    const bool is_led         = contains_ci(name, "led");
    const bool is_glasses     = contains_ci(name, "megane") || contains_ci(name, "glasses");
    const bool is_cutout      = !is_transparent && (contains_ci(name, "_cutout") || contains_ci(name, "face01") || contains_ci(name, "face_detail") || name == "Mat02_Eye");

    if (is_transparent) {
        desc.alpha_blend       = true;
        desc.shadow_color      = is_hair_trans ? math::Color(0.68f, 0.78f, 0.88f, 1.0f) : math::Color(0.96f, 0.94f, 0.96f, 1.0f);
        desc.shadow_threshold  = (is_eye_hi || is_cheek) ? -0.80f : (is_hair_trans ? 0.06f : -0.50f);
        desc.light_threshold   = is_hair_trans ? 0.60f : 0.20f;
        desc.band_softness     = is_hair_trans ? 0.06f : 0.15f;
        desc.specular_strength = is_hair_trans ? 0.10f : 0.0f;
        desc.rim_strength      = is_hair_trans ? 0.06f : 0.0f;
        desc.outline_width     = 0.0f;
        if (is_hairshadow) desc.opacity = 0.55f;
        else if (is_tears) desc.opacity = 0.50f;
        else if (is_lens) desc.opacity = 0.45f;
        else if (is_hair_trans) desc.opacity = 0.92f;
        else desc.opacity = 0.95f;
    } else if (is_face) {
        desc.shadow_color      = math::Color(0.92f, 0.81f, 0.81f, 1.0f);
        desc.shadow_threshold  = -0.05f;
        desc.light_threshold   = 0.72f;
        desc.band_softness     = 0.12f;
        desc.specular_strength = 0.0f;
        desc.rim_strength      = 0.03f;
        desc.outline_color     = math::Color(0.32f, 0.21f, 0.22f, 1.0f);
        desc.outline_width     = 0.50f;
    } else if (is_skin) {
        desc.shadow_color      = math::Color(0.89f, 0.78f, 0.79f, 1.0f);
        desc.shadow_threshold  = 0.05f;
        desc.light_threshold   = 0.72f;
        desc.band_softness     = 0.08f;
        desc.specular_strength = 0.01f;
        desc.rim_strength      = 0.04f;
        desc.outline_color     = math::Color(0.30f, 0.20f, 0.22f, 1.0f);
        desc.outline_width     = 0.60f;
    } else if (is_hair) {
        desc.shadow_color       = math::Color(0.64f, 0.74f, 0.86f, 1.0f);
        desc.shadow_threshold   = 0.08f;
        desc.light_threshold    = 0.62f;
        desc.band_softness      = 0.05f;
        desc.specular_threshold = 0.90f;
        desc.specular_strength  = 0.14f;
        desc.rim_strength       = 0.10f;
        desc.outline_color      = math::Color(0.10f, 0.22f, 0.30f, 1.0f);
        desc.outline_width      = 0.70f;
    } else if (is_face_detail) {
        desc.shadow_color      = math::Color(0.92f, 0.90f, 0.94f, 1.0f);
        desc.shadow_threshold  = -0.35f;
        desc.light_threshold   = 0.30f;
        desc.band_softness     = 0.12f;
        desc.specular_strength = 0.04f;
        desc.rim_strength      = 0.0f;
        desc.outline_width     = 0.0f;
    } else if (is_led) {
        desc.shadow_color      = math::Color(0.92f, 0.95f, 0.96f, 1.0f);
        desc.shadow_threshold  = -0.80f;
        desc.light_threshold   = 0.15f;
        desc.band_softness     = 0.10f;
        desc.specular_strength = 0.10f;
        desc.rim_strength      = 0.08f;
        desc.outline_color     = math::Color(0.08f, 0.10f, 0.14f, 1.0f);
        desc.outline_width     = 0.55f;
    } else {
        desc.shadow_color  = math::Color(0.68f, 0.72f, 0.80f, 1.0f);
        desc.outline_color = math::Color(0.10f, 0.12f, 0.16f, 1.0f);
        desc.outline_width = is_glasses ? 0.0f : 0.70f;
    }

    if (is_cutout) {
        desc.alpha_cutout = true;
        desc.alpha_cutoff = 0.35f;
    }

    return std::make_shared<asset::Material>(
        render::toon::CreateToonMaterialParameters(desc),
        desc.alpha_blend ? transparent_passes : opaque_passes,
        name);
}
#endif

MikuShowcase::MikuShowcase(platform::PlatformHost& app, asset::ResourceLoadContext resources, core::IOService& file_io,
                           core::JobSystem& job_system, render::RenderContext& rendering, render::toon::ToonRenderer& toon,
                           const std::filesystem::path& scene_path, bool deterministic,
                           bool enable_llm, int web_port,
                           audio::AudioDevice* audio_device,
                           std::string server_host, std::uint16_t server_port,
                           std::string server_token, std::string cloudflare_host
#if !defined(__ANDROID__)
                           , MikuTtsService* tts
#endif
                           )
    : m_App(app),
      m_Resources(resources),
      m_FileIO(file_io),
      m_Jobs(job_system),
      m_Rendering(rendering),
      m_Toon(toon),
      m_ScenePath(scene_path),
      m_Deterministic(deterministic),
      m_LastTick(std::chrono::steady_clock::now()),
      m_GlyphAtlas(2048, 2048, LoadShowcaseFonts(file_io)),
      m_Gui(app, &m_TextShaper, {
          .desktop     = true,
          .single_step = deterministic,
      }),
      m_GuiDraw(resources.device, resources.bindings, resources.shader_compiler)
#if !defined(__ANDROID__)
      , m_Tts(tts)
#endif
{
#if defined(__ANDROID__)
    m_CameraPreset = CameraPreset::Bust;
#endif
    m_Orbit.SetPreset(m_CameraPreset);
    m_TargetYaw   = m_Orbit.yaw;
    m_TargetPitch = m_Orbit.pitch;
    LoadMikuScene(m_ScenePath);

    if (!server_host.empty() && !deterministic) {
        m_CsClient.Configure(audio_device, std::move(server_host), server_port,
                             std::move(server_token), std::move(cloudflare_host));
        m_ServerHostEdit = m_CsClient.EndpointText();
    }
#if !defined(__ANDROID__)
    if (enable_llm && !deterministic && !m_CsClient.IsEnabled()) {
        m_Facial.SetScriptPlaying(false);
        m_LlmBridge.Start("temp/miku-expression/live_ipc", true, web_port);
    }
#else
    (void)enable_llm;
    (void)web_port;
#endif
}

void MikuShowcase::LoadMikuScene(const std::filesystem::path& path) {
    if (!std::filesystem::is_regular_file(path))
        throw std::runtime_error("Miku scene asset not found: " + path.string());

    if (asset::is_cooked_scene_path(path)) {
        auto       asset_root = std::filesystem::current_path();
        const auto abs_path   = std::filesystem::weakly_canonical(path);
        for (auto p = abs_path.parent_path(); !p.empty() && p != p.parent_path(); p = p.parent_path()) {
            if (p.filename() == "assets") {
                asset_root = p.parent_path();
                break;
            }
        }
        asset::AssetService assets(m_FileIO, m_Jobs, asset_root);
        const auto          bytes = m_FileIO.SyncOpenAndReadBinary(path);
        m_Scene                   = assets.LoadCookedScene(bytes, asset_root);
        if (!m_Scene) throw std::runtime_error("Failed to load cooked Miku scene: " + path.string());

        auto rig_path = path;
        rig_path.replace_extension(".hrig");
        std::error_code ec;
        if (std::filesystem::is_regular_file(rig_path, ec)) {
            const auto rig_bytes = m_FileIO.SyncOpenAndReadBinary(rig_path);
            physics::LoadCharacterRigs(*m_Scene, rig_bytes.Span<const std::byte>());
        }
    } else {
#if !defined(__ANDROID__)
        const auto opaque_passes      = render::toon::CreateToonMaterialPasses();
        const auto transparent_passes = render::toon::CreateToonTransparentMaterialPasses();
        UsdSceneImporter importer(
            [opaque_passes](std::string_view) {
                return std::make_shared<asset::Material>(render::toon::ToonMaterialDefaults(), opaque_passes, "MikuDefault");
            },
            nullptr,
            [&](EditorMaterial& editor_material) {
                if (!editor_material.material) return;
                editor_material.material = MakeMikuToonMaterial(*editor_material.material, opaque_passes, transparent_passes);
            });
        m_Scene = importer.Import(m_Jobs, path);
        if (!m_Scene) throw std::runtime_error("Failed to import Miku USD scene: " + path.string());
#else
        throw std::runtime_error("Android runtime requires cooked .hcscene asset: " + path.string());
#endif
    }

    for (auto entity : m_Scene->GetWorld().GetEntityManager().GetEntities<asset::MetaInfo, asset::Transform>()) {
        const auto& name = entity.Get<asset::MetaInfo>().name;
        if (name == "Neck") m_NeckJoint = entity;
        else if (name == "NeckW") m_NeckWJoint = entity;
        else if (name == "Head") m_HeadJoint = entity;
        else if (name == "LeftEye") m_LeftEyeJoint = entity;
        else if (name == "RightEye") m_RightEyeJoint = entity;
        else if (name == "LeftEyeBack") m_LeftEyeBackJoint = entity;
        else if (name == "RightEyeBack") m_RightEyeBackJoint = entity;
    }

    const bool has_physics = !m_Scene->GetWorld().GetEntityManager().GetEntities<physics::CharacterPhysics>().empty();
    for (auto entity : m_Scene->GetWorld().GetEntityManager().GetEntities<physics::CharacterPhysics>()) {
        entity.Get<physics::CharacterPhysics>().reset_on_loop = false;
    }
    for (auto entity : m_Scene->GetWorld().GetEntityManager().GetEntities<asset::SkinnedMesh>()) {
        entity.Get<asset::SkinnedMesh>().share_palette = true;
    }
    m_Scene->GetWorld().RegisterSystem<MikuLookAtSystem>(
        [this] {
            if (m_Facial.LookEnabled()) {
                m_Facial.ApplyLookAtToJoints(m_NeckJoint, m_NeckWJoint, m_HeadJoint,
                                             m_LeftEyeJoint, m_RightEyeJoint,
                                             m_LeftEyeBackJoint, m_RightEyeBackJoint);
            }
        },
        has_physics);

    m_Facial.Update(0.0);
    m_Facial.ApplyToScene(*m_Scene);
    m_Scene->GetWorld().Update(m_Jobs, 0.0);

    const auto eye_entity = m_LeftEyeJoint ? m_LeftEyeJoint : m_HeadJoint;
    if (eye_entity && eye_entity.Has<asset::Transform>()) {
        const auto  pos = eye_entity.Get<asset::Transform>().world_matrix * math::vec4f{0.0f, 0.0f, 0.0f, 1.0f};
        const float y   = pos.y;
        if (std::isfinite(y) && y > 0.5f && y < 3.0f) {
            m_EyeHeightY = m_LeftEyeJoint ? y : (y + 0.07f);
            m_Orbit.SetPreset(m_CameraPreset, m_EyeHeightY);
            m_TargetYaw   = m_Orbit.yaw;
            m_TargetPitch = m_Orbit.pitch;
        }
    }
}

void MikuShowcase::SetPhysicsEnabled(bool enabled) noexcept {
    m_PhysicsEnabled = enabled;
    if (!m_Scene) return;
    for (auto entity : m_Scene->GetWorld().GetEntityManager().GetEntities<physics::CharacterPhysics>())
        entity.Get<physics::CharacterPhysics>().enabled = enabled;
}

bool MikuShowcase::CanSpeakScript() const noexcept {
    if (m_Deterministic) return false;
    if (m_CsClient.IsEnabled() && m_CsClient.IsConnected()) return true;
#if !defined(__ANDROID__)
    if (m_Tts && m_Tts->IsReady()) return true;
#endif
    return false;
}

void MikuShowcase::StartScript() {
    m_LastUserPrompt.clear();
    m_SubtitleZh.clear();
    m_Facial.ClearManualOverrides();
    if (CanSpeakScript()) {
        m_Facial.SetScriptPlaying(false);
        m_Facial.ClearLiveSpeech();
        m_VoicedScriptPlaying    = true;
        m_VoicedScriptDispatched = false;
        m_VoicedScriptIndex      = 0;
        m_VoicedScriptPauseSec   = 0.0;
        m_VoicedScriptWaitMinSec = 0.0;
    } else {
        m_VoicedScriptPlaying    = false;
        m_VoicedScriptDispatched = false;
        m_Facial.SetScriptPlaying(true);
    }
}

void MikuShowcase::StopScript(bool interrupt_audio) {
    const bool was_voiced    = m_VoicedScriptPlaying;
    m_VoicedScriptPlaying    = false;
    m_VoicedScriptDispatched = false;
    m_VoicedScriptPauseSec   = 0.0;
    m_VoicedScriptWaitMinSec = 0.0;
    m_Facial.SetScriptPlaying(false);
    if (interrupt_audio && was_voiced) {
        if (m_CsClient.IsEnabled()) m_CsClient.Interrupt();
#if !defined(__ANDROID__)
        if (m_Tts) m_Tts->Interrupt();
#endif
        m_Facial.ClearLiveSpeech();
    }
}

void MikuShowcase::SubmitChatPrompt(std::string prompt) {
    while (!prompt.empty() && (prompt.front() == ' ' || prompt.front() == '\t' || prompt.front() == '\r' || prompt.front() == '\n'))
        prompt.erase(prompt.begin());
    while (!prompt.empty() && (prompt.back() == ' ' || prompt.back() == '\t' || prompt.back() == '\r' || prompt.back() == '\n'))
        prompt.pop_back();
    if (prompt.empty()) return;

    m_LastUserPrompt = prompt;
    StopScript(false);
    m_Facial.ClearManualOverrides();
    m_Facial.ClearLiveSpeech();
    m_Facial.SetLiveSubtitle(EmotionPreset::Neutral, "考え中…", "正在连接 Codex 思考回复…");
    m_SubtitleZh = "正在连接 Codex 思考回复…";

    if (m_CsClient.IsEnabled()) {
        m_CsClient.SendChatAsync(std::move(prompt));
    }
#if !defined(__ANDROID__)
    else if (m_LlmBridge.IsRunning()) {
        m_LlmBridge.SendChat(prompt);
    }
#endif
}

void MikuShowcase::ConfigureSchedule(ecs::Schedule& schedule) {
    schedule.Request("MikuShowcase.Input", [this] { PrepareFrame(); }, FrameStage::PreUpdate);
    schedule.Request("MikuShowcase.Update", [this] { UpdateScene(); }, FrameStage::Update);
    schedule.Request("MikuShowcase.Render", [this] { RenderFrame(); }, FrameStage::Render);
}

void MikuShowcase::PrepareFrame() {
    ZoneScopedNS("MikuShowcase.PrepareFrame", 0);
    ++m_Frame;
    BuildUi();
}

void MikuShowcase::UpdateScene() {
    ZoneScopedNS("MikuShowcase.UpdateScene", 0);
    const auto   now = std::chrono::steady_clock::now();
    const double dt  = m_Deterministic ? (1.0 / 60.0) : std::clamp(std::chrono::duration<double>(now - m_LastTick).count(), 0.0, 0.05);
    m_LastTick       = now;

    const auto& input = m_App.GetInputState();
    if (m_Viewport.z > 0.0f && m_Viewport.w > 0.0f) {
        const auto  rect    = m_Gui.DisplayRect(m_Viewport);
        const auto  mouse   = math::vec2f{input.GetFloat(hid::MouseEvent::MOVE_X), input.GetFloat(hid::MouseEvent::MOVE_Y)};
        const bool  in_view = m_Gui.PointerIn(m_Viewport) && !m_Gui.WantsTextInput() && !m_DraggingTimelineHeight;
        const float wheel   = in_view ? (input.GetFloatDelta(hid::MouseEvent::SCROLL_X) + input.GetFloatDelta(hid::MouseEvent::SCROLL_Y)) : 0.0f;
        if (std::abs(wheel) > 1e-4f)
            m_Orbit.distance = std::clamp(m_Orbit.distance * std::pow(0.90f, wheel), 0.30f, 4.0f);

        if (in_view && input.GetBoolNew(hid::VirtualKeyCode::MOUSE_L_BUTTON)) {
            m_DraggingOrbit = true;
            m_LastMouse     = mouse;
        }
        if (!input.GetBool(hid::VirtualKeyCode::MOUSE_L_BUTTON)) m_DraggingOrbit = false;
        if (m_DraggingOrbit) {
            const auto  delta     = mouse - m_LastMouse;
            m_LastMouse           = mouse;
            const float dpi_scale = 1.0f / std::max(1.0f, m_App.GetDpiRatio());
            m_TargetYaw          -= delta.x * (0.006f * dpi_scale);
            m_TargetPitch         = std::clamp(m_TargetPitch + delta.y * (0.005f * dpi_scale), -0.55f, 0.65f);
        }
        m_Orbit.yaw   = m_TargetYaw;
        m_Orbit.pitch = m_TargetPitch;

        if (!m_Deterministic && !m_DraggingOrbit && in_view && rect.z > 1.0f && rect.w > 1.0f) {
            const float nx = ((mouse.x - rect.x) / rect.z) * 2.0f - 1.0f;
            const float ny = 1.0f - ((mouse.y - rect.y) / rect.w) * 2.0f;
            m_Facial.SetLookTarget({std::clamp(nx, -1.0f, 1.0f) * 0.22f, std::clamp(ny, -1.0f, 1.0f) * 0.14f});
        } else if (!m_DraggingOrbit) {
            m_Facial.SetLookTarget({0.0f, 0.0f});
        }
    }

    // Drain remote C/S server speech events (Android & Desktop thin-client mode).
    if (m_CsClient.IsEnabled()) {
        for (auto& ev : m_CsClient.PollEvents()) {
            m_Facial.SetScriptPlaying(false);
            m_Facial.EnqueueLiveSpeech(ev.emotion, std::move(ev.ja_text),
                                       std::move(ev.cues), ev.duration_sec, std::move(ev.zh_text));
        }
    }

#if !defined(__ANDROID__)
    if (m_LlmBridge.IsRunning()) {
        for (auto& ev : m_LlmBridge.PollEvents()) {
            switch (ev.kind) {
                case LiveBridgeEvent::Kind::Subtitle:
                    m_Facial.SetLiveSubtitle(ParseEmotionName(ev.a), ev.b, ev.c);
                    m_SubtitleZh = std::move(ev.c);
                    break;
                case LiveBridgeEvent::Kind::ReplyLine: {
                    const auto emo = ParseEmotionName(ev.a);
                    m_Facial.SetLiveSubtitle(emo, ev.b, ev.c);
                    m_SubtitleZh = ev.c;
                    if (m_Tts) {
                        m_Tts->Speak(std::move(ev.b), emo, std::move(ev.c), ev.interrupt_first);
                    }
                    break;
                }
                case LiveBridgeEvent::Kind::Speak:
                    m_Facial.EnqueueLiveSpeech(ev.speak.emotion, std::move(ev.speak.ja_text),
                                               std::move(ev.speak.cues), ev.speak.duration_sec, std::move(ev.speak.zh_text));
                    break;
                case LiveBridgeEvent::Kind::StopSpeech:
                    if (m_Tts) m_Tts->Interrupt();
                    m_Facial.ClearLiveSpeech();
                    break;
                case LiveBridgeEvent::Kind::Ready:
                case LiveBridgeEvent::Kind::Status:
                    break;
            }
        }
    }

    if (m_Tts) {
        for (auto& ev : m_Tts->PollSpeechEvents()) {
            m_Facial.EnqueueLiveSpeech(ev.emotion, std::move(ev.ja_text),
                                       std::move(ev.cues), ev.duration_sec, std::move(ev.zh_text));
        }
    }
#endif

    // Upgrade startup offline script to real V4X voiced playback once connected (after 1.2s idle breath).
    if (!m_Deterministic && m_Facial.ScriptPlaying() && !m_VoicedScriptPlaying &&
        !m_Facial.IsLiveSpeaking() && CanSpeakScript() && m_Facial.ScriptTime() >= 1.2) {
        StartScript();
    }

    // Keep continuous timeline live-clock synced with whether the voiced script is running
    // so inter-sentence silence scrolls smoothly at 1.0x with zero stop/jump!
    if (m_CsClient.IsEnabled()) m_CsClient.SetContinuousClock(m_VoicedScriptPlaying);
#if !defined(__ANDROID__)
    if (m_Tts) m_Tts->SetContinuousClock(m_VoicedScriptPlaying);
#endif

    if (m_VoicedScriptPlaying) {
        struct VoicedScriptLine {
            EmotionPreset    emotion;
            std::string_view ja;
            std::string_view zh;
        };
        static constexpr std::array<VoicedScriptLine, 4> kVoicedScriptLines{{
            {EmotionPreset::Happy,     "こんにちは！ミクだよ、よろしくね！", "你好呀！我是初音，请多关照！"},
            {EmotionPreset::Surprised, "えっ、ほんとに！？すごいね！",       "诶，真的吗！？好厉害！"},
            {EmotionPreset::Shy,       "ちょっと照れちゃうな……",             "稍微有点害羞呢……"},
            {EmotionPreset::Starry,    "また一緒にたくさん話そうね！",       "下次也一起聊很多很多吧！"},
        }};

        if (!CanSpeakScript()) {
            m_VoicedScriptPlaying    = false;
            m_VoicedScriptDispatched = false;
            m_Facial.SetScriptPlaying(true);
        } else if (m_VoicedScriptDispatched) {
            m_VoicedScriptWaitMinSec = std::max(0.0, m_VoicedScriptWaitMinSec - dt);
            bool still_busy          = m_Facial.IsLiveSpeaking() || m_VoicedScriptWaitMinSec > 0.0;
            if (m_CsClient.IsEnabled()) still_busy = still_busy || m_CsClient.IsBusy();
#if !defined(__ANDROID__)
            else if (m_Tts) still_busy = still_busy || m_Tts->IsSpeaking();
#endif
            if (!still_busy) {
                m_VoicedScriptDispatched = false;
                m_VoicedScriptIndex      = (m_VoicedScriptIndex + 1) % kVoicedScriptLines.size();
                m_VoicedScriptPauseSec   = (m_VoicedScriptIndex == 0) ? 1.4 : 0.45;
            }
        } else {
            m_VoicedScriptPauseSec -= dt;
            if (m_VoicedScriptPauseSec <= 0.0) {
                const auto& line = kVoicedScriptLines[m_VoicedScriptIndex];
                if (m_CsClient.IsEnabled() && m_CsClient.IsConnected()) {
                    m_CsClient.SpeakRemoteAsync(std::string(line.ja), line.emotion, std::string(line.zh));
                    m_VoicedScriptDispatched = true;
                    m_VoicedScriptWaitMinSec = 0.35;
                }
#if !defined(__ANDROID__)
                else if (m_Tts && m_Tts->IsReady()) {
                    m_Tts->Speak(std::string(line.ja), line.emotion, std::string(line.zh), true);
                    m_VoicedScriptDispatched = true;
                    m_VoicedScriptWaitMinSec = 0.35;
                }
#endif
            }
        }
    }

    m_Facial.Update(dt);
    if (!m_Facial.CurrentSubtitleZh().empty()) {
        m_SubtitleZh = std::string(m_Facial.CurrentSubtitleZh());
    }
    if (m_Scene) {
        for (auto entity : m_Scene->GetWorld().GetEntityManager().GetEntities<physics::CharacterPhysics>())
            entity.Get<physics::CharacterPhysics>().enabled = m_PhysicsEnabled;
        m_Facial.ApplyToScene(*m_Scene);
        m_Scene->GetWorld().Update(m_Jobs, m_AnimationPlaying ? dt : 0.0);
    }
}

void MikuShowcase::RenderFrame() {
    m_Rendering.SetFrame([this](rg::RenderGraph& graph, rg::TextureHandle output) {
        return BuildFrame(graph, output);
    });
}

auto MikuShowcase::BuildFrame(rg::RenderGraph& graph, rg::TextureHandle output) -> rg::TextureHandle {
    auto draw_data = m_Gui.GetDrawData();
    if (m_Scene && m_Viewport.z > 0.0f && m_Viewport.w > 0.0f) {
        std::vector<render::RenderDrawItem> items;
        for (auto entity : m_Scene->GetWorld().GetEntityManager().GetEntities<asset::MeshComponent, asset::Transform>()) {
            const auto& mesh = entity.Get<asset::MeshComponent>().mesh;
            if (!mesh || mesh->Empty()) continue;
            items.emplace_back(render::RenderDrawItem::FromEntity(entity));
        }
        const auto rect   = m_Gui.DisplayRect(m_Viewport);
        auto       width  = std::max(1u, static_cast<unsigned>(rect.z));
        auto       height = std::max(1u, static_cast<unsigned>(rect.w));
#if defined(__ANDROID__)
        // Cap 3D render target short edge on ultra-high-DPI mobile screens (e.g. 1440x3168)
        // to cut mobile TBDR fragment/bandwidth cost while keeping native-resolution crisp UI.
        constexpr unsigned kMaxMobile3dShortEdge = 900u;
        const unsigned     short_edge            = std::min(width, height);
        if (short_edge > kMaxMobile3dShortEdge) {
            const float scale = static_cast<float>(kMaxMobile3dShortEdge) / static_cast<float>(short_edge);
            width             = std::max(1u, static_cast<unsigned>(std::lround(width * scale)));
            height            = std::max(1u, static_cast<unsigned>(std::lround(height * scale)));
        }
#endif
        const auto target = graph.Create(gfx::TextureDesc{
            .name        = "MikuViewport",
            .width       = width,
            .height      = height,
            .format      = gfx::Format::R8G8B8A8_UNORM,
            .clear_value = math::Color(0.115f, 0.132f, 0.178f, 1.0f),
            .usages      = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::SRV,
        });

        const float aspect     = static_cast<float>(width) / static_cast<float>(height);
        const auto  eye        = m_Orbit.Eye();
        const auto  look       = m_Orbit.LookDirection();
        const auto  view       = math::look_at(eye, look, math::vec3f{0.0f, 1.0f, 0.0f});
        const auto  projection = math::perspective(m_Orbit.fov_rad, aspect, 0.05f, 50.0f);

        const auto right     = math::normalize(math::cross(look, math::vec3f{0.0f, 1.0f, 0.0f}));
        const auto key_light = math::normalize(-look + math::vec3f{0.0f, 0.35f, 0.0f} - right * 0.28f);
        const render::toon::RenderRequest request{
            .frame  = {.view = {.camera_position = eye, .view = view, .projection = projection},
                       .draw_items = items,
                       .light = {.direction_to_light = key_light, .color = math::Color(1.0f, 0.99f, 0.98f, 1.0f), .intensity = m_LightIntensity}},
            .target = target,
        };
        const auto color = m_Toon.Build(graph, request).color;
        for (auto& slot : draw_data.texture_slots) {
            if (slot.type == gui::UiTextureSlot::Type::RenderGraph) {
                slot.rg_texture = color;
                break;
            }
        }
    }
    m_GuiDraw.UiPass(graph, output, draw_data, &m_GlyphAtlas, true);
    return graph.MoveFrom(output);
}

void MikuShowcase::FinishFrame() {
    if (m_Deterministic) return;
    const auto now = std::chrono::steady_clock::now();
    if (m_FpsStart == std::chrono::steady_clock::time_point{}) {
        m_FpsStart = now;
        return;
    }
    ++m_FpsFrames;
    const double sec = std::chrono::duration<double>(now - m_FpsStart).count();
    if (sec >= 0.5) {
        m_Fps       = m_FpsFrames / sec;
        m_FpsFrames = 0;
        m_FpsStart  = now;
    }
}

auto MikuShowcase::Snapshot() const -> std::string {
    return std::format(
        R"({{"frame":{},"emotion":"{}","viseme":"{}","scriptPlaying":{},"scriptTime":{:.4f},"blink":{:.4f},"smile":{:.4f},"mouthA":{:.4f},"mouthO":{:.4f},"blush":{:.4f},"camera":{},"physics":{}}})",
        m_Frame, EmotionName(m_Facial.Emotion()), VisemeName(m_Facial.CurrentViseme()),
        m_Facial.ScriptPlaying(), m_Facial.ScriptTime(),
        m_Facial.Weight("blink"), m_Facial.Weight("smile_eyes"),
        m_Facial.Weight("mouth_a"), m_Facial.Weight("mouth_o"),
        m_Facial.Weight("blush"), static_cast<unsigned>(m_CameraPreset), m_PhysicsEnabled);
}

auto MikuShowcase::Capture() -> asset::ImageData {
    const auto& output = m_Rendering.GetWindowTarget();
    if (!output) throw std::logic_error("Render a frame before capture");
    const auto& desc   = output->GetDesc();
    auto        pixels = gfx::readback_texture(m_Resources.device, m_Resources.queues, m_Resources.bindings, *output);
    auto        format = desc.format;
    if (format == gfx::Format::B8G8R8A8_UNORM || format == gfx::Format::B8G8R8A8_UNORM_SRGB) {
        auto bytes = pixels.Span<std::byte>();
        for (std::size_t i = 0; i < bytes.size(); i += 4) std::swap(bytes[i], bytes[i + 2]);
        format = gfx::Format::R8G8B8A8_UNORM;
    }
    return {.width = desc.width, .height = desc.height, .format = format, .data = std::move(pixels)};
}

}  // namespace hitagi::examples::miku
