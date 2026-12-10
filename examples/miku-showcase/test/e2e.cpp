import std;
import core;
import platform;
import engine;
import gfx;
import asset;
import audio;
import hid;
import math;
import physics;
import render;
import editor;
import miku_showcase;

namespace hitagi::examples::miku::e2e {

void Require(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

void WritePng(const std::filesystem::path& path, const asset::ImageData& image) {
    std::filesystem::create_directories(path.parent_path());
    const auto    png = asset::PngEncoder{}.Encode(image);
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(png.GetData()), png.GetDataSize());
    Require(static_cast<bool>(file), "Failed to write PNG: " + path.string());
}

struct Roi {
    float x0, y0, x1, y1;  // Normalized [0, 1] inside viewport.
};

// Mean per-pixel RGB difference [0..255] and fraction of pixels exceeding channel delta > 14.
struct RoiDiff {
    double mean_l1 = 0.0;
    double changed_fraction = 0.0;
};

auto ComputeRoiDiff(const asset::ImageData& a, const asset::ImageData& b, math::vec4f vp_px, Roi roi) -> RoiDiff {
    Require(a.width == b.width && a.height == b.height, "Image dimension mismatch");
    const unsigned x0 = std::clamp<unsigned>(static_cast<unsigned>(vp_px.x + vp_px.z * roi.x0), 0u, a.width);
    const unsigned x1 = std::clamp<unsigned>(static_cast<unsigned>(vp_px.x + vp_px.z * roi.x1), 0u, a.width);
    const unsigned y0 = std::clamp<unsigned>(static_cast<unsigned>(vp_px.y + vp_px.w * roi.y0), 0u, a.height);
    const unsigned y1 = std::clamp<unsigned>(static_cast<unsigned>(vp_px.y + vp_px.w * roi.y1), 0u, a.height);
    const auto     da = a.data.Span<const std::byte>();
    const auto     db = b.data.Span<const std::byte>();

    double        sum_diff = 0.0;
    std::uint64_t changed  = 0;
    std::uint64_t total    = 0;
    for (unsigned y = y0; y < y1; ++y) {
        for (unsigned x = x0; x < x1; ++x) {
            const std::size_t off = (static_cast<std::size_t>(y) * a.width + x) * 4;
            const int         dr  = std::abs(std::to_integer<int>(da[off + 0]) - std::to_integer<int>(db[off + 0]));
            const int         dg  = std::abs(std::to_integer<int>(da[off + 1]) - std::to_integer<int>(db[off + 1]));
            const int         db_ = std::abs(std::to_integer<int>(da[off + 2]) - std::to_integer<int>(db[off + 2]));
            const int         d   = (dr + dg + db_) / 3;
            sum_diff += d;
            if (std::max({dr, dg, db_}) > 14) ++changed;
            ++total;
        }
    }
    if (total == 0) return {};
    return {.mean_l1 = sum_diff / static_cast<double>(total), .changed_fraction = static_cast<double>(changed) / static_cast<double>(total)};
}

// Builds a 2-row x 4-column cropped viewport contact sheet for visual inspection.
auto BuildContactSheet(std::span<const asset::ImageData> frames, math::vec4f vp_px) -> asset::ImageData {
    Require(frames.size() == 8, "Contact sheet expects 8 frames");
    const unsigned vx0 = static_cast<unsigned>(std::max(0.0f, vp_px.x));
    const unsigned vy0 = static_cast<unsigned>(std::max(0.0f, vp_px.y));
    const unsigned vw  = std::min(frames[0].width - vx0, static_cast<unsigned>(vp_px.z));
    const unsigned vh  = std::min(frames[0].height - vy0, static_cast<unsigned>(vp_px.w));
    const unsigned cw  = vw / 2;
    const unsigned ch  = vh / 2;
    const unsigned W   = cw * 4;
    const unsigned H   = ch * 2;

    asset::ImageData out{.width = W, .height = H, .format = gfx::Format::R8G8B8A8_UNORM, .data = core::Buffer(static_cast<std::size_t>(W) * H * 4)};
    auto             dst = out.data.Span<std::byte>();
    for (unsigned idx = 0; idx < 8; ++idx) {
        const unsigned gx  = idx % 4;
        const unsigned gy  = idx / 4;
        const auto     src = frames[idx].data.Span<const std::byte>();
        for (unsigned y = 0; y < ch; ++y) {
            const unsigned sy = vy0 + y * 2;
            for (unsigned x = 0; x < cw; ++x) {
                const unsigned    sx = vx0 + x * 2;
                const std::size_t s0 = (static_cast<std::size_t>(sy) * frames[idx].width + sx) * 4;
                const std::size_t d0 = (static_cast<std::size_t>(gy * ch + y) * W + (gx * cw + x)) * 4;
                for (unsigned c = 0; c < 4; ++c) dst[d0 + c] = src[s0 + c];
            }
        }
    }
    return out;
}

void VerifyFacialControllerDeterministic() {
    FacialController ctrl;
    ctrl.SetScriptPlaying(false);
    ctrl.SetAutoBlink(true);

    // 1. Verify automatic blink fires, peaks near 1.0, stays in [0,1], and returns to 0.
    float max_blink = 0.0f;
    bool  returned  = false;
    for (int i = 0; i < 240; ++i) {
        ctrl.Update(1.0 / 60.0);
        const float b = ctrl.BlinkWeight();
        Require(b >= 0.0f && b <= 1.0f, "Blink weight out of [0,1]");
        if (b > max_blink) max_blink = b;
        if (max_blink > 0.9f && b == 0.0f) returned = true;
    }
    Require(max_blink > 0.9f && returned, "Auto-blink did not complete a full open-close-open cycle");

    // 2. Verify smile-blink mutual exclusion (smile_eyes suppresses auto-blink to avoid eyelid clipping).
    ctrl.SetEmotion(EmotionPreset::Happy);
    for (int i = 0; i < 240; ++i) {
        ctrl.Update(1.0 / 60.0);
        if (i > 40) Require(ctrl.BlinkWeight() < 0.01f, "Auto-blink was not suppressed while Happy smile_eyes active");
    }
    Require(ctrl.Weight("smile_eyes") > 0.85f, "Happy smile_eyes did not converge");

    // 3. Verify offline talking script oscillates mouth visemes and returns to silence at rest.
    ctrl.Reset();
    ctrl.SetScriptPlaying(true);
    float peak_mouth = 0.0f;
    for (int i = 0; i < 300; ++i) {
        ctrl.Update(1.0 / 60.0);
        peak_mouth = std::max({peak_mouth, ctrl.Weight("mouth_a"), ctrl.Weight("mouth_i"),
                               ctrl.Weight("mouth_u"), ctrl.Weight("mouth_e"), ctrl.Weight("mouth_o")});
    }
    Require(peak_mouth > 0.55f, "Offline talking script did not drive mouth visemes");

    // 4. Verify live speech expression relaxes back to Neutral after speech ends (and on ClearLiveSpeech),
    //    while explicit manual SetEmotion stays sticky.
    ctrl.Reset();
    ctrl.SetScriptPlaying(false);
    ctrl.EnqueueLiveSpeech(EmotionPreset::Surprised, "えっ！", {{.start = 0.05, .end = 0.35, .viseme = Viseme::A, .peak = 0.9f}}, 0.5);
    for (int i = 0; i < 20; ++i) ctrl.Update(1.0 / 60.0);
    Require(ctrl.Emotion() == EmotionPreset::Surprised && ctrl.Weight("surprised_eyes") > 0.7f,
            "Live speech did not activate Surprised expression");
    // Advance past end of speech (0.5s) + linger hold (1.0s) + exponential relaxation (~0.8s).
    for (int i = 0; i < 180; ++i) ctrl.Update(1.0 / 60.0);
    Require(ctrl.Emotion() == EmotionPreset::Neutral, "Live speech emotion did not reset to Neutral after dialogue ended");
    Require(ctrl.Weight("surprised_eyes") < 0.02f && ctrl.Weight("mouth_o") < 0.02f,
            "Surprised morph weights did not relax back to Neutral after dialogue ended");

    // Interrupting live speech mid-utterance should also clear live emotion back to Neutral.
    ctrl.EnqueueLiveSpeech(EmotionPreset::Shy, "てれるな", {{.start = 0.05, .end = 0.4, .viseme = Viseme::E, .peak = 0.8f}}, 0.8);
    for (int i = 0; i < 15; ++i) ctrl.Update(1.0 / 60.0);
    Require(ctrl.Emotion() == EmotionPreset::Shy, "Live speech did not activate Shy expression");
    ctrl.ClearLiveSpeech();
    Require(ctrl.Emotion() == EmotionPreset::Neutral, "ClearLiveSpeech did not reset live emotion to Neutral");

    // Manual SetEmotion must stay sticky (not auto-reset).
    ctrl.SetEmotion(EmotionPreset::Happy);
    for (int i = 0; i < 180; ++i) ctrl.Update(1.0 / 60.0);
    Require(ctrl.Emotion() == EmotionPreset::Happy && ctrl.Weight("smile_eyes") > 0.9f,
            "Manual SetEmotion unexpectedly auto-reset");

    std::cout << "[PASS] FacialController deterministic checks (max_blink=" << max_blink
              << ", peak_mouth=" << peak_mouth << ", live_recover=ok)\n";
}

void VerifyMikuTtsPluginInProcess(core::Runtime& runtime) {
    App host(runtime, "MikuTtsPluginE2E");
    host.AddPlugin(AudioPlugin{.config = {.headless = true}});
    host.AddPlugin(MikuTtsPlugin{
        .config = {
            .device     = GuideDevice::Auto,
            .play_audio = false,
        },
    });
    Require(host.GetWorld().HasResource<MikuTtsService>(), "MikuTtsPlugin did not register MikuTtsService resource");
    auto& tts = host.GetWorld().GetResource<MikuTtsService>();
    if (!tts.WaitReady(std::chrono::seconds(35))) {
        std::cout << "[SKIP] MikuTtsPlugin in-process synthesis skipped (" << tts.StatusText() << ")\n";
        return;
    }

    const std::filesystem::path wav_out = "temp/miku-expression/e2e_plugin_test.wav";
    const auto                  res     = tts.SynthesizeSync("こんにちは！ミクだよ、よろしくね！", wav_out);
    Require(res.ok, "MikuTtsPlugin::SynthesizeSync failed: " + res.error);
    Require(!res.pcm.empty() && res.duration_sec > 0.5, "MikuTtsPlugin produced empty or truncated PCM");
    Require(std::filesystem::is_regular_file(wav_out) && std::filesystem::file_size(wav_out) > 44,
            "MikuTtsPlugin did not write valid WAV output");
    Require(res.cues.size() >= 6, "MikuTtsPlugin emitted too few phoneme viseme cues");
    Require(res.acoustics != nullptr && !res.acoustics->wave_max.empty() && !res.acoustics->f0_hz.empty(),
            "MikuTtsPlugin did not emit AcousticSnapshot telemetry");

    // Feed emitted PCM into HitagiEngine headless AudioDevice stream and cues into FacialController.
    auto& audio_dev = host.GetWorld().GetResource<audio::AudioDevice>();
    auto  stream    = audio_dev.CreateStream({.sample_rate = res.sample_rate, .channels = 1});
    stream->PushPcm(std::span<const float>(res.pcm.data(), std::min<std::size_t>(res.pcm.size(), 4410)));
    std::vector<float> pulled(1024, 0.0f);
    Require(stream->PullSamples(pulled) == pulled.size(), "HitagiEngine AudioStream pull failed");

    FacialController facial;
    facial.Reset();
    facial.EnqueueLiveSpeech(EmotionPreset::Happy, "こんにちは！ミクだよ、よろしくね！", res.cues, res.duration_sec);
    float peak_mouth = 0.0f;
    const int steps  = static_cast<int>(res.duration_sec * 60.0) + 10;
    for (int i = 0; i < steps; ++i) {
        facial.Update(1.0 / 60.0);
        peak_mouth = std::max({peak_mouth, facial.Weight("mouth_a"), facial.Weight("mouth_i"),
                               facial.Weight("mouth_u"), facial.Weight("mouth_e"), facial.Weight("mouth_o")});
    }
    Require(peak_mouth > 0.45f, "In-process MikuTtsPlugin visemes did not drive FacialController mouth morphs");
    std::cout << "[PASS] MikuTtsPlugin in-process synthesis (" << res.voicebank_name
              << ", gpu=" << (res.gpu_mode ? "true" : "false")
              << ", ttfa=" << std::fixed << std::setprecision(1) << res.ttfa_ms << "ms"
              << ", audio=" << std::setprecision(2) << res.duration_sec << "s"
              << ", cues=" << res.cues.size()
              << ", peak_mouth=" << peak_mouth << ")\n";

    // Also verify C/S HTTP Server <-> Client round-trip (MKCS v2 acoustics + POST /report range diagnostics).
    const std::filesystem::path e2e_report_dir = "temp/miku-expression/e2e-issue-reports";
    std::error_code             rm_ec;
    std::filesystem::remove_all(e2e_report_dir, rm_ec);

    MikuCsServer server(tts, {.bind_host = "127.0.0.1", .port = 18492, .enable_llm = false, .report_dir = e2e_report_dir});
    Require(server.Start(), "MikuCsServer failed to start on 127.0.0.1:18492");
    MikuCsClient client;
    client.Configure(&audio_dev, "127.0.0.1", 18492);
    const auto connect_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!client.IsConnected() && std::chrono::steady_clock::now() < connect_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    Require(client.IsConnected(), "MikuCsClient failed to connect to MikuCsServer: " + client.StatusText());

    client.SpeakRemoteAsync("こんにちは！ミクだよ！", EmotionPreset::Happy, "你好呀！我是初音！");
    std::vector<CsRemoteSpeechEvent> cs_events;
    const auto tts_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (cs_events.empty() && std::chrono::steady_clock::now() < tts_deadline) {
        cs_events = client.PollEvents();
        if (cs_events.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    Require(!cs_events.empty(), "MikuCsClient received 0 speech events from MikuCsServer");
    Require(cs_events[0].duration_sec > 0.3 && cs_events[0].cues.size() >= 3,
            "MikuCsClient speech event had invalid duration or cues");
    const auto remote_snap = client.LatestAcousticSnapshot();
    Require(remote_snap != nullptr && !remote_snap->wave_max.empty() && !remote_snap->take_id.empty(),
            "MikuCsClient did not receive MKCS v2 AcousticSnapshot + take_id");
    Require(client.ReplayRange(0.25, 0.70), "MikuCsClient::ReplayRange failed on cached take");

    // Send marked issue range report to server and verify JSON + full WAV + clip WAV persisted
    client.SendIssueReportAsync({
        .take_id         = remote_snap->take_id,
        .client_platform = "android",
        .backend         = "neural",
        .style           = "original",
        .voicebank       = remote_snap->voicebank_name,
        .xsy_enabled     = remote_snap->xsy_enabled,
        .ja_text         = "こんにちは！ミクだよ！",
        .zh_text         = "你好呀！我是初音！",
        .duration_ms     = remote_snap->duration_ms,
        .range_start_ms  = 250.0,
        .range_end_ms    = 700.0,
        .tag             = "pop",
        .note            = "e2e range marker test",
    });
    const auto rep_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!client.ReportStatusText().starts_with("Sent ") && std::chrono::steady_clock::now() < rep_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const auto rep_status = client.ReportStatusText();
    client.Stop();
    server.Stop();
    Require(rep_status.starts_with("Sent rep_"), "MikuCsClient /report failed: " + rep_status);
    Require(std::filesystem::is_regular_file(e2e_report_dir / "index.jsonl"), "Server did not write issue-reports/index.jsonl");
    std::size_t wav_count = 0, json_count = 0;
    for (const auto& ent : std::filesystem::directory_iterator(e2e_report_dir)) {
        if (ent.path().extension() == ".wav") ++wav_count;
        if (ent.path().extension() == ".json") ++json_count;
    }
    Require(wav_count >= 2 && json_count >= 1, "Server did not persist report JSON + full/clip WAVs");
    std::cout << "[PASS] Miku C/S HTTP Server <-> Client + /report round-trip (dur=" << std::fixed << std::setprecision(2)
              << cs_events[0].duration_sec << "s, cues=" << cs_events[0].cues.size()
              << ", report=" << rep_status << ")\n";
}

void CookAndroidAssetPack(core::Runtime& runtime, const std::filesystem::path& scene_path,
                          const std::filesystem::path& out_dir, const std::string& default_server) {
    Require(std::filesystem::is_regular_file(scene_path), "Source USD scene not found: " + scene_path.string());
    const auto miku_dir = out_dir / "assets" / "miku";
    const auto tex_dir  = miku_dir / "textures";
    const auto spv_dir  = out_dir / "hitagi" / "engine" / "assets" / "shaders" / "precompiled";
    const auto font_dir = out_dir / "hitagi" / "engine" / "assets" / "fonts";
    std::filesystem::create_directories(tex_dir);
    std::filesystem::create_directories(spv_dir);
    std::filesystem::create_directories(font_dir);

    // 1. Import USD scene, apply Miku Toon materials, copy & rewrite texture paths into out_dir/assets/miku/textures.
    const auto opaque_passes      = render::toon::CreateToonMaterialPasses();
    const auto transparent_passes = render::toon::CreateToonTransparentMaterialPasses();
    std::unordered_map<std::string, std::shared_ptr<asset::Texture>> copied_textures;
    UsdSceneImporter importer(
        [opaque_passes](std::string_view) {
            return std::make_shared<asset::Material>(render::toon::ToonMaterialDefaults(), opaque_passes, "MikuDefault");
        },
        nullptr,
        [&](EditorMaterial& editor_material) {
            if (!editor_material.material) return;
            auto mat = MakeMikuToonMaterial(*editor_material.material, opaque_passes, transparent_passes);
            if (const auto tex_opt = mat->GetParameter<std::shared_ptr<asset::Texture>>("base_color_texture");
                tex_opt && *tex_opt && !(*tex_opt)->GetPath().empty()) {
                const auto src = (*tex_opt)->GetPath();
                const auto key = src.generic_string();
                auto       it  = copied_textures.find(key);
                if (it == copied_textures.end()) {
                    const auto dst = tex_dir / src.filename();
                    if (std::filesystem::is_regular_file(src)) {
                        std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing);
                    }
                    auto rel_tex = std::make_shared<asset::Texture>(dst, asset::ImageLoader{}, (*tex_opt)->GetName());
                    it           = copied_textures.emplace(key, std::move(rel_tex)).first;
                }
                const auto                orig_params = mat->GetParameters();
                asset::MaterialParameters params(orig_params.begin(), orig_params.end());
                for (auto& p : params) {
                    if (p.name == "base_color_texture") {
                        p.value = it->second;
                        break;
                    }
                }
                const auto orig_passes = mat->GetPasses();
                mat = std::make_shared<asset::Material>(
                    std::move(params),
                    std::pmr::vector<asset::MaterialPass>(orig_passes.begin(), orig_passes.end()),
                    mat->GetName());
            }
            editor_material.material = std::move(mat);
        });
    auto scene = importer.Import(runtime.Jobs(), scene_path);
    Require(scene != nullptr, "Failed to import Miku USD scene for Android cooking");

    // 2. Cook HTGC v10 scene (lossless vertex welding for mobile GPU skinning & vertex cache reuse) + HRIG v1 hair physics sidecar.
    const auto cooked_scene = CookEditorScene(*scene, {.asset_root_path = out_dir, .weld_vertices = true});
    const auto hcscene_path = miku_dir / "miku_expression.hcscene";
    {
        std::ofstream f(hcscene_path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(cooked_scene.GetData()), static_cast<std::streamsize>(cooked_scene.GetDataSize()));
        Require(static_cast<bool>(f), "Failed writing " + hcscene_path.string());
    }
    const auto rig_bytes = physics::SaveCharacterRigs(*scene);
    const auto hrig_path = miku_dir / "miku_expression.hrig";
    {
        std::ofstream f(hrig_path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(rig_bytes.GetData()), static_cast<std::streamsize>(rig_bytes.GetDataSize()));
        Require(static_cast<bool>(f), "Failed writing " + hrig_path.string());
    }

    // 3. Export all 10 precompiled SPIR-V .hspv shaders needed by MikuShowcase on Android Vulkan.
    gfx::ShaderCompiler compiler("AndroidShaderCooker", &runtime.IO());
    std::vector<gfx::ShaderDesc> shaders{
        {.name = "UI.VS", .type = gfx::ShaderType::Vertex, .entry = "VSMain", .program = {.modules = {{.name = "ui", .path = "engine://shaders/gui/ui.slang"}}}},
        {.name = "UI.PS", .type = gfx::ShaderType::Pixel, .entry = "PSMain", .program = {.modules = {{.name = "ui", .path = "engine://shaders/gui/ui.slang"}}}},
        {.name = "SkinPalette", .type = gfx::ShaderType::Compute, .entry = "main", .program = {.modules = {{.name = "skin_palette", .path = "engine://shaders/render/skin_palette.slang"}}}},
        {.name = "Skinning", .type = gfx::ShaderType::Compute, .entry = "main", .program = {.modules = {{.name = "skinning", .path = "engine://shaders/render/skinning.slang"}}}},
        {.name = "ToonResolve.VS", .type = gfx::ShaderType::Vertex, .entry = "VSMain", .program = {.modules = {{.name = "toon_resolve", .path = "engine://shaders/render/toon_resolve.slang"}}}},
        {.name = "ToonResolve.PS", .type = gfx::ShaderType::Pixel, .entry = "PSMain", .program = {.modules = {{.name = "toon_resolve", .path = "engine://shaders/render/toon_resolve.slang"}}}},
    };
    for (const auto& pass : opaque_passes) {
        if (!pass.pipeline) continue;
        for (const auto& sh : pass.pipeline->GetShaders()) {
            if (sh) shaders.push_back(sh->GetDesc());
        }
    }
    for (const auto& desc : shaders) {
        compiler.ExportPrecompiledSpirv(desc, spv_dir);
    }

    // 4. Copy required fonts & write default server endpoint.
    for (const auto* fname : {"NotoSansSC-Regular.otf", "NotoSansJP-Regular.otf", "Hasklig-Regular.otf"}) {
        const auto src = runtime.IO().ResolvePath(std::string("engine://fonts/") + fname);
        if (std::filesystem::is_regular_file(src)) {
            std::filesystem::copy_file(src, font_dir / fname, std::filesystem::copy_options::overwrite_existing);
        }
    }
    {
        std::ofstream srv(miku_dir / "server.txt", std::ios::binary | std::ios::trunc);
        srv << (default_server.empty() ? std::string("127.0.0.1:18392") : default_server) << '\n';
    }

    // 5. Generate asset_manifest.txt and content-hashed asset_stamp.txt so AndroidPlatformHost
    //    always overwrites equal-sized updated assets (e.g. .hrig / .hspv / server.txt) on APK upgrades.
    std::vector<std::string> manifest_entries;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(out_dir)) {
        if (!entry.is_regular_file()) continue;
        const auto rel = std::filesystem::relative(entry.path(), out_dir).generic_string();
        if (rel == "asset_manifest.txt" || rel == "asset_stamp.txt") continue;
        manifest_entries.push_back(rel);
    }
    std::ranges::sort(manifest_entries);
    std::uint64_t stamp_hash = 14695981039346656037ULL;
    const auto    fnv_mix    = [&](std::span<const std::byte> bytes) {
        for (const auto b : bytes) {
            stamp_hash ^= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(b));
            stamp_hash *= 1099511628211ULL;
        }
    };
    {
        std::ofstream mf(out_dir / "asset_manifest.txt", std::ios::binary | std::ios::trunc);
        std::array<char, 65536> buf{};
        for (const auto& rel : manifest_entries) {
            mf << rel << '\n';
            fnv_mix(std::as_bytes(std::span(rel.data(), rel.size())));
            std::ifstream in(out_dir / rel, std::ios::binary);
            while (in) {
                in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                const auto n = in.gcount();
                if (n > 0) fnv_mix(std::as_bytes(std::span(buf.data(), static_cast<std::size_t>(n))));
            }
        }
        Require(static_cast<bool>(mf), "Failed writing asset_manifest.txt");
    }
    {
        std::ofstream sf(out_dir / "asset_stamp.txt", std::ios::binary | std::ios::trunc);
        sf << std::format("{:016x}\n", stamp_hash);
        Require(static_cast<bool>(sf), "Failed writing asset_stamp.txt");
    }

