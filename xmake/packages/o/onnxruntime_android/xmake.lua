package("onnxruntime_android")
    set_homepage("https://onnxruntime.ai")
    set_description("Official ONNX Runtime Android arm64-v8a shared library (16KB-aligned, ARMv9 FP16 MLAS + KleidiAI + NNAPI).")
    set_license("MIT")

    if is_plat("android") and is_arch("arm64-v8a") then
        add_urls("https://repo1.maven.org/maven2/com/microsoft/onnxruntime/onnxruntime-android/$(version)/onnxruntime-android-$(version).aar")
        add_versions("1.29.0", "e97540ca78fe36f6fe2013f82843414fb843b6c7681fb04644cba5e1406662dd")
    end

    add_configs("shared", {description = "Using shared binaries.", default = true, type = "boolean", readonly = true})

    on_install("android|arm64-v8a", function (package)
        if os.isfile("jni/arm64-v8a/libonnxruntime.so") then
            os.cp("jni/arm64-v8a/libonnxruntime.so", package:installdir("lib"))
        else
            import("utils.archive")
            local aar = package:originfile()
            local zip_file = path.filename(aar) .. ".zip"
            os.cp(aar, zip_file)
            archive.extract(zip_file, "ort_aar_tmp")
            os.cp("ort_aar_tmp/jni/arm64-v8a/libonnxruntime.so", package:installdir("lib"))
            os.rm(zip_file)
            os.rm("ort_aar_tmp")
        end
    end)

    on_test(function (package)
        assert(os.isfile(path.join(package:installdir("lib"), "libonnxruntime.so")))
    end)
