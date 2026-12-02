import std;
import interop.android;
import engine;
import miku_showcase;

extern "C" void android_main(hitagi::interop::android::android_app* state) {
    namespace ad = hitagi::interop::android;
    ad::log_info("HitagiMiku", "android_main starting HitagiEngine native Vulkan app");

    try {
        hitagi::platform::PlatformHost::SetAndroidApp(state);
        if (state && state->activity && state->activity->vm) {
            hitagi::examples::miku::SetAndroidActivity(state->activity->vm, state->activity->clazz);
        }
        hitagi::core::Runtime runtime;
        hitagi::App           app(runtime, "HitagiMikuAndroid");
        app.AddPlugin(hitagi::DefaultPlugins{
            .runtime  = runtime,
            .platform = {.surface = hitagi::platform::Surface::Vulkan, .title = "Hitagi Miku"},
            .backend  = hitagi::gfx::Device::Type::Vulkan,
        });
        app.AddPlugin(hitagi::AudioPlugin{});

        // Optional assets/miku/server.txt overrides default endpoint, auth token, and Cloudflare host:
        // Line 1: endpoint (e.g. "https://miku.example.com" or "192.168.71.12:18392")
        // Optional lines: "token=<secret>", "cf=<cloudflare-hostname>"
        std::string   server_host = "127.0.0.1";
        std::uint16_t server_port = 18392;
        std::string   server_token;
        std::string   cloudflare_host;
        if (std::ifstream cfg("assets/miku/server.txt"); cfg) {
            std::string line;
            bool        got_endpoint = false;
            while (std::getline(cfg, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' '))
                    line.pop_back();
                if (line.empty() || line.front() == '#') continue;
                if (line.starts_with("token=")) {
                    server_token = line.substr(6);
                } else if (line.starts_with("cf=")) {
                    cloudflare_host = line.substr(3);
                } else if (!got_endpoint) {
                    got_endpoint = true;
                    if (line.starts_with("https://")) {
                        server_host = line;
                        server_port = 443;
                    } else {
                        if (line.starts_with("http://")) line.erase(0, 7);
                        if (const auto colon = line.rfind(':'); colon != std::string::npos) {
                            server_host = line.substr(0, colon);
                            try {
                                server_port = static_cast<std::uint16_t>(std::stoi(line.substr(colon + 1)));
                            } catch (...) {
                            }
                        } else {
                            server_host = line;
                        }
                    }
                }
            }
        }

        auto& world    = app.GetWorld();
        auto& graphics = world.GetResource<hitagi::gfx::GraphicsContext>();
        app.AddPlugin(hitagi::examples::miku::MikuShowcasePlugin{
            .platform        = world.GetResource<hitagi::platform::PlatformHost>(),
            .resources       = {.device = *graphics.device, .queues = graphics.queues, .bindings = *graphics.bindings, .shader_compiler = graphics.compiler},
            .files           = runtime.IO(),
            .jobs            = runtime.Jobs(),
            .scene_path      = "assets/miku/miku_expression.hcscene",
            .deterministic   = false,
            .enable_llm      = false,
            .server_host     = server_host,
            .server_port     = server_port,
            .server_token    = server_token,
            .cloudflare_host = cloudflare_host,
            .supersampling   = false,
        });

        ad::log_info("HitagiMiku", "Entering HitagiEngine App::Run()");
        app.Run();
        ad::log_info("HitagiMiku", "HitagiEngine App::Run() exited cleanly");
    } catch (const std::exception& e) {
        ad::log_error("HitagiMiku", e.what());
    } catch (...) {
        ad::log_error("HitagiMiku", "Unknown fatal exception in android_main");
    }
}