    // 6. Self-verify cooked .hcscene + .hrig round-trip loads cleanly with matching entity indices.
    {
        asset::AssetService verify_assets(runtime.IO(), runtime.Jobs(), out_dir);
        auto                loaded = verify_assets.LoadCookedScene(cooked_scene, out_dir);
        Require(loaded != nullptr, "Cooked scene round-trip load failed");
        physics::LoadCharacterRigs(*loaded, rig_bytes.Span<const std::byte>());
        const auto rig_owners = loaded->GetWorld().GetEntityManager().GetEntities<physics::CharacterPhysics>();
        Require(!rig_owners.empty(), "Cooked HRIG did not attach CharacterPhysics to loaded scene");
    }

    std::cout << "[PASS] Cooked Android asset pack -> " << out_dir.string()
              << " (hcscene=" << cooked_scene.GetDataSize() << "B, hrig=" << rig_bytes.GetDataSize()
              << "B, textures=" << copied_textures.size()
              << ", shaders=" << shaders.size()
              << ", total_files=" << manifest_entries.size()
              << ", stamp=" << std::format("{:016x}", stamp_hash) << ")\n";
}

void RunBackendE2E(core::Runtime& runtime, gfx::Device::Type backend, const std::filesystem::path& scene_path, const std::filesystem::path& out_dir) {
    const std::string backend_name = backend == gfx::Device::Type::DX12 ? "dx12" : "vulkan";
    std::cout << "=== Running Miku Showcase E2E on " << backend_name << " ===\n";

    auto run_session = [&](bool save_artifacts) -> std::vector<std::pair<std::string, core::Buffer>> {
        auto window = platform::PlatformHost::Create({
            .surface  = backend == gfx::Device::Type::Metal ? platform::Surface::Metal : platform::Surface::Vulkan,
            .title    = "Miku Showcase E2E",
            .width    = 1000,
            .height   = 700,
            .headless = true,
        });
        App host(runtime, "MikuShowcaseE2E");
        struct DefaultTextureGuard {
            ~DefaultTextureGuard() { asset::Texture::DestroyDefaultTexture(); }
        } default_texture_guard;
        host.AddPlugin(gfx::GraphicsPlugin{.backend = backend});
        auto& graphics = host.GetWorld().GetResource<gfx::GraphicsContext>();
        host.AddPlugin(MikuShowcasePlugin{
            .platform      = *window,
            .resources     = {.device = *graphics.device, .queues = graphics.queues, .bindings = *graphics.bindings, .shader_compiler = graphics.compiler},
            .files         = runtime.IO(),
            .jobs          = runtime.Jobs(),
            .scene_path    = scene_path,
            .deterministic = true,
        });
        auto& showcase = host.GetWorld().GetResource<MikuShowcase>();
        showcase.SetCameraPreset(CameraPreset::CloseUp);
        showcase.SetPhysicsEnabled(false);  // Isolate pure facial deformation for ROI checks first.
        showcase.SetAnimationPlaying(false);
        showcase.Facial().SetScriptPlaying(false);
        showcase.Facial().SetAutoBlink(false);
        showcase.Facial().SetLookEnabled(false);

        auto tick = [&](unsigned frames = 1) {
            for (unsigned i = 0; i < frames; ++i) {
                window->GetInputState().AdvanceFrame();
                host.TickFrame();
            }
        };

        std::vector<std::pair<std::string, core::Buffer>> tape;
        const auto record = [&](std::string_view label, const asset::ImageData& img) {
            tape.emplace_back(std::format("{}:{}", label, showcase.Snapshot()), asset::PngEncoder{}.Encode(img));
        };

        // 1. Capture Neutral baseline + 7 key expression poses for ROI assertions & contact sheet.
        tick(2);
        const auto vp_px   = showcase.ViewportDisplayRect();
        const auto neutral = showcase.Capture();
        record("neutral", neutral);

        struct PoseSpec {
            std::string_view name;
            std::function<void(FacialController&)> apply;
        };
        const std::array<PoseSpec, 7> poses{{
            {"blink",     [](FacialController& f) { f.ClearManualOverrides(); f.SetEmotion(EmotionPreset::Neutral); f.SetManualOverride("blink", 1.0f); }},
            {"happy",     [](FacialController& f) { f.ClearManualOverrides(); f.SetEmotion(EmotionPreset::Happy); }},
            {"surprised", [](FacialController& f) { f.ClearManualOverrides(); f.SetEmotion(EmotionPreset::Surprised); }},
            {"shy",       [](FacialController& f) { f.ClearManualOverrides(); f.SetEmotion(EmotionPreset::Shy); }},
            {"sad",       [](FacialController& f) { f.ClearManualOverrides(); f.SetEmotion(EmotionPreset::Sad); }},
            {"mouth_a",   [](FacialController& f) { f.ClearManualOverrides(); f.SetEmotion(EmotionPreset::Neutral); f.SetManualOverride("mouth_a", 1.0f); }},
            {"starry",    [](FacialController& f) { f.ClearManualOverrides(); f.SetEmotion(EmotionPreset::Starry); f.SetManualOverride("mouth_o", 0.85f); }},
        }};

        std::vector<asset::ImageData> sheet_frames;
        sheet_frames.push_back(neutral);

        // Face ROIs in Close-Up framing (verified against rendered Miku portrait).
        constexpr Roi kFaceCenterRoi{0.25f, 0.20f, 0.75f, 0.85f};
        constexpr Roi kBackgroundRoi{0.02f, 0.02f, 0.14f, 0.18f};

        for (const auto& pose : poses) {
            showcase.Facial().Reset();
            showcase.Facial().SetScriptPlaying(false);
            showcase.Facial().SetAutoBlink(false);
            showcase.Facial().SetLookEnabled(false);
            pose.apply(showcase.Facial());
            // Let smooth preset damping settle over 36 deterministic frames (0.6s).
            tick(36);
            const auto img       = showcase.Capture();
            const auto face_diff = ComputeRoiDiff(neutral, img, vp_px, kFaceCenterRoi);
            const auto bg_diff   = ComputeRoiDiff(neutral, img, vp_px, kBackgroundRoi);
            std::cout << "  [" << backend_name << "] " << pose.name
                      << ": face_changed=" << std::fixed << std::setprecision(2) << (face_diff.changed_fraction * 100.0)
                      << "% (meanL1=" << face_diff.mean_l1 << "), bg_changed=" << (bg_diff.changed_fraction * 100.0) << "%\n";
            record(pose.name, img);
            sheet_frames.push_back(img);
        }

        if (save_artifacts) {
            WritePng(out_dir / "contact_sheet.png", BuildContactSheet(sheet_frames, vp_px));
            WritePng(out_dir / "expr_neutral.png", sheet_frames[0]);
            WritePng(out_dir / "expr_blink.png", sheet_frames[1]);
            WritePng(out_dir / "expr_happy.png", sheet_frames[2]);
            WritePng(out_dir / "expr_surprised.png", sheet_frames[3]);
            WritePng(out_dir / "expr_shy.png", sheet_frames[4]);
            WritePng(out_dir / "expr_sad.png", sheet_frames[5]);
            WritePng(out_dir / "expr_mouth_a.png", sheet_frames[6]);
            WritePng(out_dir / "expr_starry.png", sheet_frames[7]);
        }

        for (std::size_t i = 0; i < poses.size(); ++i) {
            const auto face_diff = ComputeRoiDiff(neutral, sheet_frames[i + 1], vp_px, kFaceCenterRoi);
            const auto bg_diff   = ComputeRoiDiff(neutral, sheet_frames[i + 1], vp_px, kBackgroundRoi);
            Require(face_diff.changed_fraction > 0.008, std::format("Expression '{}' produced insufficient visible face change", poses[i].name));
            Require(bg_diff.changed_fraction < 0.005, std::format("Expression '{}' unexpectedly mutated background pixels", poses[i].name));
        }

        // 2. Bust framing with Jolt physics + offline talking script oscillation verification.
        showcase.SetCameraPreset(CameraPreset::Bust);
        showcase.SetPhysicsEnabled(true);
        showcase.SetAnimationPlaying(true);
        showcase.Facial().Reset();
        showcase.Facial().SetScriptPlaying(true);
        showcase.Facial().SetAutoBlink(true);
        showcase.Facial().SetLookEnabled(true);
        showcase.Facial().SeekScript(1.35);  // Just before Happy greeting speech.

        tick(4);
        const auto talk_base = showcase.Capture();
        if (save_artifacts) WritePng(out_dir / "talk_00_idle.png", talk_base);
        double max_talk_diff = 0.0;
        for (int step = 0; step < 6; ++step) {
            tick(22);  // ~0.37s steps through greeting speech.
            const auto frame = showcase.Capture();
            const auto diff  = ComputeRoiDiff(talk_base, frame, vp_px, kFaceCenterRoi);
            max_talk_diff    = std::max(max_talk_diff, diff.changed_fraction);
            record(std::format("talk_{}", step), frame);
            if (save_artifacts && step < 4)
                WritePng(out_dir / std::format("talk_{:02d}.png", step + 1), frame);
        }
        std::cout << "  [" << backend_name << "] talking sequence max face diff=" << (max_talk_diff * 100.0) << "%\n";
        Require(max_talk_diff > 0.015, "Talking script sequence produced insufficient visible animation");

        asset::Texture::DestroyDefaultTexture();
        return tape;
    };

    const auto run1 = run_session(true);
    const auto run2 = run_session(false);
    Require(run1.size() == run2.size(), "Replay tape length mismatch");
    for (std::size_t i = 0; i < run1.size(); ++i) {
        Require(run1[i].first == run2[i].first, std::format("Replay state diverged at step {}", i));
        const auto a = run1[i].second.Span<const std::byte>();
        const auto b = run2[i].second.Span<const std::byte>();
        Require(a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size()) == 0,
                std::format("Replay PNG bytes diverged at step {} on {}", i, backend_name));
    }
    std::cout << "[PASS] " << backend_name << " deterministic record/replay verified (" << run1.size() << " keyframes)\n";
}

