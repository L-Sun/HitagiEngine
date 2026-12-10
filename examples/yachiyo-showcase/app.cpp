export module yachiyo_showcase:app;

import std;
import core;
import math;
import utils;
import platform;
import hid;
import gfx;
import asset;
import ecs;
import app;
import render;
import gui;
import :asset_loader;
import :physics;
import :cloth_sim;
import :renderer;

export namespace hitagi::examples::yachiyo {

struct ShowcaseOptions {
    std::filesystem::path asset_dir       = "F:/data-analysis/sharedassets/tsukuyomi/hitagi_yachiyo";
    gfx::Device::Type     backend         = gfx::Device::Type::DX12;
    std::uint32_t         width           = 1440;
    std::uint32_t         height          = 900;
    std::size_t           clip_index      = 0;
    double                start_time      = 0.0;
    std::string           camera_preset   = "full";
    std::string           expr_preset     = "neutral";
    float                 light_yaw_deg   = 20.0f;
    float                 light_pitch_deg = 16.0f;
    float                 light_intensity = 1.0f;
    bool                  enable_ui       = true;
    bool                  enable_physbone = true;
    bool                  enable_cloth    = true;
    bool                  cpu_cloth       = false;
    bool                  supersampling   = true;
    bool                  bench           = false;
    double                bench_sim_fps   = 0.0;  // 0 = use real live raw_dt; >0 = force fixed dt = 1/bench_sim_fps
    bool                  enable_sdf      = true;
    bool                  enable_matcap   = true;
    bool                  enable_outline  = true;
    bool                  enable_fakeshad = true;
    bool                  enable_eb_over  = true;
    bool                  playing         = true;
    bool                  help            = false;
    std::uint64_t         frames          = 0;  // 0 = interactive infinite loop
    std::filesystem::path screenshot_path;
    std::filesystem::path record_raw_path;
    double                record_fps      = 30.0;
    float                 orbit_speed_dps = 0.0f;
    float                 light_sweep_dps = 0.0f;
    bool                  expr_cycle      = false;
};

auto ParseShowcaseOptions(int argc, char** argv) -> ShowcaseOptions;
void PrintShowcaseUsage();

class YachiyoShowcaseApp final {
public:
    YachiyoShowcaseApp(platform::PlatformHost& platform, asset::ResourceLoadContext resources,
                       core::IOService& io, core::JobSystem& jobs, render::RenderContext& rendering, ShowcaseOptions options);
    void ConfigureSchedule(ecs::Schedule& schedule);
    void SaveScreenshotIfRequested();

private:
    enum class ExprPreset : int { Neutral = 0, Smile, Niko, Surprise, Kazarime, Wink };

    void TickFrame();
    void ApplyCameraPreset(std::string_view preset);
    void ApplyExpressionWeights(double time_sec);
    void UpdateOrbitCamera(float aspect, float viewport_height, bool input_enabled);
    void BuildUi();
    auto BuildFrame(rg::RenderGraph& graph, rg::TextureHandle output) -> rg::TextureHandle;

    platform::PlatformHost&    m_Platform;
    asset::ResourceLoadContext m_Resources;
    core::IOService&           m_IO;
    core::JobSystem&           m_Jobs;
    render::RenderContext&     m_Rendering;
    ShowcaseOptions            m_Options;

    YachiyoRigAsset    m_Rig;
    PhysBoneSolver     m_Physics;
    YachiyoClothSim    m_ClothSim;
    YachiyoNprRenderer m_Renderer;

    // Camera state
    math::vec3f m_CamTarget{0.0f, 0.90f, 0.0f};
    float       m_CamYaw      = 0.0f;
    float       m_CamPitch    = 0.06f;
    float       m_CamDistance = 2.65f;
    float       m_FovY        = 34.0f * (std::numbers::pi_v<float> / 180.0f);
    bool        m_OrbitDrag   = false;
    bool        m_PanDrag     = false;
    bool        m_RightDrag   = false;

    // Animation & Expression state
    std::size_t m_BodyClipIndex   = 0;
    int         m_FacialClipIndex = -1;  // -1 = preset / auto-blink
    ExprPreset  m_ExprPreset      = ExprPreset::Neutral;
    bool        m_Playing         = true;
    bool        m_AutoBlink       = true;
    bool        m_EnablePhysBone  = true;
    bool        m_EnableCloth     = true;
    float       m_AnimSpeed       = 1.0f;
    double      m_AnimTime        = 0.0;
    double      m_BlinkClock      = 0.0;

    // Lighting & NPR options
    float            m_LightYawDeg   = 20.0f;
    float            m_LightPitchDeg = 16.0f;
    float            m_LightIntensity = 1.0f;
    math::vec3f      m_LightColor    = {0.996f, 1.0f, 0.914f};
    NprRenderOptions m_RenderOpts{};

    // GUI & Timing
    gui::GlyphAtlas           m_GlyphAtlas;
    gui::GlyphAtlasTextShaper m_TextShaper{m_GlyphAtlas};
    gui::UiContext            m_Gui;
    gui::UiRenderer           m_GuiDraw;
    math::vec4f               m_Viewport{};
    std::uint64_t             m_FrameCount    = 0;
    bool                      m_SavedShot     = false;
    std::ofstream             m_RecordStream;
    double                    m_RecordClock   = 0.0;
    double                    m_Fps           = 60.0;
    unsigned                  m_FpsFrames     = 0;
    std::chrono::steady_clock::time_point m_LastTick   = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point m_FpsStart   = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point m_BenchStart = std::chrono::steady_clock::now();
    std::vector<double>                   m_BenchFrameMs;
    bool                                  m_ClothInitialized = false;
};

struct YachiyoShowcasePlugin {
    platform::PlatformHost&    platform;
    asset::ResourceLoadContext resources;
    core::IOService&           io;
    core::JobSystem&           jobs;
    ShowcaseOptions            options;

    void Build(App& app) const {
        app.AddPlugin(render::RenderPlugin{
            .device      = resources.device,
            .queues      = resources.queues,
            .bindings    = resources.bindings,
            .window      = &platform,
            .clear_color = math::Color(0.032f, 0.034f, 0.068f, 1.0f),
        });
        auto& render_world = app.GetWorld().GetResource<render::RenderApp>().app.GetWorld();
        auto& showcase     = app.GetWorld().RegisterSystem<YachiyoShowcaseApp>(
            platform, resources, io, jobs, render_world.GetResource<render::RenderContext>(), options);
        app.GetWorld().BorrowResource(showcase);
        render_world.AddTask("Yachiyo.PostRender", [&showcase] { showcase.SaveScreenshotIfRequested(); }, FrameStage::Last);
    }
};

}  // namespace hitagi::examples::yachiyo

