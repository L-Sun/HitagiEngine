if is_plat("android") or (is_plat("windows") and is_arch("x64")) then

if is_plat("windows") and is_arch("x64") then
    add_requires("voicevox_core", "voicevox_onnxruntime")
end

-- Plugin-local socket interop for Miku C/S client & server (keeps hitagi/interop business-agnostic).
target("miku_net_interop")
    set_kind("static")
    set_default(false)
    if is_plat("android") then
        add_deps("hitagi_interop", {public = true})
    end
    add_files("net/interop/net_interop.cppm", {public = true})
    if is_plat("windows") then
        add_syslinks("ws2_32", "winhttp", {public = true})
    end

if not is_plat("android") then
target("miku_tts_interop")
    set_kind("static")
    set_default(false)
    add_packages("voicevox_core", "voicevox_onnxruntime", {public = true})
    add_files("tts/interop/miku_tts_interop.cppm", {public = true})
end

target("miku-showcase-lib")
    set_kind("static")
    if is_plat("android") then
        add_files(
            "expression.cpp",
            "cs_protocol.cpp",
            "cs_client.cpp",
            "acoustic_viz.cpp",
            "app.cpp",
            "miku_showcase.cppm",
            {public = true}
        )
        add_files("ui.cpp")
        add_deps("engine", "miku_net_interop")
    else
        add_files("*.cpp", "*.cppm", "tts/*.cpp")
        remove_files("main.cpp")
        add_files(
            "expression.cpp",
            "cs_protocol.cpp",
            "cs_client.cpp",
            "cs_server.cpp",
            "tts/types.cpp",
            "tts/guide_prosody.cpp",
            "tts/neural_vc.cpp",
            "tts/engine.cpp",
            "tts/plugin.cpp",
            "acoustic_viz.cpp",
            "llm_bridge.cpp",
            "app.cpp",
            "miku_showcase.cppm",
            {public = true}
        )
        add_deps("engine", "hitagi_editor", "miku_tts_interop", "miku_net_interop")
    end

if is_plat("android") then
target("miku_showcase_android")
    set_kind("shared")
    add_files("android/android_main.cpp")
    add_deps("miku-showcase-lib")
    add_shflags("-u", "ANativeActivity_onCreate", "-Wl,--no-undefined", {force = true})