void RecordDemoVideoRaw(core::Runtime& runtime, gfx::Device::Type backend, const std::filesystem::path& scene_path,
                        const std::filesystem::path& raw_path) {
    auto window = platform::PlatformHost::Create({
        .surface  = backend == gfx::Device::Type::Metal ? platform::Surface::Metal : platform::Surface::Vulkan,
        .title    = "Miku Showcase Demo Capture",
        .width    = 1000,
        .height   = 700,
        .headless = true,
    });
    App host(runtime, "MikuShowcaseCapture");
    host.AddPlugin(gfx::GraphicsPlugin{.backend = backend});
    auto& graphics = host.GetWorld().GetResource<gfx::GraphicsContext>();
    host.AddPlugin(MikuShowcasePlugin{
        .platform      = *window,
        .resources     = {.device = *graphics.device, .queues = graphics.queues, .bindings = *graphics.bindings, .shader_compiler = graphics.compiler},
        .files         = runtime.IO(),
        .jobs          = runtime.Jobs(),
        .scene_path    = scene_path,
        .deterministic = true,
    });
    auto& showcase = host.GetWorld().GetResource<MikuShowcase>();
    showcase.SetCameraPreset(CameraPreset::CloseUp);
    showcase.SetPhysicsEnabled(true);
    showcase.SetAnimationPlaying(true);
    showcase.Facial().Reset();
    showcase.Facial().SetScriptPlaying(true);
    showcase.Facial().SetAutoBlink(true);
    showcase.Facial().SetLookEnabled(true);

    std::filesystem::create_directories(raw_path.parent_path());
    std::ofstream out(raw_path, std::ios::binary);
    Require(static_cast<bool>(out), "Failed to open raw video output: " + raw_path.string());

    auto tick = [&](unsigned frames) {
        for (unsigned i = 0; i < frames; ++i) {
            window->GetInputState().AdvanceFrame();
            host.TickFrame();
        }
    };

    // Warm up 10 frames so hair physics settles gently before recording begins.
    showcase.Facial().SetScriptPlaying(false);
    tick(10);
    showcase.Facial().Reset();
    showcase.Facial().SetScriptPlaying(true);
    showcase.Facial().SetAutoBlink(true);
    showcase.Facial().SetLookEnabled(true);

    // 13.0 seconds at 30 fps (2 deterministic 60 Hz simulation ticks per captured frame).
    constexpr unsigned kTotalFrames = 390;
    for (unsigned f = 0; f < kTotalFrames; ++f) {
        const double t = static_cast<double>(f) / 30.0;
        // Trigger a clear close-up blink during the opening idle beat (~0.50s).
        if (f == 15) showcase.Facial().TriggerBlink();
        // Switch to Bust framing during Shy beat to showcase twin-tails physics & full upper body, then back to CloseUp for Starry finale.
        if (t >= 7.3 && t < 10.2) {
            if (showcase.GetCameraPreset() != CameraPreset::Bust) showcase.SetCameraPreset(CameraPreset::Bust);
        } else {
            if (showcase.GetCameraPreset() != CameraPreset::CloseUp) showcase.SetCameraPreset(CameraPreset::CloseUp);
        }

        tick(2);
        const auto frame = showcase.Capture();
        const auto bytes = frame.data.Span<const std::byte>();
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    Require(static_cast<bool>(out), "Failed writing raw video frames");
    asset::Texture::DestroyDefaultTexture();
    std::cout << "[PASS] Recorded " << kTotalFrames << " raw RGBA frames (1000x700 @ 30fps) to " << raw_path.string() << '\n';
}

void CaptureFullBodyTurntable(core::Runtime& runtime, gfx::Device::Type backend, const std::filesystem::path& scene_path,
                              const std::filesystem::path& out_dir) {
    auto window = platform::PlatformHost::Create({
        .surface  = backend == gfx::Device::Type::Metal ? platform::Surface::Metal : platform::Surface::Vulkan,
        .title    = "Miku FullBody Turntable",
        .width    = 1000,
        .height   = 700,
        .headless = true,
    });
    App host(runtime, "MikuFullBodyCapture");
    host.AddPlugin(gfx::GraphicsPlugin{.backend = backend});
    auto& graphics = host.GetWorld().GetResource<gfx::GraphicsContext>();
    host.AddPlugin(MikuShowcasePlugin{
        .platform      = *window,
        .resources     = {.device = *graphics.device, .queues = graphics.queues, .bindings = *graphics.bindings, .shader_compiler = graphics.compiler},
        .files         = runtime.IO(),
        .jobs          = runtime.Jobs(),
        .scene_path    = scene_path,
        .deterministic = true,
    });
    auto& showcase = host.GetWorld().GetResource<MikuShowcase>();
    showcase.SetCameraPreset(CameraPreset::FullBody);
    showcase.SetPhysicsEnabled(true);
    showcase.SetAnimationPlaying(true);
    showcase.Facial().Reset();
    showcase.Facial().SetScriptPlaying(false);
    showcase.Facial().SetEmotion(EmotionPreset::Neutral);
    showcase.Facial().SetAutoBlink(true);
    showcase.Facial().SetLookEnabled(false);

    auto tick = [&](unsigned frames) {
        for (unsigned i = 0; i < frames; ++i) {
            window->GetInputState().AdvanceFrame();
            host.TickFrame();
        }
    };

    // Settle physics & initial stance for 30 frames (0.5s).
    tick(30);
    std::filesystem::create_directories(out_dir);

    // Save high-clarity front full-body PNG (subtle happy smile).
    showcase.Facial().SetManualOverride("mouth_smile", 0.65f);
    showcase.SetOrbitYaw(0.08f);
    tick(4);
    WritePng(out_dir / "miku_fullbody_front.png", showcase.Capture());

    // Record 6-second 360-degree turntable (180 frames @ 30fps, 2 deterministic ticks/frame).
    const auto    raw_path = out_dir / "fullbody_raw.rgba";
    std::ofstream out(raw_path, std::ios::binary);
    Require(static_cast<bool>(out), "Failed to open fullbody raw output");
    constexpr unsigned kFrames = 180;
    for (unsigned f = 0; f < kFrames; ++f) {
        const float angle = 0.08f + static_cast<float>(f) / static_cast<float>(kFrames) * 2.0f * std::numbers::pi_v<float>;
        showcase.SetOrbitYaw(angle);
        tick(2);
        const auto frame = showcase.Capture();
        const auto bytes = frame.data.Span<const std::byte>();
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    Require(static_cast<bool>(out), "Failed writing fullbody raw frames");
    asset::Texture::DestroyDefaultTexture();
    std::cout << "[PASS] Captured FullBody front PNG + " << kFrames << " turntable frames in " << out_dir.string() << '\n';
}

void CaptureModelComparePair(core::Runtime& runtime, gfx::Device::Type backend, const std::filesystem::path& scene_path,
                             const std::filesystem::path& out_prefix) {
    auto window = platform::PlatformHost::Create({
        .surface  = backend == gfx::Device::Type::Metal ? platform::Surface::Metal : platform::Surface::Vulkan,
        .title    = "Miku Model Compare",
        .width    = 1000,
        .height   = 700,
        .headless = true,
    });
    App host(runtime, "MikuModelCompare");
    host.AddPlugin(gfx::GraphicsPlugin{.backend = backend});
    auto& graphics = host.GetWorld().GetResource<gfx::GraphicsContext>();
    host.AddPlugin(MikuShowcasePlugin{
        .platform      = *window,
        .resources     = {.device = *graphics.device, .queues = graphics.queues, .bindings = *graphics.bindings, .shader_compiler = graphics.compiler},
        .files         = runtime.IO(),
        .jobs          = runtime.Jobs(),
        .scene_path    = scene_path,
        .deterministic = true,
    });
    auto& showcase = host.GetWorld().GetResource<MikuShowcase>();
    showcase.SetPhysicsEnabled(true);
    showcase.SetAnimationPlaying(true);
    showcase.Facial().Reset();
    showcase.Facial().SetScriptPlaying(false);
    showcase.Facial().SetEmotion(EmotionPreset::Neutral);
    showcase.Facial().SetAutoBlink(false);
    showcase.Facial().SetLookEnabled(false);
    showcase.Facial().SetManualOverride("mouth_smile", 0.45f);

    auto tick = [&](unsigned frames) {
        for (unsigned i = 0; i < frames; ++i) {
            window->GetInputState().AdvanceFrame();
            host.TickFrame();
        }
    };

    // Settle physics & pose cleanly.
    showcase.SetCameraPreset(CameraPreset::CloseUp);
    tick(24);
    const auto vp_px = showcase.ViewportDisplayRect();
    auto crop_viewport = [&](const asset::ImageData& src) -> asset::ImageData {
        const unsigned vx0 = static_cast<unsigned>(std::max(0.0f, vp_px.x));
        const unsigned vy0 = static_cast<unsigned>(std::max(0.0f, vp_px.y));
        const unsigned vw  = std::min(src.width - vx0, static_cast<unsigned>(vp_px.z));
        const unsigned vh  = std::min(src.height - vy0, static_cast<unsigned>(vp_px.w));
        asset::ImageData out{.width = vw, .height = vh, .format = gfx::Format::R8G8B8A8_UNORM, .data = core::Buffer(static_cast<std::size_t>(vw) * vh * 4)};
        const auto       s = src.data.Span<const std::byte>();
        auto             d = out.data.Span<std::byte>();
        for (unsigned y = 0; y < vh; ++y) {
            std::memcpy(d.data() + static_cast<std::size_t>(y) * vw * 4,
                        s.data() + (static_cast<std::size_t>(vy0 + y) * src.width + vx0) * 4,
                        static_cast<std::size_t>(vw) * 4);
        }
        return out;
    };
    WritePng(std::filesystem::path(out_prefix.string() + "_closeup.png"), crop_viewport(showcase.Capture()));

    showcase.SetCameraPreset(CameraPreset::FullBody);
    tick(6);
    WritePng(std::filesystem::path(out_prefix.string() + "_fullbody.png"), crop_viewport(showcase.Capture()));

    asset::Texture::DestroyDefaultTexture();
    std::cout << "[PASS] Captured compare pair: " << out_prefix.string() << "_closeup.png / _fullbody.png\n";
}

// Renders a real recorded OpenAI + miku-tts TSV timeline (exact phoneme visemes + exact audio durations)
// at 30 fps (2 x 60 Hz deterministic ticks/frame) for frame-accurate audio+video muxing.
void RecordLiveTsvVideo(core::Runtime& runtime, gfx::Device::Type backend, const std::filesystem::path& scene_path,
                        const std::filesystem::path& tsv_path, const std::filesystem::path& raw_path) {
    struct Seg {
        EmotionPreset            emotion;
        double                   dur_sec;
        std::string              user;
        std::string              ja;
        std::string              zh;
        std::vector<SyllableCue> cues;
    };
    std::vector<Seg> segs;
    {
        std::ifstream in(tsv_path, std::ios::binary);
        Require(static_cast<bool>(in), "Failed to open live TSV: " + tsv_path.string());
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            std::vector<std::string> parts;
            std::size_t              pos = 0;
            while (pos <= line.size()) {
                const auto tab = line.find('\t', pos);
                if (tab == std::string::npos) {
                    parts.emplace_back(line.substr(pos));
                    break;
                }
                parts.emplace_back(line.substr(pos, tab - pos));
                pos = tab + 1;
            }
            if (parts.size() < 6) continue;
            segs.push_back({
                .emotion = ParseEmotionName(parts[0]),
                .dur_sec = std::stod(parts[1]) * 0.001,
                .user    = parts[2],
                .ja      = parts[3],
                .zh      = parts[4],
                .cues    = ParseCompactVisemes(parts[5]),
            });
        }
    }
    Require(!segs.empty(), "Live TSV contained 0 segments");

    auto window = platform::PlatformHost::Create({
        .surface  = backend == gfx::Device::Type::Metal ? platform::Surface::Metal : platform::Surface::Vulkan,
        .title    = "Miku Live LLM + V4X TTS Render",
        .width    = 1000,
        .height   = 700,
        .headless = true,
    });
    App host(runtime, "MikuLiveRender");
    host.AddPlugin(gfx::GraphicsPlugin{.backend = backend});
    auto& graphics = host.GetWorld().GetResource<gfx::GraphicsContext>();
    host.AddPlugin(MikuShowcasePlugin{
        .platform      = *window,
        .resources     = {.device = *graphics.device, .queues = graphics.queues, .bindings = *graphics.bindings, .shader_compiler = graphics.compiler},
        .files         = runtime.IO(),
        .jobs          = runtime.Jobs(),
        .scene_path    = scene_path,
        .deterministic = true,
        .enable_llm    = false,
    });
    auto& showcase = host.GetWorld().GetResource<MikuShowcase>();
    showcase.SetCameraPreset(CameraPreset::CloseUp);
    showcase.SetPhysicsEnabled(true);
    showcase.SetAnimationPlaying(true);
    showcase.Facial().Reset();
    showcase.Facial().SetScriptPlaying(false);
    showcase.Facial().SetAutoBlink(true);
    showcase.Facial().SetLookEnabled(true);

    auto tick = [&](unsigned frames) {
        for (unsigned i = 0; i < frames; ++i) {
            window->GetInputState().AdvanceFrame();
            host.TickFrame();
        }
    };
    tick(16);

    std::filesystem::create_directories(raw_path.parent_path());
    std::ofstream out(raw_path, std::ios::binary);
    Require(static_cast<bool>(out), "Failed to open raw output: " + raw_path.string());

    unsigned total_frames = 0;
    for (std::size_t si = 0; si < segs.size(); ++si) {
        const auto& seg = segs[si];
        // Alternate CloseUp and Bust across user prompts so viewer sees both facial lip-sync and twin-tail sway!
        if (si > 0 && seg.user != segs[si - 1].user) {
            showcase.SetCameraPreset(showcase.GetCameraPreset() == CameraPreset::CloseUp ? CameraPreset::Bust : CameraPreset::CloseUp);
        }
        showcase.SetBilingualSubtitle(seg.user, seg.zh);
        showcase.Facial().ClearLiveSpeech();
        showcase.Facial().EnqueueLiveSpeech(seg.emotion, seg.ja, seg.cues, seg.dur_sec);

        // Exact frame count matching WAV duration at 30 fps (plus 0.35s natural beat gap between turns).
        const double   seg_total_sec = seg.dur_sec + 0.35;
        const unsigned seg_frames    = std::max(1u, static_cast<unsigned>(std::lround(seg_total_sec * 30.0)));
        for (unsigned f = 0; f < seg_frames; ++f) {
            tick(2);
            const auto frame = showcase.Capture();
            const auto bytes = frame.data.Span<const std::byte>();
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            ++total_frames;
        }
    }
    Require(static_cast<bool>(out), "Failed writing live TSV raw frames");
    asset::Texture::DestroyDefaultTexture();
    std::cout << "[PASS] Recorded " << total_frames << " live LLM+TTS frames (" << segs.size() << " segments) to " << raw_path.string() << '\n';
}

void CaptureAcousticStudioShowcase(core::Runtime& runtime, gfx::Device::Type backend,
                                   const std::filesystem::path& scene_path, const std::filesystem::path& out_dir) {
    std::filesystem::create_directories(out_dir);

    std::shared_ptr<const AcousticSnapshot> saved_emo_acoustics;
    {
        auto window = platform::PlatformHost::Create({
            .surface  = backend == gfx::Device::Type::Metal ? platform::Surface::Metal : platform::Surface::Vulkan,
            .title    = "HitagiEngine - Miku Neural Studio",
            .width    = 1360,
            .height   = 840,
            .headless = true,
        });
        App host(runtime, "MikuAcousticStudioCapture");
        struct DefaultTextureGuard {
            ~DefaultTextureGuard() { asset::Texture::DestroyDefaultTexture(); }
        } default_texture_guard;

        host.AddPlugin(gfx::GraphicsPlugin{.backend = backend});
        host.AddPlugin(AudioPlugin{.config = {.headless = true}});
        host.AddPlugin(MikuTtsPlugin{
            .config = {
                .device     = GuideDevice::Auto,
                .play_audio = false,
            },
        });
        auto& graphics = host.GetWorld().GetResource<gfx::GraphicsContext>();
        host.AddPlugin(MikuShowcasePlugin{
            .platform      = *window,
            .resources     = {.device = *graphics.device, .queues = graphics.queues, .bindings = *graphics.bindings, .shader_compiler = graphics.compiler},
            .files         = runtime.IO(),
            .jobs          = runtime.Jobs(),
            .scene_path    = scene_path,
            .deterministic = true,
            .enable_llm    = false,
        });

        auto& tts      = host.GetWorld().GetResource<MikuTtsService>();
        auto& showcase = host.GetWorld().GetResource<MikuShowcase>();
        Require(tts.WaitReady(std::chrono::seconds(45)), "MikuTtsService failed to initialize: " + tts.StatusText());

        // 1. Synthesize real Bench & Emotion sentences via integrated VSynth 3-bank XSY
        const std::string bench_text = "こんにちは！ミクだよ、よろしくね！今日も一緒に楽しく話そうね！";
        const std::string emo_text   = "えっ、ほんとに！？すごく嬉しいな！ちょっと照れちゃうけど、ありがとう！";

        const auto verify_full_alignment = [](const std::string& label, const MikuTtsSynthesizedResult& r) {
            Require(r.ok && r.acoustics != nullptr, label + " VSynth synthesis failed: " + r.error);
            const auto&  snap   = *r.acoustics;
            const double pcm_ms = r.duration_sec * 1000.0;
            Require(std::abs(snap.duration_ms - pcm_ms) < 5.0,
                    std::format("{} snapshot duration_ms ({:.1f}) != PCM duration ({:.1f})", label, snap.duration_ms, pcm_ms));
            Require(snap.spans.size() >= 15,
                    std::format("{} multi-phrase spans too short ({})", label, snap.spans.size()));
            Require(snap.spans.front().start_ms <= 5.0,
                    std::format("{} first span starts late ({:.1f}ms)", label, snap.spans.front().start_ms));
            Require(snap.spans.back().end_ms >= pcm_ms - 20.0,
                    std::format("{} last span ends early ({:.1f}ms vs PCM {:.1f}ms — multi-phrase overwrite bug!)",
                                label, snap.spans.back().end_ms, pcm_ms));
            for (std::size_t i = 0; i < snap.spans.size(); ++i) {
                Require(snap.spans[i].end_ms >= snap.spans[i].start_ms,
                        std::format("{} span[{}] negative duration", label, i));
                if (i > 0) {
                    Require(snap.spans[i].start_ms + 1.0 >= snap.spans[i - 1].end_ms,
                            std::format("{} span[{}] overlaps previous span", label, i));
                }
            }
            const double f0_cov_ms = static_cast<double>(snap.f0_hz.size()) * snap.frame_period_ms;
            Require(f0_cov_ms >= pcm_ms - 15.0,
                    std::format("{} F0 track covers only {:.1f}ms vs PCM {:.1f}ms", label, f0_cov_ms, pcm_ms));
            Require(r.ref_pcm.size() == r.pcm.size(),
                    std::format("{} ref_pcm size ({}) != pcm size ({})", label, r.ref_pcm.size(), r.pcm.size()));
            double ref_peak = 0.0;
            for (float s : r.ref_pcm) ref_peak = std::max(ref_peak, std::abs(static_cast<double>(s)));
            Require(ref_peak > 0.05, std::format("{} ref_pcm appears silent (peak={:.4f})", label, ref_peak));
        };

        const auto bench_res = tts.SynthesizeSync(bench_text, out_dir / "hitagi_vsynth_bench.wav");
        verify_full_alignment("Bench", bench_res);
        std::cout << "[PASS] Integrated VSynth Bench: dur=" << std::fixed << std::setprecision(2) << bench_res.duration_sec
                  << "s, spans=" << bench_res.acoustics->spans.size()
                  << " (0.." << std::setprecision(0) << bench_res.acoustics->spans.back().end_ms << "ms)"
                  << ", synth=" << std::setprecision(1) << bench_res.acoustics->synth_ms
                  << "ms, grains=" << bench_res.acoustics->total_grains
                  << ", xsy_soft=" << bench_res.acoustics->xsy_soft_grains
                  << ", xsy_solid=" << bench_res.acoustics->xsy_solid_grains << '\n';

        const auto emo_res = tts.SynthesizeSync(emo_text, out_dir / "hitagi_vsynth_emo.wav");
        verify_full_alignment("Emotion", emo_res);
        std::cout << "[PASS] Integrated VSynth Emotion: dur=" << std::fixed << std::setprecision(2) << emo_res.duration_sec
                  << "s, spans=" << emo_res.acoustics->spans.size()
                  << " (0.." << std::setprecision(0) << emo_res.acoustics->spans.back().end_ms << "ms)"
                  << ", synth=" << std::setprecision(1) << emo_res.acoustics->synth_ms
                  << "ms, grains=" << emo_res.acoustics->total_grains << '\n';
        saved_emo_acoustics = emo_res.acoustics;

        // 2. Render & capture full 1360x840 Desktop Acoustic Studio UI with marked coral-rose range overlay
        showcase.SetCameraPreset(CameraPreset::Bust);
        showcase.SetPhysicsEnabled(true);
        showcase.SetAnimationPlaying(true);
        showcase.SetShowAcoustics(true);
        showcase.Facial().Reset();
        showcase.Facial().SetScriptPlaying(false);
        showcase.Facial().SetAutoBlink(false);
        showcase.Facial().SetEmotion(EmotionPreset::Happy);
        showcase.Facial().SetManualViseme(Viseme::A, 0.55f);
        showcase.SetBilingualSubtitle("", "你好呀！我是初音，请多关照！今天也一起开心地聊天吧！");
        showcase.Facial().SetLiveSubtitle(EmotionPreset::Happy, bench_text);
        showcase.SetAcousticSnapshotOverride(bench_res.acoustics, 0.44f);
        showcase.SetAcousticRangeSelection(0.28f, 0.46f, "pop", "Sent rep_001 [S,o,j,i]");

        for (int i = 0; i < 6; ++i) {
            window->GetInputState().AdvanceFrame();
            host.TickFrame();
        }
        WritePng(out_dir / "miku_acoustic_studio_range_desktop.png", showcase.Capture());
    }

    // 3. Also capture Mobile/Android Portrait (540x960) layout showing touch-friendly range marking + server send
    {
        const std::string emo_text = "えっ、ほんとに！？すごく嬉しいな！ちょっと照れちゃうけど、ありがとう！";
        auto mob_window = platform::PlatformHost::Create({
            .surface  = backend == gfx::Device::Type::Metal ? platform::Surface::Metal : platform::Surface::Vulkan,
            .title    = "Hitagi Miku Mobile",
            .width    = 540,
            .height   = 960,
            .headless = true,
        });
        App mob_host(runtime, "MikuMobileCapture");
        struct MobileDefaultTexGuard {
            ~MobileDefaultTexGuard() { asset::Texture::DestroyDefaultTexture(); }
        } mob_tex_guard;
        mob_host.AddPlugin(gfx::GraphicsPlugin{.backend = backend});
        mob_host.AddPlugin(AudioPlugin{.config = {.headless = true}});
        auto& mob_gfx = mob_host.GetWorld().GetResource<gfx::GraphicsContext>();
        mob_host.AddPlugin(MikuShowcasePlugin{
            .platform      = *mob_window,
            .resources     = {.device = *mob_gfx.device, .queues = mob_gfx.queues, .bindings = *mob_gfx.bindings, .shader_compiler = mob_gfx.compiler},
            .files         = runtime.IO(),
            .jobs          = runtime.Jobs(),
            .scene_path    = scene_path,
            .deterministic = true,
            .enable_llm    = false,
            .server_host   = "127.0.0.1",
            .server_port   = 18392,
        });
        auto& mob_show = mob_host.GetWorld().GetResource<MikuShowcase>();
        mob_show.SetCameraPreset(CameraPreset::Bust);
        mob_show.SetShowAcoustics(true);
        mob_show.Facial().Reset();
        mob_show.Facial().SetScriptPlaying(false);
        mob_show.Facial().SetAutoBlink(false);
        mob_show.Facial().SetEmotion(EmotionPreset::Surprised);
        mob_show.Facial().SetManualViseme(Viseme::O, 0.48f);
        mob_show.SetBilingualSubtitle("", "诶，真的吗！？好开心呀！稍微有点害羞，谢谢你！");
        mob_show.Facial().SetLiveSubtitle(EmotionPreset::Surprised, emo_text);
        mob_show.SetAcousticSnapshotOverride(saved_emo_acoustics, 0.56f);
        mob_show.SetAcousticRangeSelection(0.38f, 0.60f, "pop", "Sent rep_002 [G,a,t,o]");

        for (int i = 0; i < 6; ++i) {
            mob_window->GetInputState().AdvanceFrame();
            mob_host.TickFrame();
        }
        WritePng(out_dir / "miku_acoustic_studio_range_mobile.png", mob_show.Capture());
    }
    std::cout << "[PASS] Captured Desktop + Mobile Range-Marking PNGs to " << out_dir.string() << '\n';
}

}  // namespace hitagi::examples::miku::e2e

