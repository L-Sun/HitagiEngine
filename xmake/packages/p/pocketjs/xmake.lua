package("pocketjs")
    set_homepage("https://github.com/pocket-nexus/pocketjs")
    set_description("PocketJS native UI runtime, TSX compiler and application build rule")
    set_license("MIT")
    add_urls("https://github.com/pocket-nexus/pocketjs/archive/96e5f4084c2da45d72997c443fd478bcffb92dc7.tar.gz")
    add_versions("0.15.0", "bbedc1bf6191ddb424a465b6806c117d56c6c55672d70270e2dad0597a0a3167")
    add_configs("shared", {description = "Build shared libraries", default = false, type = "boolean", readonly = true})
    add_links("pocket_apple")
    if is_plat("windows") then
        add_syslinks("advapi32", "bcrypt", "ntdll", "userenv", "ws2_32")
    elseif is_plat("macosx") then
        add_frameworks("CoreFoundation", "Security", "SystemConfiguration")
        add_syslinks("resolv")
    end

    on_install("windows|x64", "macosx|arm64", function (package)
        import("lib.detect.find_tool")
        local cargo = assert(find_tool("cargo"), "PocketJS requires Cargo/Rust on PATH")
        local bun = assert(find_tool("bun"), "PocketJS UI compilation requires Bun on PATH")
        os.cp(path.join(package:scriptdir(), "pocket_desktop.rs"), "engine/ios/src/pocket_desktop.rs")
        os.cp(path.join(package:scriptdir(), "pocket_gpu.rs"), "engine/ios/src/pocket_gpu.rs")
        io.replace("engine/ios/src/lib.rs", "pub mod core_host;", "pub mod core_host;\nmod pocket_desktop;\nmod pocket_gpu;", {plain = true})
        local rust_target = package:is_plat("windows") and "x86_64-pc-windows-msvc"
            or "aarch64-apple-darwin"
        local profile = package:is_debug() and "dev" or "release"
        os.vrunv(cargo.program, {"build", "--manifest-path", "engine/Cargo.toml",
            "-p", "pocket-apple", "--profile", profile, "--locked", "-j", "1",
            "--target", rust_target}, {envs = package:is_plat("macosx") and {
                MACOSX_DEPLOYMENT_TARGET = "26.6.2"
            } or {}})
        local output = package:is_debug() and "debug" or "release"
        local library = package:is_plat("windows") and "pocket_apple.lib" or "libpocket_apple.a"
        os.cp(path.join("engine/target", rust_target, output, library), package:installdir("lib"))
        os.cp("engine/ios/include/*.h", package:installdir("include"))
        os.cp("contracts/generated/*.h", package:installdir("include"))
        os.cp(path.join(package:scriptdir(), "pocket.h"), package:installdir("include"))

        -- Install the compiler alongside the runtime, but keep application builds
        -- and their mutable caches in the consuming project's @pocketjs/ui rule.
        -- Upstream writes generated styles beside each bundle and accepts
        -- POCKET_NEXUS_CACHE_DIR for its transform cache; no compiler patch is needed.
        local sdk = package:installdir("share/pocketjs")
        os.mkdir(sdk)
        for _, entry in ipairs({"framework", "contracts", "tools", "microts/compiler", "assets/fonts",
                                "assets/images", "package.json", "bun.lock", "tsconfig.json", "LICENSE"}) do
            os.cp(entry, path.join(sdk, entry))
        end
        os.vrunv(bun.program, {"install", "--frozen-lockfile"}, {curdir = sdk})
    end)

    on_test(function (package)
        assert(package:check_cxxsnippets({test = [[
            void test() {
                static_assert(pocket::FixedWordCount(pocket::DrawOp::Rect) == 4);
                auto runtime = pocket_create_gpu(1, 960, 540);
                pocket_resize(runtime, 1200, 800);
                PocketDrawList draw{};
                pocket_draw(runtime, &draw);
                pocket_apple_destroy(runtime);
            }
        ]]}, {includes = "pocket.h", configs = {languages = "c++17"}}))
        assert(os.isfile(package:installdir("share/pocketjs/tools/build.ts")))
        assert(os.isfile(package:installdir("share/pocketjs/node_modules/solid-js/package.json")))
    end)