target("miku-showcase-apk")
    set_kind("phony")
    add_deps("miku_showcase_android")
    on_build(function (target)
        local sdk        = get_config("android_sdk") or "F:/SDKs/Android"
        local arch       = target:arch() or "arm64-v8a"
        local buildtools = path.join(sdk, "build-tools", "37.0.0")
        local aapt2      = path.join(buildtools, "aapt2.exe")
        local d8_bat     = path.join(buildtools, "d8.bat")
        local zipalign   = path.join(buildtools, "zipalign.exe")
        local apksigner  = path.join(buildtools, "apksigner.bat")
        local androidjar = path.join(sdk, "platforms", "android-37.2", "android.jar")
        local keystore   = path.join(sdk, "hitagi-debug.keystore")
        local javac      = "javac"
        local java_home  = os.getenv("JAVA_HOME")
        if java_home and os.isfile(path.join(java_home, "bin", "javac.exe")) then
            javac = path.join(java_home, "bin", "javac.exe")
        elseif os.isfile("F:/SDKs/Java/SapMachine-27/bin/javac.exe") then
            javac = "F:/SDKs/Java/SapMachine-27/bin/javac.exe"
        end

        local so_target  = target:dep("miku_showcase_android")
        local so_file    = so_target:targetfile()
        local scriptdir  = os.scriptdir()
        local projdir    = os.projectdir()
        local manifest   = path.join(scriptdir, "android", "AndroidManifest.xml")
        local assets_dir = path.join(projdir, "temp", "miku-android-assets")
        if not os.isdir(assets_dir) or not os.isfile(path.join(assets_dir, "asset_manifest.txt")) then
            raise("Android cooked assets not found at " .. assets_dir .. ". Run desktop: xmake r miku-showcase-e2e --cook-android=temp/miku-android-assets")
        end

        local out_dir    = path.join(projdir, "build", "android-apk", arch)
        local stage_dir  = path.join(out_dir, "stage")
        local lib_dir    = path.join(stage_dir, "lib", arch)
        os.rm(stage_dir)
        os.mkdir(lib_dir)
        os.cp(so_file, path.join(lib_dir, "libmiku_showcase_android.so"))

        -- Bundle libc++_shared.so if present in NDK when using c++_shared runtime.
        local runtime = get_config("runtimes") or ""
        if runtime:find("shared") then
            local ndk = get_config("ndk") or "F:/SDKs/Android/android-ndk-r30"
            local triple = (arch == "x86_64") and "x86_64-linux-android" or "aarch64-linux-android"
            local libcpp = path.join(ndk, "toolchains", "llvm", "prebuilt", "windows-x86_64", "sysroot", "usr", "lib", triple, "libc++_shared.so")
            if os.isfile(libcpp) then
                os.cp(libcpp, path.join(lib_dir, "libc++_shared.so"))
            end
        end

        local unsigned_apk = path.join(out_dir, "miku-showcase-" .. arch .. "-unsigned.apk")
        local aligned_apk  = path.join(out_dir, "miku-showcase-" .. arch .. "-aligned.apk")
        local final_apk    = path.join(out_dir, "hitagi-miku-showcase-" .. arch .. ".apk")
        os.rm(unsigned_apk)
        os.rm(aligned_apk)
        os.rm(final_apk)

        -- 1. Link manifest + cooked assets into base APK via aapt2.
        os.vrunv(aapt2, {
            "link",
            "-o", unsigned_apk,
            "-I", androidjar,
            "--manifest", manifest,
            "-A", assets_dir,
            "--min-sdk-version", "29",
            "--target-sdk-version", "37",
            "--auto-add-overlay",
        })

        -- 1b. Compile tiny MikuActivity.java (native Android Chinese IME dialog) into classes.dex via javac + d8.
        local java_src    = path.join(scriptdir, "android", "java", "surf", "cue", "hitagi", "miku", "MikuActivity.java")
        local classes_dir = path.join(stage_dir, "classes")
        local dex_dir     = path.join(stage_dir, "dex")
        if os.isfile(java_src) then
            os.mkdir(classes_dir)
            os.mkdir(dex_dir)
            os.vrunv(javac, {
                "--release", "11",
                "-encoding", "UTF-8",
                "-classpath", androidjar,
                "-d", classes_dir,
                java_src,
            })
            local class_files = os.files(path.join(classes_dir, "**.class"))
            local d8_args = {"--min-api", "29", "--lib", androidjar, "--output", dex_dir}
            for _, cf in ipairs(class_files) do
                table.insert(d8_args, cf)
            end
            os.vrunv(d8_bat, d8_args)
        end

        -- 2. Add classes.dex (deflated) and uncompressed (stored) lib/<arch>/*.so for 16 KB page alignment.
        local py_add_so = [[
import sys, zipfile, pathlib
apk_path, stage_dir = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
dex_file = stage_dir / "dex" / "classes.dex"
with zipfile.ZipFile(apk_path, "a") as zf:
    if dex_file.is_file():
        zf.write(dex_file, "classes.dex", compress_type=zipfile.ZIP_DEFLATED)
    for p in sorted(stage_dir.rglob("*.so")):
        arc = p.relative_to(stage_dir).as_posix()
        zf.write(p, arc, compress_type=zipfile.ZIP_STORED)
]]
        os.vrunv("python", {"-c", py_add_so, unsigned_apk, stage_dir})

        -- 3. 16 KB page-align the APK (zipalign -P 16 -f 4).
        os.vrunv(zipalign, {"-P", "16", "-f", "4", unsigned_apk, aligned_apk})

        -- 4. Sign with debug keystore and verify signature + 16 KB alignment.
        os.vrunv(apksigner, {
            "sign",
            "--ks", keystore,
            "--ks-key-alias", "androiddebugkey",
            "--ks-pass", "pass:android",
            "--key-pass", "pass:android",
            "--out", final_apk,
            aligned_apk,
        })
        os.vrunv(apksigner, {"verify", "--print-certs", final_apk})
        os.vrunv(zipalign, {"-c", "-P", "16", "4", final_apk})
        print("[OK] Packaged signed 16KB-aligned APK: " .. final_apk)
    end)
else
target("miku-showcase")
    set_kind("binary")
    add_files("main.cpp")
    add_deps("miku-showcase-lib")
    set_rundir("$(projectdir)")

target("miku-showcase-e2e")
    set_kind("binary")
    set_group("test")
    add_files("test/e2e.cpp")
    add_deps("miku-showcase-lib")
    set_rundir("$(projectdir)")
end

end