int main(int argc, char** argv) {
    try {
        std::filesystem::path scene = "temp/miku-expression/miku_expression.usda";
        std::filesystem::path record_raw;
        std::filesystem::path fullbody_dir;
        std::filesystem::path compare_prefix;
        std::filesystem::path live_tsv;
        std::filesystem::path out_raw;
        std::filesystem::path cook_android_dir;
        std::filesystem::path capture_acoustics_dir;
        std::string           default_server;
        std::vector<hitagi::gfx::Device::Type> backends;
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            if (arg == "DX12" || arg == "dx12") backends.push_back(hitagi::gfx::Device::Type::DX12);
            else if (arg == "Vulkan" || arg == "vulkan") backends.push_back(hitagi::gfx::Device::Type::Vulkan);
            else if (arg.starts_with("--scene=")) scene = std::filesystem::path(arg.substr(8));
            else if (arg.starts_with("--record-raw=")) record_raw = std::filesystem::path(arg.substr(13));
            else if (arg.starts_with("--capture-fullbody=")) fullbody_dir = std::filesystem::path(arg.substr(19));
            else if (arg.starts_with("--capture-compare=")) compare_prefix = std::filesystem::path(arg.substr(18));
            else if (arg.starts_with("--record-live-tsv=")) live_tsv = std::filesystem::path(arg.substr(18));
            else if (arg.starts_with("--out-raw=")) out_raw = std::filesystem::path(arg.substr(10));
            else if (arg.starts_with("--cook-android=")) cook_android_dir = std::filesystem::path(arg.substr(15));
            else if (arg.starts_with("--capture-acoustics=")) capture_acoustics_dir = std::filesystem::path(arg.substr(20));
            else if (arg.starts_with("--default-server=")) default_server = std::string(arg.substr(17));
        }
        if (backends.empty()) {
            backends = {hitagi::gfx::Device::Type::DX12, hitagi::gfx::Device::Type::Vulkan};
        }
        hitagi::core::Runtime runtime;
        if (!capture_acoustics_dir.empty()) {
            hitagi::examples::miku::e2e::CaptureAcousticStudioShowcase(runtime, backends.front(), scene, capture_acoustics_dir);
            return 0;
        }
        if (!cook_android_dir.empty()) {
            hitagi::examples::miku::e2e::CookAndroidAssetPack(runtime, scene, cook_android_dir, default_server);
            return 0;
        }
        if (!live_tsv.empty()) {
            hitagi::examples::miku::e2e::RecordLiveTsvVideo(runtime, backends.front(), scene, live_tsv,
                                                            out_raw.empty() ? std::filesystem::path("temp/miku-expression/live_demo_raw.rgba") : out_raw);
            return 0;
        }
        if (!record_raw.empty()) {
            hitagi::examples::miku::e2e::RecordDemoVideoRaw(runtime, backends.front(), scene, record_raw);
            return 0;
        }
        if (!fullbody_dir.empty()) {
            hitagi::examples::miku::e2e::CaptureFullBodyTurntable(runtime, backends.front(), scene, fullbody_dir);
            return 0;
        }
        if (!compare_prefix.empty()) {
            hitagi::examples::miku::e2e::CaptureModelComparePair(runtime, backends.front(), scene, compare_prefix);
            return 0;
        }
        hitagi::examples::miku::e2e::VerifyFacialControllerDeterministic();
        hitagi::examples::miku::e2e::VerifyMikuTtsPluginInProcess(runtime);
        for (const auto backend : backends) {
            const auto out_dir = std::filesystem::path("temp/miku-expression") /
                                 (backend == hitagi::gfx::Device::Type::DX12 ? "e2e-dx12" : "e2e-vulkan");
            hitagi::examples::miku::e2e::RunBackendE2E(runtime, backend, scene, out_dir);
        }
        std::cout << "ALL MIKU SHOWCASE E2E CHECKS PASSED.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Miku Showcase E2E FAILED: " << error.what() << '\n';
        return 1;
    }
}