namespace hitagi::examples::yachiyo {

namespace yachiyo_app_detail {

auto ParseExprPreset(std::string_view s) -> int {
    if (s == "smile") return 1;
    if (s == "niko") return 2;
    if (s == "surprise") return 3;
    if (s == "kazarime") return 4;
    if (s == "wink") return 5;
    return 0;
}

auto SampleFloatCurve(std::span<const float> times, std::span<const float> vals, float t) -> float {
    if (times.empty() || vals.empty()) return 0.0f;
    if (t <= times.front()) return vals.front();
    if (t >= times.back()) return vals.back();
    const auto it = std::ranges::upper_bound(times, t);
    const auto i1 = static_cast<std::size_t>(std::distance(times.begin(), it));
    const auto i0 = i1 - 1;
    const float denom = std::max(times[i1] - times[i0], 1e-6f);
    const float a = std::clamp((t - times[i0]) / denom, 0.0f, 1.0f);
    return vals[i0] * (1.0f - a) + vals[i1] * a;
}

auto LoadShowcaseFonts(core::IOService& files) -> std::shared_ptr<const gui::IFontRasterizer> {
    auto font = std::make_shared<gui::FreeTypeFontRasterizer>();
    for (const auto* path : {"engine://fonts/NotoSansSC-Regular.otf", "engine://fonts/NotoSansJP-Regular.otf", "engine://fonts/Hasklig-Regular.otf"}) {
        if (files.Exists(path)) {
            font->AddFont(files.SyncOpenAndReadBinary(path));
        }
    }
    return font;
}

}  // namespace yachiyo_app_detail

void PrintShowcaseUsage() {
    std::cout
        << "Yachiyo Showcase (HitagiEngine - Tsukuyomi Official Model & GurukunShader/NPR)\n"
        << "Options:\n"
        << "  --assets <dir>          Asset pack directory (default F:/data-analysis/sharedassets/tsukuyomi/hitagi_yachiyo)\n"
        << "  --backend dx12|vulkan   Graphics backend (default dx12)\n"
        << "  --width <px> --height <px>  Window dimensions (default 1440x900)\n"
        << "  --clip <index>          Initial body animation clip index (0 = anim_Idle_Looped)\n"
        << "  --time <sec>            Initial animation timestamp\n"
        << "  --camera full|upper|face|side|back  Initial camera preset\n"
        << "  --expr neutral|smile|niko|surprise|kazarime|wink  Expression preset\n"
        << "  --light-yaw <deg> --light-pitch <deg> --light-intensity <val>\n"
        << "  --no-ui --no-physbone --no-sdf --no-matcap --no-outline --no-fakeshadow --no-eyebrow-overlay --paused\n"
        << "  --screenshot <path.png> Capture window PNG after running frames\n"
        << "  --frames <N>            Run N frames and exit (0 = interactive)\n";
}

auto ParseShowcaseOptions(int argc, char** argv) -> ShowcaseOptions {
    ShowcaseOptions opt;
    const auto next_arg = [&](int& i) -> std::string_view {
        if (i + 1 >= argc) throw std::invalid_argument(std::format("Missing value for {}", argv[i]));
        return argv[++i];
    };
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "-h" || arg == "--help") opt.help = true;
        else if (arg == "--assets") opt.asset_dir = std::string(next_arg(i));
        else if (arg == "--backend") {
            const auto b = next_arg(i);
            opt.backend = (b == "vulkan" || b == "vk") ? gfx::Device::Type::Vulkan : gfx::Device::Type::DX12;
        } else if (arg == "--width") opt.width = static_cast<std::uint32_t>(std::stoul(std::string(next_arg(i))));
        else if (arg == "--height") opt.height = static_cast<std::uint32_t>(std::stoul(std::string(next_arg(i))));
        else if (arg == "--clip") opt.clip_index = static_cast<std::size_t>(std::stoull(std::string(next_arg(i))));
        else if (arg == "--time") opt.start_time = std::stod(std::string(next_arg(i)));
        else if (arg == "--camera") opt.camera_preset = std::string(next_arg(i));
        else if (arg == "--expr") opt.expr_preset = std::string(next_arg(i));
        else if (arg == "--light-yaw") opt.light_yaw_deg = std::stof(std::string(next_arg(i)));
        else if (arg == "--light-pitch") opt.light_pitch_deg = std::stof(std::string(next_arg(i)));
        else if (arg == "--light-intensity") opt.light_intensity = std::stof(std::string(next_arg(i)));
        else if (arg == "--screenshot") opt.screenshot_path = std::string(next_arg(i));
        else if (arg == "--record-raw") opt.record_raw_path = std::string(next_arg(i));
        else if (arg == "--record-fps") opt.record_fps = std::stod(std::string(next_arg(i)));
        else if (arg == "--orbit-speed") opt.orbit_speed_dps = std::stof(std::string(next_arg(i)));
        else if (arg == "--light-sweep") opt.light_sweep_dps = std::stof(std::string(next_arg(i)));
        else if (arg == "--expr-cycle") opt.expr_cycle = true;
        else if (arg == "--frames") opt.frames = static_cast<std::uint64_t>(std::stoull(std::string(next_arg(i))));
        else if (arg == "--no-ui") opt.enable_ui = false;
        else if (arg == "--no-physbone") opt.enable_physbone = false;
        else if (arg == "--no-cloth") opt.enable_cloth = false;
        else if (arg == "--cpu-cloth") opt.cpu_cloth = true;
        else if (arg == "--no-ssaa") opt.supersampling = false;
        else if (arg == "--bench") opt.bench = true;
        else if (arg == "--bench-sim-fps") opt.bench_sim_fps = std::stod(std::string(next_arg(i)));
        else if (arg == "--no-sdf") opt.enable_sdf = false;
        else if (arg == "--no-matcap") opt.enable_matcap = false;
        else if (arg == "--no-outline") opt.enable_outline = false;
        else if (arg == "--no-fakeshadow") opt.enable_fakeshad = false;
        else if (arg == "--no-eyebrow-overlay") opt.enable_eb_over = false;
        else if (arg == "--paused") opt.playing = false;
    }
    return opt;
}

