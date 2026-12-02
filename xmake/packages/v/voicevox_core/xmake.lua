package("voicevox_core")
    set_homepage("https://github.com/VOICEVOX/voicevox_core")
    set_description("VOICEVOX Core C API library for Japanese speech synthesis.")
    set_license("MIT")

    if is_plat("windows") and is_arch("x64") then
        add_urls("https://github.com/VOICEVOX/voicevox_core/releases/download/$(version)/voicevox_core-windows-x64-$(version).zip")
        add_versions("0.17.1", "7e6a4f6d39c0a083e694a9191289df3b09725abfa676027228a72c01a2ae565b")
    end

    add_configs("shared", {description = "Using shared binaries.", default = true, type = "boolean", readonly = true})

    add_deps("voicevox_onnxruntime")

    on_install("windows|x64", function (package)
        os.cp("include/*", package:installdir("include"))
        os.cp("lib/*.lib", package:installdir("lib"))
        os.cp("lib/*.dll", package:installdir("bin"))
        package:addenv("PATH", "bin")
    end)

    on_test(function (package)
        assert(package:has_cfuncs("voicevox_get_version", {includes = "voicevox_core.h"}))
    end)
