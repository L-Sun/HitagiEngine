add_requires("vulkan-memory-allocator")
if is_plat("windows", "linux") then
    add_requires("directx-shader-compiler")
end

if is_plat("android") then
    -- Android builds link third-party runtime libraries statically into the single NativeActivity .so.
    if is_arch("arm64-v8a") then
        add_requires("adrenotools")
    end
    add_requires("freetype", {configs = {shared = false}})
    add_requires("taskflow v4.1.0", {configs = {modules = true}})
    add_requires("libpng", "libjpeg-turbo", {configs = {shared = false}})
    add_requires("joltphysics", {configs = {shared = false, rtti = true}})
    add_requires("fmt", {configs = {header_only = false, shared = false}})
    add_requires("magic_enum", {configs = {modules = true}})
    add_requires("tracy v0.14.1", {configs = {shared = false, tracy_enable = has_config("profile")}})
    add_requires("spdlog", {configs = {header_only = false, shared = false, fmt_external = true}})
    add_requireconfs("spdlog.fmt", {version = "latest", override = true, configs = {header_only = false, shared = false}})
else
    -- Use the compiler shipped with the Vulkan SDK, including its matching headers
    -- and runtime DLL. DXC remains a downstream dependency for DXIL generation.
    if is_plat("macosx") then
        -- Mirror the existing Windows SDK discovery; Metal additionally needs the
        -- SDK's SPIRV-Cross libraries for its SPIR-V to MSL lowering.
        add_requires("vulkansdk", {configs = {utils = {"slang", "spirv-cross-msl", "spirv-cross-glsl", "spirv-cross-core"}}})
        add_requires("metal-cpp 26")
    else
        add_requires("vulkansdk", {configs = {utils = {"slang"}}})
    end
    add_requires("freetype", {configs = {shared = false}})
    add_requires("taskflow v4.1.0", {configs = {modules = true}})

    -- Only compiled libraries that we intentionally link dynamically need this setting.
    add_requires(
        "libpng",
        "libjpeg-turbo",
        "libsdl3",
        {configs = {shared = true}}
    )
    add_requires("joltphysics", {configs = {shared = true, rtti = is_plat("macosx")}})
    add_requires("gtest", {configs = {shared = true, gmock = false}})

    -- Compiled libraries avoid MSVC module errors in spdlog's header-only implementation.
    -- Keep the direct and transitive fmt dependencies on the same static configuration.
    add_requires("fmt", {configs = {header_only = false, shared = false}})
    add_requires("magic_enum", {configs = {modules = true}})
    add_requires("tracy v0.14.1", {configs = {shared = true, tracy_enable = has_config("profile")}})
    add_requires("spdlog", {configs = {header_only = false, shared = false, fmt_external = true}})
    add_requireconfs("spdlog.fmt", {version = "latest", override = true, configs = {header_only = false, shared = false}})
    if is_plat("windows") then
        add_requires("d3d12-memory-allocator", {configs = {shared = true}})
        add_requires("directx12-agility-sdk")
    end
    if has_config("benchmarks") then
        add_requires("benchmark", {configs = {shared = true}})
    end

    add_requires("usd")
end