YachiyoShowcaseApp::YachiyoShowcaseApp(platform::PlatformHost& platform, asset::ResourceLoadContext resources,
                                       core::IOService& io, core::JobSystem& jobs, render::RenderContext& rendering, ShowcaseOptions options)
    : m_Platform(platform),
      m_Resources(resources),
      m_IO(io),
      m_Jobs(jobs),
      m_Rendering(rendering),
      m_Options(std::move(options)),
      m_Rig(LoadYachiyoRig(m_Options.asset_dir, m_IO, m_Jobs, m_Resources)),
      m_Renderer(m_Resources),
      m_GlyphAtlas(2048, 2048, yachiyo_app_detail::LoadShowcaseFonts(m_IO)),
      m_Gui(m_Platform, &m_TextShaper, {.desktop = true, .single_step = (m_Options.frames > 0)}),
      m_GuiDraw(m_Resources.device, m_Resources.bindings, m_Resources.shader_compiler) {
    m_BodyClipIndex  = std::min(m_Options.clip_index, m_Rig.body_clips.empty() ? 0 : m_Rig.body_clips.size() - 1);
    m_AnimTime       = m_Options.start_time;
    m_Playing        = m_Options.playing;
    m_EnablePhysBone = m_Options.enable_physbone;
    m_EnableCloth    = m_Options.enable_cloth;
    m_ExprPreset     = static_cast<ExprPreset>(yachiyo_app_detail::ParseExprPreset(m_Options.expr_preset));
    m_LightYawDeg    = m_Options.light_yaw_deg;
    m_LightPitchDeg  = m_Options.light_pitch_deg;
    m_LightIntensity = m_Options.light_intensity;

    m_RenderOpts.enable_sdf             = m_Options.enable_sdf;
    m_RenderOpts.enable_matcap          = m_Options.enable_matcap;
    m_RenderOpts.enable_outline         = m_Options.enable_outline;
    m_RenderOpts.enable_fake_shadow     = m_Options.enable_fakeshad;
    m_RenderOpts.enable_eyebrow_overlay = m_Options.enable_eb_over;
    m_RenderOpts.supersampling          = m_Options.supersampling;

    ApplyCameraPreset(m_Options.camera_preset);

    if (!m_Rig.body_clips.empty()) {
        auto& player   = m_Rig.animation_player.Get<asset::AnimationPlayer>();
        player.clip    = m_Rig.body_clips[m_BodyClipIndex];
        player.time    = m_AnimTime;
        player.playing = false;  // We drive time explicitly for deterministic scrubbing & speed
    }
    m_Rig.scene->GetWorld().Update(m_Jobs, 0.0);
    EvaluateRigConstraints(m_Rig);
    m_Rig.scene->GetWorld().Update(m_Jobs, 0.0);
    m_Physics.Initialize(m_Rig);
    m_Physics.Reset(m_Rig);
    if (m_EnableCloth) {
        m_ClothSim.Initialize(m_Rig, m_Resources, !m_Options.cpu_cloth);
        m_ClothInitialized = true;
    }
}

void YachiyoShowcaseApp::ConfigureSchedule(ecs::Schedule& schedule) {
    schedule.Request("Yachiyo.Tick", [this] { TickFrame(); }, FrameStage::Update);
}

void YachiyoShowcaseApp::ApplyCameraPreset(std::string_view preset) {
    if (preset == "face") {
        m_CamTarget   = {0.0f, 1.46f, 0.02f};
        m_CamYaw      = 0.06f;
        m_CamPitch    = 0.02f;
        m_CamDistance = 0.72f;
    } else if (preset == "upper") {
        m_CamTarget   = {0.0f, 1.25f, 0.0f};
        m_CamYaw      = 0.14f;
        m_CamPitch    = 0.04f;
        m_CamDistance = 1.42f;
    } else if (preset == "side") {
        m_CamTarget   = {0.0f, 0.90f, 0.0f};
        m_CamYaw      = 0.68f;
        m_CamPitch    = 0.06f;
        m_CamDistance = 2.85f;
    } else if (preset == "back") {
        m_CamTarget   = {0.0f, 0.90f, 0.0f};
        m_CamYaw      = std::numbers::pi_v<float> - 0.18f;
        m_CamPitch    = 0.06f;
        m_CamDistance = 2.85f;
    } else {  // full
        m_CamTarget   = {0.0f, 0.87f, 0.0f};
        m_CamYaw      = 0.08f;
        m_CamPitch    = 0.04f;
        m_CamDistance = 2.98f;
    }
}

void YachiyoShowcaseApp::ApplyExpressionWeights(double time_sec) {
    // Zero all morph weights first
    for (auto& mb : m_Rig.meshes) {
        auto& sm = mb.entity.Get<asset::SkinnedMesh>();
        if (mb.mesh->blend_shapes) {
            sm.morph_weights.assign(mb.mesh->blend_shapes->TargetCount(), 0.0f);
        }
    }

    const auto set_morph = [&](std::int32_t mesh_idx, std::string_view shape_name, float w) {
        if (mesh_idx < 0 || static_cast<std::size_t>(mesh_idx) >= m_Rig.meshes.size()) return;
        auto& mb = m_Rig.meshes[static_cast<std::size_t>(mesh_idx)];
        mb.entity.Get<asset::SkinnedMesh>().SetMorphWeight(*mb.mesh, shape_name, std::clamp(w, 0.0f, 1.0f));
    };

    // Apply expression preset
    switch (m_ExprPreset) {
        case ExprPreset::Smile:
            set_morph(m_Rig.face_mesh_index, "_102_FC_eye_smile_left", 0.55f);
            set_morph(m_Rig.face_mesh_index, "_102_FC_eye_smile_right", 0.55f);
            set_morph(m_Rig.eyeline_mesh_index, "_102_EL_eye_smile_left", 0.55f);
            set_morph(m_Rig.eyeline_mesh_index, "_102_EL_eye_smile_right", 0.55f);
            set_morph(m_Rig.face_mesh_index, "_209_FC_mouth_smile", 0.85f);
            set_morph(m_Rig.eyebrow_mesh_index, "_301_EB_eyebrow_uresii", 0.5f);
            set_morph(m_Rig.mendako_mesh_index, "_502_MD_eye_smile", 1.0f);
            break;
        case ExprPreset::Niko:
            set_morph(m_Rig.face_mesh_index, "_113_FC_eye_niko", 1.0f);
            set_morph(m_Rig.eyeline_mesh_index, "_113_EL_eye_niko", 1.0f);
            set_morph(m_Rig.face_mesh_index, "_206_FC_mouth_wa", 0.75f);
            set_morph(m_Rig.eyebrow_mesh_index, "_301_EB_eyebrow_uresii", 0.8f);
            set_morph(m_Rig.mendako_mesh_index, "_502_MD_eye_smile", 1.0f);
            break;
        case ExprPreset::Surprise:
            set_morph(m_Rig.face_mesh_index, "_103_FC_eye_surprise", 1.0f);
            set_morph(m_Rig.eyeline_mesh_index, "_103_EL_eye_surprise", 1.0f);
            set_morph(m_Rig.face_mesh_index, "_205_FC_mouth_o", 0.75f);
            set_morph(m_Rig.eyebrow_mesh_index, "_303_EB_eyebrow_up", 0.85f);
            break;
        case ExprPreset::Kazarime:
            set_morph(m_Rig.face_mesh_index, "_106_FC_eye_kazarime", 1.0f);
            set_morph(m_Rig.eyeline_mesh_index, "_106_EL_eye_kazarime", 1.0f);
            set_morph(m_Rig.face_mesh_index, "_209_FC_mouth_smile", 0.7f);
            set_morph(m_Rig.mendako_mesh_index, "_503_MD_eye_kazarime", 1.0f);
            break;
        case ExprPreset::Wink:
            set_morph(m_Rig.face_mesh_index, "_102_FC_eye_smile_left", 1.0f);
            set_morph(m_Rig.eyeline_mesh_index, "_102_EL_eye_smile_left", 1.0f);
            set_morph(m_Rig.face_mesh_index, "_207_FC_mouth_niyari", 0.65f);
            break;
        case ExprPreset::Neutral:
        default:
            break;
    }

    // Apply official facial LipSync / Mendako clip if selected
    if (m_FacialClipIndex >= 0 && static_cast<std::size_t>(m_FacialClipIndex) < m_Rig.facial_clips.size()) {
        const auto& fc = m_Rig.facial_clips[static_cast<std::size_t>(m_FacialClipIndex)];
        const float ft = fc.duration > 1e-4 ? static_cast<float>(std::fmod(time_sec, fc.duration)) : 0.0f;
        for (const auto& tr : fc.tracks) {
            if (tr.mesh_index >= m_Rig.meshes.size()) continue;
            auto& mb = m_Rig.meshes[tr.mesh_index];
            auto& sm = mb.entity.Get<asset::SkinnedMesh>();
            if (tr.shape_index < sm.morph_weights.size()) {
                sm.morph_weights[tr.shape_index] = yachiyo_app_detail::SampleFloatCurve(fc.times, tr.weights, ft);
            }
        }
    }

    // Subtle natural auto-blink when eyes are open (neutral / smile)
    if (m_AutoBlink && m_Playing && (m_ExprPreset == ExprPreset::Neutral || m_ExprPreset == ExprPreset::Smile)) {
        const double cycle = std::fmod(m_BlinkClock, 4.2);
        if (cycle > 4.02) {
            const float phase = static_cast<float>((cycle - 4.02) / 0.18);
            const float blink = std::sin(phase * std::numbers::pi_v<float>);
            set_morph(m_Rig.face_mesh_index, "_101_FC_eye_close_left", blink);
            set_morph(m_Rig.face_mesh_index, "_101_FC_eye_close_right", blink);
            set_morph(m_Rig.eyeline_mesh_index, "_101_EL_eye_close_left", blink);
            set_morph(m_Rig.eyeline_mesh_index, "_101_EL_eye_close_right", blink);
        }
    }
}

