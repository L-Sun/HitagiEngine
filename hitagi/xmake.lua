includes("interop/xmake.lua")
includes("engine/xmake.lua")
if not is_plat("android") then
    includes("editor/xmake.lua")
end