target("hitagi_interop")
    set_kind("static")
    if is_plat("android") then
        add_files("fmt.cppm", "spdlog.cppm", "vulkan.cppm", "magic_enum.cppm", "vma.cppm", "tracy.cppm", "tracy_vulkan.cppm", {public = true})
        add_files("vma.cpp", "android.cpp", "android_vulkan_loader.cpp")
        add_files("taskflow.cppm", "android.cppm", "jolt.cppm", "png.cppm", "jpeg.cppm", "freetype.cppm", {public = true})
        add_packages("taskflow", "joltphysics", "libpng", "libjpeg-turbo", "freetype", {public = true})
        if is_arch("arm64-v8a") then
            add_packages("adrenotools", {public = true})
        end
        add_includedirs("..", {public = true})
        add_packages("magic_enum", "fmt", "spdlog", "vulkan-memory-allocator", {public = true})
        if has_config("profile") then
            add_packages("tracy", {public = true})
        else
            add_packages("tracy", {public = true, links = {}})
        end
        add_defines("VULKAN_HPP_NO_CONSTRUCTORS", "VULKAN_HPP_COMPILE_WARNING", "VULKAN_HPP_CXX_MODULE_EXPERIMENTAL_WARNING", "VULKAN_HPP_ENABLE_DYNAMIC_LOADER_TOOL=0", "VK_USE_PLATFORM_ANDROID_KHR", {public = true})
        on_load(function (target)
            local vk_inc = get_config("android_vulkan_headers") or "F:/SDKs/Android/vulkan-headers/include"
            local vk_mod = path.join(vk_inc, "vulkan", "vulkan.cppm")
            if not os.isfile(vk_mod) then
                raise("Android Vulkan-Headers vulkan/vulkan.cppm not found at: " .. vk_mod)
            end
            target:add("sysincludedirs", vk_inc, {public = true})
            target:add("files", vk_mod, {public = true})

            local libcxx_mod_dir = get_config("android_libcxx_modules") or "F:/SDKs/Android/libcxx-modules"
            local std_cppm       = path.join(libcxx_mod_dir, "std.cppm")
            local std_compat     = path.join(libcxx_mod_dir, "std.compat.cppm")
            if not os.isfile(std_cppm) then
                raise("Android libc++ std.cppm not found at: " .. std_cppm)
            end
            target:add("includedirs", libcxx_mod_dir)
            target:add("files", std_cppm, {public = true})
            if os.isfile(std_compat) then
                target:add("files", std_compat, {public = true})
            end

            local ndk = get_config("ndk") or os.getenv("ANDROID_NDK_HOME") or "F:/SDKs/Android/android-ndk-r30"
            local glue_dir = path.join(ndk, "sources", "android", "native_app_glue")
            local glue_c   = path.join(glue_dir, "android_native_app_glue.c")
            if not os.isfile(glue_c) then
                raise("NDK android_native_app_glue.c not found at: " .. glue_c)
            end
            target:add("includedirs", glue_dir, {public = true})
            target:add("files", glue_c)
        end)
    else
        -- The official module and VMA must see the same SDK headers before transitive headers.
        add_packages("vulkansdk", {public = true})
        add_files("fmt.cppm", "spdlog.cppm", "vulkan.cppm", "magic_enum.cppm", "vma.cppm", "tracy.cppm", "tracy_vulkan.cppm", {public = true})
        add_files("vma.cpp")
        add_files("slang.cppm", {public = true})
        if is_plat("macosx") then
            -- Only metal.cpp owns the Objective-C dispatch definitions.
            add_packages("metal-cpp", {public = true, defines = {}})
            add_frameworks("QuartzCore", {public = true})
            add_files("spirv_cross.cppm", {public = true})
            add_files("metal.cppm", {public = true})
            add_files("metal.cpp")
        end
        if is_plat("windows", "linux") then
            add_packages("directx-shader-compiler", {public = true})
        end
        add_files("taskflow.cppm", "sdl.cppm", "jolt.cppm", "png.cppm", "jpeg.cppm", "freetype.cppm", {public = true})
        add_packages("taskflow", "libsdl3", "joltphysics", "libpng", "libjpeg-turbo", "freetype", {public = true})
        add_includedirs("..", {public = true})
        add_packages("magic_enum", "fmt", "spdlog", "vulkan-memory-allocator", {public = true})
        if has_config("profile") then
            add_packages("tracy", {public = true})
        else
            add_packages("tracy", {public = true, links = {}})
        end

        -- Vulkan backend structs use designated initializers; compile the SDK module as aggregates.
        add_defines("VULKAN_HPP_NO_CONSTRUCTORS", "VULKAN_HPP_COMPILE_WARNING", "VULKAN_HPP_CXX_MODULE_EXPERIMENTAL_WARNING", {public = true})
        on_load(function (target)
            local sdk = target:pkg("vulkansdk")
            if is_plat("macosx") then
                -- SDK dylibs use @rpath install names, independently of link-time library lookup.
                target:add("rpathdirs", sdk:get("linkdirs"), {public = true})
            end
            local includedirs = table.join(table.wrap(sdk:get("sysincludedirs")), table.wrap(sdk:get("includedirs")))
            for _, includedir in ipairs(includedirs) do
                local modulefile = path.join(includedir, "vulkan", "vulkan.cppm")
                if os.isfile(modulefile) then
                    target:add("files", modulefile, {public = true})
                    return
                end
            end
            raise("The Vulkan SDK must provide vulkan/vulkan.cppm (Vulkan-Hpp C++20 module)")
        end)

        if is_plat("windows") then
            add_files("dx12.cppm", "d3d12ma.cppm", "tracy_dx12.cppm", "win32.cppm", {public = true})
            add_packages("d3d12-memory-allocator", "directx12-agility-sdk", {public = true})
            add_defines("UNICODE", "WIN32", "NOMINMAX", "VK_USE_PLATFORM_WIN32_KHR", {public = true})
            on_config(function (target)
                local sdk = target:pkg("directx12-agility-sdk")
                local targetdir = target:targetdir()
                -- Refresh the runtime when the selected Agility SDK package changes.
                local d3d12sdk_path = path.join(sdk:installdir(), "bin")
                os.mkdir(path.join(targetdir, "D3D12"))
                os.cp(d3d12sdk_path .. "/*", path.join(targetdir, "D3D12"))
            end)
        elseif is_plat("linux") then
            add_defines("VK_USE_PLATFORM_WAYLAND_KHR", {public = true})
        end
    end

if not is_plat("android") then
-- Authoring dependencies must not become runtime dependencies of engine.
target("hitagi_interop_editor")
    set_kind("static")
    add_deps("hitagi_interop", {public = true})
    add_files("usd.cppm", {public = true})
    add_packages("usd", {public = true})

target("hitagi_interop_test")
    set_kind("static")
    set_default(true)
    add_files("gtest.cppm", {public = true})
    add_includedirs("..", {public = true})
    add_packages("gtest", {public = true})

if has_config("benchmarks") then
    target("hitagi_interop_benchmark")
        set_kind("static")
        set_default(true)
        add_files("benchmark.cppm", {public = true})
        add_includedirs("..", {public = true})
        add_packages("benchmark", {public = true})
end
end