void YachiyoShowcaseApp::UpdateOrbitCamera(float aspect, float viewport_height, bool input_enabled) {
    const auto& input = m_Platform.GetInputState();
    using Key = hid::VirtualKeyCode;
    if (input.GetBoolNew(Key::MOUSE_L_BUTTON)) m_OrbitDrag = input_enabled;
    if (input.GetBoolNew(Key::MOUSE_M_BUTTON)) m_PanDrag = input_enabled;
    if (input.GetBoolNew(Key::MOUSE_R_BUTTON)) m_RightDrag = input_enabled;
    if (!input.GetBool(Key::MOUSE_L_BUTTON)) m_OrbitDrag = false;
    if (!input.GetBool(Key::MOUSE_M_BUTTON)) m_PanDrag = false;
    if (!input.GetBool(Key::MOUSE_R_BUTTON)) m_RightDrag = false;

    if (input_enabled && m_OrbitDrag && !input.GetBoolNew(Key::MOUSE_L_BUTTON)) {
        m_CamYaw -= input.GetFloatDelta(hid::MouseEvent::MOVE_X) * 0.008f;
        m_CamPitch += input.GetFloatDelta(hid::MouseEvent::MOVE_Y) * 0.008f;
        m_CamPitch = std::clamp(m_CamPitch, -1.25f, 1.25f);
    }
    if (input_enabled && m_RightDrag && !input.GetBoolNew(Key::MOUSE_R_BUTTON)) {
        // Right-drag rotates the directional light!
        m_LightYawDeg += input.GetFloatDelta(hid::MouseEvent::MOVE_X) * 0.5f;
        m_LightPitchDeg = std::clamp(m_LightPitchDeg - input.GetFloatDelta(hid::MouseEvent::MOVE_Y) * 0.4f, -60.0f, 80.0f);
    }
    if (input_enabled && m_PanDrag && !input.GetBoolNew(Key::MOUSE_M_BUTTON)) {
        const math::vec3f dir{
            std::sin(m_CamYaw) * std::cos(m_CamPitch),
            std::sin(m_CamPitch),
            std::cos(m_CamYaw) * std::cos(m_CamPitch),
        };
        const auto look  = -dir;
        const auto right = math::normalize(math::cross(look, math::vec3f(0.0f, 1.0f, 0.0f)));
        const auto up    = math::normalize(math::cross(right, look));
        const float scale = 2.0f * m_CamDistance * std::tan(m_FovY * 0.5f) / std::max(viewport_height, 1.0f);
        m_CamTarget += (up * input.GetFloatDelta(hid::MouseEvent::MOVE_Y) -
                        right * input.GetFloatDelta(hid::MouseEvent::MOVE_X)) * scale;
        (void)aspect;
    }
    const float wheel = input_enabled ? input.GetFloatDelta(hid::MouseEvent::SCROLL_Y) : 0.0f;
    if (std::abs(wheel) > 1e-4f) {
        m_CamDistance = std::clamp(m_CamDistance * std::exp(-wheel * 0.14f), 0.35f, 7.5f);
    }
}

