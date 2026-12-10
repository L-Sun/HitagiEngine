if not is_plat("android") then
target("yachiyo-showcase-lib")
    set_kind("static")
    add_files("*.cpp", "*.cppm")
    remove_files("main.cpp")
    add_files("asset_loader.cpp", "physics.cpp", "cloth_sim.cpp", "renderer.cpp", "app.cpp", "yachiyo_showcase.cppm", {public = true})
    add_deps("engine")

target("yachiyo-showcase")
    set_kind("binary")
    add_files("main.cpp")
    add_deps("yachiyo-showcase-lib")
    set_rundir("$(projectdir)")
end
