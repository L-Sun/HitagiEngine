import std;
import engine;
import miku_showcase;

int main(int argc, char** argv) {
    try {
        hitagi::gfx::Device::Type backend      = hitagi::gfx::Device::Type::DX12;
        std::filesystem::path     scene        = "temp/miku-expression/miku_expression.usda";
        bool                      server_mode  = false;
        std::string               server_bind  = "0.0.0.0";
        std::uint16_t             server_port  = 18392;
        std::string               server_token;
        std::string               remote_host;
        std::uint16_t             remote_port  = 18392;
        if (const char* env_tok = std::getenv("MIKU_SERVER_TOKEN"); env_tok && *env_tok) {
            server_token = env_tok;
        }
        bool                      enable_tts   = true;
        bool                      enable_llm   = true;
        std::string               tts_device   = "auto";
        int                       web_port     = 18391;

        for (int i = 1; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            if (arg == "--server")
                server_mode = true;
            else if (arg.starts_with("--bind="))
                server_bind = std::string(arg.substr(7));
            else if (arg.starts_with("--port="))
                server_port = static_cast<std::uint16_t>(std::stoi(std::string(arg.substr(7))));
            else if (arg.starts_with("--token="))
                server_token = std::string(arg.substr(8));
            else if (arg.starts_with("--server-url=") || arg.starts_with("--server-host=")) {
                auto       val    = arg.substr(arg.find('=') + 1);
                const bool is_tls = val.starts_with("https://");
                if (is_tls) {
                    remote_host = std::string(val);
                    remote_port = 443;
                } else {
                    if (val.starts_with("http://")) val.remove_prefix(7);
                    if (const auto slash = val.find('/'); slash != std::string_view::npos) val = val.substr(0, slash);
                    if (const auto colon = val.rfind(':'); colon != std::string_view::npos) {
                        remote_host = std::string(val.substr(0, colon));
                        remote_port = static_cast<std::uint16_t>(std::stoi(std::string(val.substr(colon + 1))));
                    } else {
                        remote_host = std::string(val);
                    }
                }
            } else if (arg == "--backend=vulkan" || arg == "--backend=Vulkan")
                backend = hitagi::gfx::Device::Type::Vulkan;
            else if (arg == "--backend=dx12" || arg == "--backend=DX12")
                backend = hitagi::gfx::Device::Type::DX12;
            else if (arg.starts_with("--scene="))
                scene = std::filesystem::path(arg.substr(8));
            else if (arg == "--no-tts")
                enable_tts = false;
            else if (arg == "--offline" || arg == "--no-llm")
                enable_llm = false;
            else if (arg == "--llm")
                enable_llm = true;
            else if (arg.starts_with("--device="))
                tts_device = std::string(arg.substr(9));
            else if (arg.starts_with("--web-port="))
                web_port = std::stoi(std::string(arg.substr(11)));
        }

        hitagi::core::Runtime runtime;
        if (server_mode) {
            hitagi::App host(runtime, "MikuCsServer");
            host.AddPlugin(hitagi::AudioPlugin{.config = {.headless = true}});
            host.AddPlugin(hitagi::examples::miku::MikuTtsPlugin{
                .config = {
                    .device     = hitagi::examples::miku::ParseGuideDevice(tts_device),
                    .play_audio = false,
                },
            });
            auto& tts = host.GetWorld().GetResource<hitagi::examples::miku::MikuTtsService>();
            std::cout << "[MikuCsServer] Loading VOICEVOX DirectML + Miku V4X Neural VC...\n";
            if (!tts.WaitReady(std::chrono::seconds(60))) {
                std::cerr << "[MikuCsServer] MikuTtsService failed to initialize: " << tts.StatusText() << '\n';
                return 1;
            }
            hitagi::examples::miku::MikuCsServer server(tts, {
                .bind_host    = server_bind,
                .port         = server_port,
                .enable_llm   = enable_llm,
                .llm_web_port = web_port,
                .auth_token   = server_token,
            });
            server.RunBlocking();
            return 0;
        }

        hitagi::App app(runtime, "MikuShowcase");
        app.AddPlugin(hitagi::DefaultPlugins{
            .runtime  = runtime,
            .platform = {.surface = backend == hitagi::gfx::Device::Type::Metal ? hitagi::platform::Surface::Metal : hitagi::platform::Surface::Vulkan,
                         .title   = remote_host.empty()
                                        ? "HitagiEngine - Miku Neural Studio"
                                        : "HitagiEngine - Miku C/S Client",
                         .width   = 1360,
                         .height  = 840},
            .backend  = backend,
        });
        app.AddPlugin(hitagi::AudioPlugin{});
        if (enable_tts && remote_host.empty()) {
            app.AddPlugin(hitagi::examples::miku::MikuTtsPlugin{
                .config = {
                    .device     = hitagi::examples::miku::ParseGuideDevice(tts_device),
                    .play_audio = true,
                },
            });
        }
        auto& world    = app.GetWorld();
        auto& graphics = world.GetResource<hitagi::gfx::GraphicsContext>();
        app.AddPlugin(hitagi::examples::miku::MikuShowcasePlugin{
            .platform    = world.GetResource<hitagi::platform::PlatformHost>(),
            .resources   = {.device = *graphics.device, .queues = graphics.queues, .bindings = *graphics.bindings, .shader_compiler = graphics.compiler},
            .files       = runtime.IO(),
            .jobs        = runtime.Jobs(),
            .scene_path  = scene,
            .enable_llm  = enable_llm && remote_host.empty(),
            .web_port     = web_port,
            .server_host  = remote_host,
            .server_port  = remote_port,
            .server_token = server_token,
        });
        return app.Run();
    } catch (const std::exception& error) {
        std::cerr << "Miku Showcase: " << error.what() << '\n';
        return 1;
    }
}