void YachiyoShowcaseApp::BuildUi() {
    using gui::Length;
    const auto full = Length::Grow();

    const math::Color bg_root{0.032f, 0.034f, 0.068f, 1.0f};
    const math::Color bg_bar{0.068f, 0.070f, 0.125f, 1.0f};
    const math::Color bg_panel{0.082f, 0.084f, 0.142f, 1.0f};
    const math::Color bg_sec{0.115f, 0.112f, 0.195f, 1.0f};
    const math::Color border_col{0.20f, 0.19f, 0.32f, 1.0f};
    const math::Color accent{0.46f, 0.78f, 0.88f, 1.0f};       // Yachiyo cyan-mint
    const math::Color accent_pink{0.92f, 0.45f, 0.62f, 1.0f};  // Mendako pink
    const math::Color text_main{0.93f, 0.94f, 0.98f, 1.0f};
    const math::Color text_dim{0.62f, 0.65f, 0.76f, 1.0f};

    const gui::UiOptions btn_style{
        .layout       = {.height = Length::Px(24)},
        .box          = {.bg = {0.145f, 0.145f, 0.24f, 1.0f}, .border_color = border_col, .border_width = 1, .corner_radius = {4, 4, 4, 4}},
        .text         = {.font_size = 11, .color = text_main, .align = gui::Align::Center},
        .text_padding = {8, 3},
    };
    const gui::UiOptions btn_active{
        .layout       = {.height = Length::Px(24)},
        .box          = {.bg = {0.22f, 0.42f, 0.52f, 1.0f}, .border_color = accent, .border_width = 1, .corner_radius = {4, 4, 4, 4}},
        .text         = {.font_size = 11, .color = {1, 1, 1, 1}, .align = gui::Align::Center},
        .text_padding = {8, 3},
    };

    const auto section = [&](std::string_view title) {
        m_Gui.BeginRow({.width = full, .height = Length::Px(22), .padding = {.left = 8, .right = 8}, .align = gui::Align::Center},
                       {.bg = bg_sec, .border_color = border_col, .border_width = 1, .corner_radius = {3, 3, 3, 3}});
        m_Gui.Label(title, {.font_size = 10, .color = accent});
        m_Gui.End();
    };

    m_Gui.BeginFrame();

    if (!m_Options.enable_ui) {
        m_Gui.BeginRow({.width = full, .height = full}, {.bg = bg_root});
        m_Gui.Viewport("viewport", {}, {.layout = {.width = full, .height = full}});
        m_Gui.End();
        m_Gui.EndFrame();
        if (const auto it = m_Gui.Controls().find("viewport"); it != m_Gui.Controls().end()) {
            m_Viewport = it->second.rect;
        }
        return;
    }

    m_Gui.BeginColumn({.width = full, .height = full, .gap = 1}, {.bg = bg_root});

    // Top bar
    m_Gui.BeginRow({.width = full, .height = Length::Px(34), .padding = {.left = 12, .right = 12}, .gap = 10,
                    .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween},
                   {.bg = bg_bar, .border_color = border_col, .border_width = 1});
    {
        m_Gui.BeginRow({.gap = 8, .align = gui::Align::Center});
        m_Gui.Label("TSUKUYOMI // YACHIYO SHOWCASE", {.font_size = 12, .color = accent});
        m_Gui.Label("GurukunShader/NPR (HitagiEngine)", {.font_size = 10, .color = text_dim});
        m_Gui.End();

        m_Gui.BeginRow({.gap = 6, .align = gui::Align::Center});
        if (m_Gui.Button("cam_full", "Full", btn_style)) ApplyCameraPreset("full");
        if (m_Gui.Button("cam_upper", "Upper", btn_style)) ApplyCameraPreset("upper");
        if (m_Gui.Button("cam_face", "Face", btn_style)) ApplyCameraPreset("face");
        if (m_Gui.Button("cam_side", "3/4", btn_style)) ApplyCameraPreset("side");
        if (m_Gui.Button("cam_back", "Back", btn_style)) ApplyCameraPreset("back");
        m_Gui.Label(std::format("{:.0f} FPS", m_Fps), {.font_size = 11, .color = accent_pink});
        m_Gui.End();
    }
    m_Gui.End();

    // Main body: Viewport (left) + Control Dock (right, 300px)
    m_Gui.BeginRow({.width = full, .height = full, .gap = 1});
    {
        // Viewport
        m_Gui.BeginColumn({.width = full, .height = full}, {.bg = bg_root});
        m_Gui.Viewport("viewport", {}, {.layout = {.width = full, .height = full}});
        m_Gui.End();

        // Right control panel
        m_Gui.BeginColumn({.width = Length::Px(308), .height = full, .padding = gui::Insets::All(8), .gap = 7},
                          {.bg = bg_panel, .border_color = border_col, .border_width = 1});

        // --- Animation Controls ---
        section("OFFICIAL ANIMATION (animator_ycy)");
        if (!m_Rig.body_clips.empty()) {
            const auto& clip = m_Rig.body_clips[m_BodyClipIndex];
            m_Gui.Label(std::format("[{}/{}] {} ({:.2f}s)",
                                    m_BodyClipIndex + 1, m_Rig.body_clips.size(),
                                    clip->GetName(), clip->GetDuration()),
                        {.font_size = 11, .color = text_main});

            const auto reset_cloth = [&] {
                if (!m_ClothInitialized) return;
                if (m_ClothSim.IsGpuMode()) m_ClothSim.RequestReset();
                else m_ClothSim.Reset(m_Rig);
            };
            m_Gui.BeginRow({.width = full, .gap = 5});
            if (m_Gui.Button("clip_prev", "< Prev", btn_style)) {
                m_BodyClipIndex = (m_BodyClipIndex + m_Rig.body_clips.size() - 1) % m_Rig.body_clips.size();
                m_AnimTime = 0.0;
                m_Physics.Reset(m_Rig);
                reset_cloth();
            }
            if (m_Gui.Button("clip_play", m_Playing ? "Pause" : "Play", m_Playing ? btn_active : btn_style)) {
                m_Playing = !m_Playing;
            }
            if (m_Gui.Button("clip_next", "Next >", btn_style)) {
                m_BodyClipIndex = (m_BodyClipIndex + 1) % m_Rig.body_clips.size();
                m_AnimTime = 0.0;
                m_Physics.Reset(m_Rig);
                reset_cloth();
            }
            if (m_Gui.Button("clip_idle", "Idle", btn_style)) {
                m_BodyClipIndex = 0;
                m_AnimTime = 0.0;
                m_Physics.Reset(m_Rig);
                reset_cloth();
            }
            m_Gui.End();

            // Quick animation buttons (first 6 interesting clips)
            m_Gui.BeginRow({.width = full, .gap = 4});
            constexpr std::array<std::pair<std::size_t, std::string_view>, 4> kQuickClips{{
                {0, "Idle"}, {1, "0001_A"}, {3, "0002_A"}, {7, "0004_A"},
            }};
            for (const auto& [ci, lbl] : kQuickClips) {
                if (ci < m_Rig.body_clips.size()) {
                    if (m_Gui.Button(std::format("qc_{}", ci), lbl, m_BodyClipIndex == ci ? btn_active : btn_style)) {
                        m_BodyClipIndex = ci;
                        m_AnimTime = 0.0;
                        m_Physics.Reset(m_Rig);
                        reset_cloth();
                    }
                }
            }
            m_Gui.End();

            // Scrub & speed buttons
            m_Gui.BeginRow({.width = full, .gap = 4, .align = gui::Align::Center});
            m_Gui.Label(std::format("t={:.2f}s  {:.2f}x", m_AnimTime, m_AnimSpeed), {.font_size = 10, .color = text_dim});
            if (m_Gui.Button("spd_half", "0.5x", m_AnimSpeed < 0.75f ? btn_active : btn_style)) m_AnimSpeed = 0.5f;
            if (m_Gui.Button("spd_1x", "1x", (m_AnimSpeed >= 0.75f && m_AnimSpeed <= 1.25f) ? btn_active : btn_style)) m_AnimSpeed = 1.0f;
            if (m_Gui.Button("spd_15", "1.5x", m_AnimSpeed > 1.25f ? btn_active : btn_style)) m_AnimSpeed = 1.5f;
            m_Gui.End();
        }

        // --- Facial Expressions & LipSync ---
        section("EXPRESSION & BLENDSHAPES");
        m_Gui.BeginRow({.width = full, .gap = 4});
        if (m_Gui.Button("ex_neu", "Neutral", m_ExprPreset == ExprPreset::Neutral ? btn_active : btn_style)) m_ExprPreset = ExprPreset::Neutral;
        if (m_Gui.Button("ex_smi", "Smile", m_ExprPreset == ExprPreset::Smile ? btn_active : btn_style)) m_ExprPreset = ExprPreset::Smile;
        if (m_Gui.Button("ex_nik", "Niko", m_ExprPreset == ExprPreset::Niko ? btn_active : btn_style)) m_ExprPreset = ExprPreset::Niko;
        m_Gui.End();
        m_Gui.BeginRow({.width = full, .gap = 4});
        if (m_Gui.Button("ex_sur", "Surprise", m_ExprPreset == ExprPreset::Surprise ? btn_active : btn_style)) m_ExprPreset = ExprPreset::Surprise;
        if (m_Gui.Button("ex_kaz", "StarEye", m_ExprPreset == ExprPreset::Kazarime ? btn_active : btn_style)) m_ExprPreset = ExprPreset::Kazarime;
        if (m_Gui.Button("ex_wnk", "Wink", m_ExprPreset == ExprPreset::Wink ? btn_active : btn_style)) m_ExprPreset = ExprPreset::Wink;
        m_Gui.End();

        m_Gui.BeginRow({.width = full, .gap = 4});
        if (m_Gui.Button("lip_off", "LipSync Off", m_FacialClipIndex < 0 ? btn_active : btn_style)) m_FacialClipIndex = -1;
        if (!m_Rig.facial_clips.empty()) {
            if (m_Gui.Button("lip_next", "Cycle LipSync", m_FacialClipIndex >= 0 ? btn_active : btn_style)) {
                m_FacialClipIndex = (m_FacialClipIndex + 1) % static_cast<int>(m_Rig.facial_clips.size());
            }
        }
        m_Gui.End();

        // --- NPR Shader Passes (GurukunShader Parity) ---
        section("GURUKUN NPR SHADER PASSES");
        m_Gui.BeginRow({.width = full, .gap = 4});
        if (m_Gui.Button("tog_sdf", "Face SDF", m_RenderOpts.enable_sdf ? btn_active : btn_style))
            m_RenderOpts.enable_sdf = !m_RenderOpts.enable_sdf;
        if (m_Gui.Button("tog_mc", "Hair MatCap", m_RenderOpts.enable_matcap ? btn_active : btn_style))
            m_RenderOpts.enable_matcap = !m_RenderOpts.enable_matcap;
        if (m_Gui.Button("tog_rim", "Rim", m_RenderOpts.enable_rim ? btn_active : btn_style))
            m_RenderOpts.enable_rim = !m_RenderOpts.enable_rim;
        m_Gui.End();

        m_Gui.BeginRow({.width = full, .gap = 4});
        if (m_Gui.Button("tog_ol", "Outline", m_RenderOpts.enable_outline ? btn_active : btn_style))
            m_RenderOpts.enable_outline = !m_RenderOpts.enable_outline;
        if (m_Gui.Button("tog_fs", "Bangs Shadow", m_RenderOpts.enable_fake_shadow ? btn_active : btn_style))
            m_RenderOpts.enable_fake_shadow = !m_RenderOpts.enable_fake_shadow;
        m_Gui.End();

        m_Gui.BeginRow({.width = full, .gap = 4});
        if (m_Gui.Button("tog_eb", "Eyebrow Over", m_RenderOpts.enable_eyebrow_overlay ? btn_active : btn_style))
            m_RenderOpts.enable_eyebrow_overlay = !m_RenderOpts.enable_eyebrow_overlay;
        if (m_Gui.Button("tog_cl", "Cloth", m_EnableCloth ? btn_active : btn_style)) {
            m_EnableCloth = !m_EnableCloth;
            if (m_EnableCloth) {
                if (!m_ClothInitialized) {
                    m_ClothSim.Initialize(m_Rig, m_Resources, !m_Options.cpu_cloth);
                    m_ClothInitialized = true;
                } else if (m_ClothSim.IsGpuMode()) {
                    m_ClothSim.RequestReset();
                } else {
                    m_ClothSim.Reset(m_Rig);
                }
            }
        }
        if (m_Gui.Button("tog_pb", "Hair PB", m_EnablePhysBone ? btn_active : btn_style))
            m_EnablePhysBone = !m_EnablePhysBone;
        m_Gui.End();

        // --- Lighting Controls ---
        section("LIGHTING (Right-Drag to Rotate)");
        m_Gui.Label(std::format("Yaw {:.0f} deg  Pitch {:.0f} deg  Int {:.2f}",
                                m_LightYawDeg, m_LightPitchDeg, m_LightIntensity),
                    {.font_size = 10, .color = text_dim});
        m_Gui.BeginRow({.width = full, .gap = 4});
        if (m_Gui.Button("lt_front", "Front", btn_style)) { m_LightYawDeg = 18.0f; m_LightPitchDeg = 16.0f; }
        if (m_Gui.Button("lt_left", "SDF L", btn_style)) { m_LightYawDeg = -115.0f; m_LightPitchDeg = 12.0f; }
        if (m_Gui.Button("lt_right", "SDF R", btn_style)) { m_LightYawDeg = 115.0f; m_LightPitchDeg = 12.0f; }
        if (m_Gui.Button("lt_rim", "Back", btn_style)) { m_LightYawDeg = 155.0f; m_LightPitchDeg = 22.0f; }
        m_Gui.End();

        m_Gui.Label("LMB: Orbit | MMB: Pan | Wheel: Zoom | RMB: Light", {.font_size = 9, .color = text_dim});

        m_Gui.End();
    }
    m_Gui.End();
    m_Gui.End();

    m_Gui.EndFrame();
    if (const auto it = m_Gui.Controls().find("viewport"); it != m_Gui.Controls().end()) {
        m_Viewport = it->second.rect;
    }
}

