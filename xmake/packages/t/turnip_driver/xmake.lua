package("turnip_driver")
    set_homepage("https://github.com/StevenMXZ/Adreno-Tools-Drivers")
    set_description("Mesa Turnip v27.0.0-R3 user-space Vulkan 1.3/1.4 driver for Android Adreno GPUs (includes KGSL syncobj merge fix).")
    set_license("MIT")

    if is_plat("android") and is_arch("arm64-v8a") then
        add_urls("https://github.com/StevenMXZ/Adreno-Tools-Drivers/releases/download/v40/Turnip_v27.0.0-R3.zip")
        add_versions("27.0.0-r3", "3a3da776b614550fe8822363bfe7bacca8bc22a5e743d221c196333a54a07add")
    end

    on_install("android|arm64-v8a", function (package)
        local src = "libvulkan_freedreno.so"
        assert(os.isfile(src), "Expected libvulkan_freedreno.so inside Turnip_v27.0.0-R3.zip")
        local dst_dir = package:installdir("share", "turnip")
        os.mkdir(dst_dir)
        -- Named lib*.so so Android PackageManager extracts it into nativeLibraryDir when extractNativeLibs=true.
        os.cp(src, path.join(dst_dir, "libvulkan_turnip.so"))
    end)

    on_test(function (package)
        assert(os.isfile(path.join(package:installdir("share", "turnip"), "libvulkan_turnip.so")))
    end)
