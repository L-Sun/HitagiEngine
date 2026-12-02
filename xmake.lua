set_project("HitagiEngine")
set_languages("c++23")

add_repositories("local-repo xmake")

includes("xmake/rules/*.lua")
add_rules(
    "mode.debug",
    "mode.release",
    "mode.releasedbg",
    "inject_env"
)

if is_mode("debug") then
    add_defines("HITAGI_DEBUG")
end

if is_plat("windows") then
    set_encodings("utf-8")
    if is_mode("debug") then
        set_runtimes("MDd")
    else
        set_runtimes("MD")
    end
elseif is_plat("android") then
    -- NDK r30 ships Clang 21 without libc++.modules.json; we compile matching
    -- LLVM libc++ std.cppm / std.compat.cppm explicitly inside hitagi_interop.
    set_policy("build.c++.modules.std", false)
    add_cxflags("-fPIC", {force = true})
    add_cxxflags("-Wno-reserved-module-identifier", "-Wno-reserved-user-defined-literal", "-D__BIONIC_CTYPE_INLINE=inline", {force = true})
    -- Android 15+ 16 KB page alignment for every native ELF shared library.
    add_shflags("-Wl,-z,max-page-size=16384", "-Wl,-z,common-page-size=16384", {force = true})
end

option("profile")
    set_default(false)
    set_description("Enable tracy profiling.")
option_end()

option("benchmarks")
    set_default(false)
    set_description("Enable benchmark dependencies and targets.")
option_end()

option("android_sdk")
    set_default("F:/SDKs/Android")
    set_description("Android SDK root containing platforms, build-tools, and keystore.")
option_end()

option("android_vulkan_headers")
    set_default("F:/SDKs/Android/vulkan-headers/include")
    set_description("Vulkan-Headers include directory providing vulkan/vulkan.cppm for Android.")
option_end()

option("android_libcxx_modules")
    set_default("F:/SDKs/Android/libcxx-modules")
    set_description("LLVM libc++ module sources directory (std.cppm, std.compat.cppm) matching NDK Clang.")
option_end()

if has_config("profile") then
    add_defines("TRACY_ENABLE")
    if is_plat("windows") then
        add_defines("TRACY_IMPORTS")
    end
end

target("clangd_config")
    set_kind("phony")
    on_config(function (target)
        import("xmake.scripts.generate_clangd", {rootdir = os.projectdir()}).main(target:plat())
    end)
target_end()

includes("hitagi/xmake.lua")
includes("examples/*/xmake.lua")