void YachiyoShowcaseApp::TickFrame() {
    const auto now = std::chrono::steady_clock::now();
    const double raw_dt = std::chrono::duration<double>(now - m_LastTick).count();
    m_LastTick = now;
    const double dt = (m_Options.bench && m_Options.bench_sim_fps > 0.0)
                          ? (1.0 / m_Options.bench_sim_fps)
                          : ((!m_Options.bench && m_Options.frames > 0)
                                 ? (1.0 / std::max(1.0, !m_Options.record_raw_path.empty() ? m_Options.record_fps : 60.0))
                                 : std::clamp(raw_dt, 1e-4, 0.05));

    if (m_Options.bench) {
        constexpr std::uint64_t kWarmup = 15;
        if (m_FrameCount == kWarmup) {
            m_BenchStart = now;
            m_BenchFrameMs.clear();
            m_BenchFrameMs.reserve(m_Options.frames > kWarmup ? (m_Options.frames - kWarmup) : 300u);
        } else if (m_FrameCount > kWarmup) {
            m_BenchFrameMs.push_back(raw_dt * 1000.0);
            if (m_Options.frames > 0 && m_FrameCount + 1 == m_Options.frames) {
                const double total_s = std::chrono::duration<double>(now - m_BenchStart).count();
                const auto   n       = m_BenchFrameMs.size();
                auto         sorted  = m_BenchFrameMs;
                std::sort(sorted.begin(), sorted.end());
                const double avg_ms  = (n > 0) ? (total_s * 1000.0 / static_cast<double>(n)) : 0.0;
                const double fps     = (total_s > 1e-6) ? (static_cast<double>(n) / total_s) : 0.0;
                const double p50     = (n > 0) ? sorted[n / 2] : 0.0;
                const double p95     = (n > 0) ? sorted[static_cast<std::size_t>(static_cast<double>(n - 1) * 0.95)] : 0.0;
                const double min_ms  = (n > 0) ? sorted.front() : 0.0;
                const double max_ms  = (n > 0) ? sorted.back() : 0.0;
                const char* cloth_tag = !m_EnableCloth ? "off" : (m_ClothSim.IsGpuMode() ? "gpu-600hz" : "cpu-600hz");
                std::cout << std::format(
                    "[BENCH] {}x{} ssaa={} cloth={} frames={} total={:.3f}s | FPS={:.1f} | avg={:.2f}ms p50={:.2f}ms p95={:.2f}ms min={:.2f}ms max={:.2f}ms\n",
                    m_Options.width, m_Options.height, m_RenderOpts.supersampling ? "2x" : "1x",
                    cloth_tag,
                    n, total_s, fps, avg_ms, p50, p95, min_ms, max_ms);
            }
        }
    }

    if (m_FrameCount >= 2) {
        m_RecordClock += dt;
        if (std::abs(m_Options.orbit_speed_dps) > 1e-4f) {
            m_CamYaw += math::deg2rad(m_Options.orbit_speed_dps) * static_cast<float>(dt);
        }
        if (std::abs(m_Options.light_sweep_dps) > 1e-4f) {
            m_LightYawDeg += m_Options.light_sweep_dps * static_cast<float>(dt);
        }
        if (m_Options.expr_cycle) {
            constexpr std::array<ExprPreset, 6> kSeq{
                ExprPreset::Neutral, ExprPreset::Smile, ExprPreset::Niko,
                ExprPreset::Kazarime, ExprPreset::Wink, ExprPreset::Surprise,
            };
            const auto idx = static_cast<std::size_t>(m_RecordClock / 1.33) % kSeq.size();
            m_ExprPreset = kSeq[idx];
        }
    }

    if (m_FrameCount == 2) {
        m_FpsStart  = now;
        m_FpsFrames = 0;
    } else if (m_FrameCount > 2) {
        ++m_FpsFrames;
        const double fps_elapsed = std::chrono::duration<double>(now - m_FpsStart).count();
        if (fps_elapsed >= 0.5) {
            m_Fps       = static_cast<double>(m_FpsFrames) / fps_elapsed;
            m_FpsFrames = 0;
            m_FpsStart  = now;
        }
    }

    BuildUi();

    const float aspect = m_Viewport.w > 0.0f ? (m_Viewport.z / m_Viewport.w) : 16.0f / 9.0f;
    UpdateOrbitCamera(aspect, m_Viewport.w,
                      !m_Gui.WantsTextInput() && !m_Gui.ConsumedPointer() && !m_Gui.ConsumedWheel() && m_Gui.PointerIn(m_Viewport));

    // Advance animation
    if (!m_Rig.body_clips.empty()) {
        auto& player = m_Rig.animation_player.Get<asset::AnimationPlayer>();
        const auto& clip = m_Rig.body_clips[m_BodyClipIndex];
        if (player.clip != clip) player.clip = clip;
        if (m_Playing) {
            m_AnimTime += dt * static_cast<double>(m_AnimSpeed);
            m_BlinkClock += dt;
        }
        const double dur = clip->GetDuration();
        bool wrapped_non_looped = false;
        if (dur > 1e-4 && m_AnimTime >= dur) {
            m_AnimTime = std::fmod(std::max(0.0, m_AnimTime), dur);
            if (clip->GetName().find("Looped") == std::string::npos) {
                wrapped_non_looped = true;
            }
        }
        player.time    = m_AnimTime;
        player.playing = false;

        ApplyExpressionWeights(m_AnimTime);

        // Run ECS AnimationSystem + TransformSystem + SkinningSystem
        m_Rig.scene->GetWorld().Update(m_Jobs, 0.0);

        // Evaluate official kimono sleeve Rotation/Aim constraints (armpit & sleeve bridges)
        EvaluateRigConstraints(m_Rig);

        if (wrapped_non_looped) {
            m_Rig.scene->GetWorld().Update(m_Jobs, 0.0);
            m_Physics.Reset(m_Rig);
            if (m_ClothInitialized) {
                if (m_ClothSim.IsGpuMode()) m_ClothSim.RequestReset();
                else m_ClothSim.Reset(m_Rig);
            }
        }
    } else {
        ApplyExpressionWeights(m_AnimTime);
        m_Rig.scene->GetWorld().Update(m_Jobs, 0.0);
        EvaluateRigConstraints(m_Rig);
    }

    // Optional PhysBone secondary motion pass (skips sleeve/skirt chains when XPBD Cloth owns them)
    if (m_EnablePhysBone && m_Playing) {
        m_Physics.Step(m_Rig, static_cast<float>(dt), m_EnableCloth);
    }

    // Refresh TransformSystem + SkinningSystem with final constrained & PhysBone transforms
    m_Rig.scene->GetWorld().Update(m_Jobs, 0.0);

    // Vertex-level Substepped XPBD Cloth simulation on cloth1 (sleeves/tassels) and cloth2 (skirt)
    if (m_EnableCloth && m_ClothInitialized) {
        if (m_ClothSim.IsGpuMode()) {
            if (m_Playing) m_ClothSim.PrepareGpuStep(m_Rig, static_cast<float>(dt));
            else m_ClothSim.PrepareGpuReset(m_Rig, m_AnimTime);
        } else {
            if (m_Playing) m_ClothSim.Step(m_Rig, static_cast<float>(dt));
            else m_ClothSim.Reset(m_Rig);
        }
    }

    m_Rendering.SetFrame([this](rg::RenderGraph& graph, rg::TextureHandle output) {
        return BuildFrame(graph, output);
    });

    ++m_FrameCount;
}

