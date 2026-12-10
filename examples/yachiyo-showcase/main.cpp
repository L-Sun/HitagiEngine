import std;
import engine;
import yachiyo_showcase;

int main(int argc, char** argv) {
    try {
        hitagi::core::Runtime runtime;
        const auto options = hitagi::examples::yachiyo::ParseShowcaseOptions(argc, argv);
        if (options.help) {
            hitagi::examples::yachiyo::PrintShowcaseUsage();
            return 0;
        }

        hitagi::App app(runtime, "YachiyoShowcase");
        app.AddPlugin(hitagi::DefaultPlugins{
            .runtime  = runtime,
            .platform = {
                .title  = "HitagiEngine - Yachiyo Showcase (Tsukuyomi Official)",
                .width  = options.width,
                .height = options.height,
            },
            .backend    = options.backend,
            .asset_root = "examples/yachiyo-showcase/assets",
        });

        auto& world    = app.GetWorld();
        auto& graphics = world.GetResource<hitagi::gfx::GraphicsContext>();
        app.AddPlugin(hitagi::examples::yachiyo::YachiyoShowcasePlugin{
            .platform  = world.GetResource<hitagi::platform::PlatformHost>(),
            .resources = {
                .device          = *graphics.device,
                .queues          = graphics.queues,
                .bindings        = *graphics.bindings,
                .shader_compiler = graphics.compiler,
            },
            .io      = runtime.IO(),
            .jobs    = runtime.Jobs(),
            .options = options,
        });

        return app.Run(options.frames);
    } catch (const std::exception& error) {
        std::cerr << "Yachiyo Showcase error: " << error.what() << '\n';
        return 1;
    }
}
