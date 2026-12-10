package("voicevox_onnxruntime")
    set_homepage("https://github.com/VOICEVOX/onnxruntime-builder")
    set_description("VOICEVOX-compatible ONNX Runtime DirectML shared library and official C API headers.")
    set_license("MIT")

    if is_plat("windows") and is_arch("x64") then
        add_urls("https://github.com/VOICEVOX/onnxruntime-builder/releases/download/voicevox_onnxruntime-$(version)/voicevox_onnxruntime-win-x64-dml-$(version).tgz")
        add_versions("1.17.3", "14a7a11aaaae9f7b1cb870743dd5ba053648cc02505c06091c6591b6c7520d44")
        add_resources("1.17.3", "ort_headers",
            "https://globalcdn.nuget.org/packages/microsoft.ml.onnxruntime.directml.1.17.3.nupkg",
            "e9fe071c1e80b8da7a911f205774fcc8cf3495bfed86c24d88c21fea766cf047")
        add_deps("directml")
    elseif is_plat("android") and is_arch("arm64-v8a") then
        add_urls("https://github.com/VOICEVOX/onnxruntime-builder/releases/download/voicevox_onnxruntime-$(version)/voicevox_onnxruntime-android-arm64-$(version).tgz")
        add_versions("1.23.2", "43e6fc2a89ea6412d4cc20215042a3b34da22fdf05c1bb76256a686f82378d46")
        add_resources("1.23.2", "ort_headers",
            "https://globalcdn.nuget.org/packages/microsoft.ml.onnxruntime.directml.1.17.3.nupkg",
            "e9fe071c1e80b8da7a911f205774fcc8cf3495bfed86c24d88c21fea766cf047")
    end

    add_configs("shared", {description = "Using shared binaries.", default = true, type = "boolean", readonly = true})

    on_install("windows|x64", "android|arm64-v8a", function (package)
        if package:is_plat("windows") then
            os.cp("lib/*.lib", package:installdir("lib"))
            os.cp("lib/*.dll", package:installdir("bin"))
            package:addenv("PATH", "bin")
        else
            os.cp("lib/*.so", package:installdir("lib"))
        end

        local hdr_dir = package:resourcedir("ort_headers")
        if hdr_dir and os.isdir(path.join(hdr_dir, "build", "native", "include")) then
            os.cp(path.join(hdr_dir, "build", "native", "include", "*.h"), package:installdir("include"))
        else
            import("utils.archive")
            local nupkg = package:resourcefile("ort_headers")
            local zip_file = path.filename(nupkg) .. ".zip"
            os.cp(nupkg, zip_file)
            archive.extract(zip_file, "ort_hdr_tmp")
            os.cp("ort_hdr_tmp/build/native/include/*.h", package:installdir("include"))
            os.rm(zip_file)
            os.rm("ort_hdr_tmp")
        end
    end)

    on_test(function (package)
        assert(package:has_cfuncs("OrtGetApiBase", {includes = "onnxruntime_c_api.h"}))
    end)