auto YachiyoShowcaseApp::BuildFrame(rg::RenderGraph& graph, rg::TextureHandle output) -> rg::TextureHandle {
    auto draw_data = m_Gui.GetDrawData();

    if (m_Viewport.z > 0.0f && m_Viewport.w > 0.0f) {
        const auto rect = m_Gui.DisplayRect(m_Viewport);
        const auto vp_w = std::max(1u, static_cast<std::uint32_t>(rect.z));
        const auto vp_h = std::max(1u, static_cast<std::uint32_t>(rect.w));

        const auto scene_target = graph.Create(gfx::TextureDesc{
            .name        = "YachiyoViewport",
            .width       = vp_w,
            .height      = vp_h,
            .format      = gfx::Format::R8G8B8A8_UNORM,
            .clear_value = math::Color(0.032f, 0.034f, 0.068f, 1.0f),
            .usages      = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::SRV,
        });

        const math::vec3f cam_dir{
            std::sin(m_CamYaw) * std::cos(m_CamPitch),
            std::sin(m_CamPitch),
            std::cos(m_CamYaw) * std::cos(m_CamPitch),
        };
        const auto eye    = m_CamTarget + cam_dir * m_CamDistance;
        const auto view   = math::look_at(eye, m_CamTarget - eye, math::vec3f(0.0f, 1.0f, 0.0f));
        const auto aspect = static_cast<float>(vp_w) / static_cast<float>(vp_h);
        const auto proj   = math::perspective(m_FovY, aspect, 0.05f, 100.0f);

        const float ly = math::deg2rad(m_LightYawDeg);
        const float lp = math::deg2rad(m_LightPitchDeg);
        const math::vec3f light_dir{
            std::sin(ly) * std::cos(lp),
            std::sin(lp),
            std::cos(ly) * std::cos(lp),
        };

        // Extract live animated Head bone world orientation for Face SDF!
        // In Unity's mdl_ycy rig, check Head world axes: right = col0, forward = col2
        // Wait: validate axis alignment cleanly from Head world matrix
        math::vec3f head_right{-1.0f, 0.0f, 0.0f};
        math::vec3f head_forward{0.0f, 0.0f, 1.0f};
        if (m_Rig.head_node_index >= 0 && static_cast<std::size_t>(m_Rig.head_node_index) < m_Rig.nodes.size()) {
            const auto& hm = m_Rig.nodes[static_cast<std::size_t>(m_Rig.head_node_index)].Get<asset::Transform>().world_matrix;
            // Head bone local axes in this Maya/Unity rig: compute world direction of character front (+Z in bind) and right (-X in bind)
            const auto& rest_hm = m_Rig.meshes[static_cast<std::size_t>(m_Rig.face_mesh_index)].entity
                                      .Get<asset::SkinnedMesh>().skin->GetInverseBindMatrices();
            // Even simpler & exact: apply skin matrix of Head bone (hm * inv_bind_head) to bind-space (-1,0,0) and (0,0,1)!
            // Find Head slot in face mesh joints:
            const auto& face_sm = m_Rig.meshes[static_cast<std::size_t>(m_Rig.face_mesh_index)].entity.Get<asset::SkinnedMesh>();
            const auto head_ent = m_Rig.nodes[static_cast<std::size_t>(m_Rig.head_node_index)];
            for (std::size_t ji = 0; ji < face_sm.joints.size(); ++ji) {
                if (face_sm.joints[ji] == head_ent) {
                    const auto delta_m = hm * rest_hm[ji];
                    const auto r4 = delta_m * math::vec4f(-1.0f, 0.0f, 0.0f, 0.0f);
                    const auto f4 = delta_m * math::vec4f(0.0f, 0.0f, 1.0f, 0.0f);
                    head_right   = math::normalize(math::vec3f(r4.x, r4.y, r4.z));
                    head_forward = math::normalize(math::vec3f(f4.x, f4.y, f4.z));
                    break;
                }
            }
        }

        const auto rendered = m_Renderer.Build(graph, {
            .view            = {.camera_position = eye, .view = view, .projection = proj},
            .light_dir_world = light_dir,
            .light_color     = m_LightColor,
            .light_intensity = m_LightIntensity,
            .head_right      = head_right,
            .head_forward    = head_forward,
            .rig             = &m_Rig,
            .cloth_sim       = m_EnableCloth ? &m_ClothSim : nullptr,
            .options         = m_RenderOpts,
            .target          = scene_target,
        });

        if (!draw_data.texture_slots.empty()) {
            draw_data.texture_slots.front().rg_texture = rendered;
        }
    }

    m_GuiDraw.UiPass(graph, output, draw_data, &m_GlyphAtlas, true);
    return graph.MoveFrom(output);
}

