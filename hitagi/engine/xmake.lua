includes("math/xmake.lua")

target("engine")
    set_kind("static")
    add_deps("hitagi_interop", {public = true})
    add_files("*.cppm", "**/*.cppm", {public = true})
    add_files("*.cpp", "**/*.cpp")
    remove_files("test/*.cppm")
    remove_files("test/*.cpp")
    remove_files("*/test/*.cpp")
    remove_files("math/ispc/*.cpp")
    on_load(function (target)
        -- Some interface partitions use .cpp; implementations must stay private.
        for _, sourcefile in ipairs(target:sourcefiles()) do
            if path.extension(sourcefile) == ".cpp" then
                local source = io.readfile(sourcefile)
                if source:find("^export%s+module%s") or source:find("\nexport%s+module%s") then
                    target:fileconfig_add(sourcefile, {public = true})
                end
            end
        end
    end)
    set_options("ispc")
    if has_config("ispc") then
        add_deps("ispc_math")
    end

    if is_plat("windows") then
        add_syslinks("Ole32", "winmm", "imm32", "User32", {public = true})
        remove_files("platform/android_platform_host.cpp")
    else
        remove_files("gfx/dx12/*.cppm")
        remove_files("gfx/dx12/*.cpp")
    end

    if not is_plat("macosx") then
        remove_files("gfx/metal/*.cppm", "gfx/metal/*.cpp")
    end

    if is_plat("android") then
        remove_files("platform/win32_platform_host.cpp", "platform/sdl_platform_host.cpp")
        add_syslinks("android", "log", "vulkan", "aaudio", {public = true})
    elseif not is_plat("windows") then
        remove_files("platform/android_platform_host.cpp")
    end

    if is_plat("linux") then
        add_syslinks("pthread", {public = true})
    end

if not is_plat("android") then
target("unit_tests")
    set_default(true)
    set_group("test")
    set_rundir("$(projectdir)")
    add_deps("engine", "hitagi_interop_test")
    add_includedirs("test")
    if is_plat("windows") then
        add_syslinks("Gdi32")
    end
    add_files("test/test_utils.cppm")
    add_files("test/unit_test_main.cpp")
    add_files("*/test/*.cpp")
    add_files("../interop/test/*.cpp")
    remove_files("*/test/*_test_main.cpp")
    remove_files("*/test/*_benchmark.cpp")
    on_run(function (target)
        import("xmake.scripts.run_unit_tests", {rootdir = os.projectdir()}).main(target)
    end)

if has_config("benchmarks") then
    for name, source in pairs({memory_benchmark = "core/test/memory_benchmark.cpp", ecs_benchmark = "ecs/test/ecs_benchmark.cpp"}) do
        target(name)
            set_kind("binary")
            set_default(true)
            set_group("benchmark")
            set_rundir("$(projectdir)")
            add_deps("engine", "hitagi_interop_test", "hitagi_interop_benchmark")
            add_includedirs("test")
            add_files("test/test_utils.cppm", source)
    end
end
end