void YachiyoShowcaseApp::SaveScreenshotIfRequested() {
    // Stream raw RGBA video frames if --record-raw is active (skip initial frame 1 warm-up)
    if (!m_Options.record_raw_path.empty() && m_FrameCount >= 2) {
        if (const auto& output = m_Rendering.GetWindowTarget()) {
            if (!m_RecordStream.is_open()) {
                if (m_Options.record_raw_path.has_parent_path()) {
                    std::filesystem::create_directories(m_Options.record_raw_path.parent_path());
                }
                m_RecordStream.open(m_Options.record_raw_path, std::ios::binary);
            }
            const auto& desc = output->GetDesc();
            auto pixels = gfx::readback_texture(m_Resources.device, m_Resources.queues, m_Resources.bindings, *output);
            if (desc.format == gfx::Format::B8G8R8A8_UNORM || desc.format == gfx::Format::B8G8R8A8_UNORM_SRGB) {
                auto bytes = pixels.Span<std::byte>();
                for (std::size_t i = 0; i + 3 < bytes.size(); i += 4) std::swap(bytes[i], bytes[i + 2]);
            }
            m_RecordStream.write(reinterpret_cast<const char*>(pixels.GetData()),
                                 static_cast<std::streamsize>(pixels.GetDataSize()));
        }
    }

    if (m_Options.screenshot_path.empty() || m_SavedShot) return;
    const std::uint64_t target_frame = m_Options.frames > 0 ? m_Options.frames : 2;
    if (m_FrameCount < target_frame) return;

    const auto& output = m_Rendering.GetWindowTarget();
    if (!output) return;
    const auto& desc = output->GetDesc();
    auto pixels = gfx::readback_texture(m_Resources.device, m_Resources.queues, m_Resources.bindings, *output);
    auto fmt = desc.format;
    if (fmt == gfx::Format::B8G8R8A8_UNORM || fmt == gfx::Format::B8G8R8A8_UNORM_SRGB) {
        auto bytes = pixels.Span<std::byte>();
        for (std::size_t i = 0; i + 3 < bytes.size(); i += 4) std::swap(bytes[i], bytes[i + 2]);
        fmt = gfx::Format::R8G8B8A8_UNORM;
    }
    const asset::ImageData img{.width = desc.width, .height = desc.height, .format = fmt, .data = std::move(pixels)};
    const auto png = asset::PngDecoder{}.EncodeImageData(img);
    if (m_Options.screenshot_path.has_parent_path()) {
        std::filesystem::create_directories(m_Options.screenshot_path.parent_path());
    }
    std::ofstream out(m_Options.screenshot_path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(png.GetData()), static_cast<std::streamsize>(png.GetDataSize()));
    m_SavedShot = true;
    std::cout << "Saved screenshot: " << m_Options.screenshot_path.string()
              << " (" << desc.width << "x" << desc.height << ")\n";
}

}  // namespace hitagi::examples::yachiyo
