package("adrenotools")
    set_homepage("https://github.com/bylaws/libadrenotools")
    set_description("Rootless Android Adreno GPU driver loader (libadrenotools + liblinkernsbypass, 16KB-aligned hooks).")
    set_license("BSD-2-Clause")

    if is_plat("android") and is_arch("arm64-v8a") then
        add_urls("https://github.com/bylaws/libadrenotools.git")
        add_versions("2025.01", "8fae8ce254dfc1344527e05301e43f37dea2df80")
    end

    add_links("adrenotools", "linkernsbypass")
    add_syslinks("android", "dl", "log")

    on_install("android|arm64-v8a", function (package)
        local ns_src = path.join("lib", "linkernsbypass", "android_linker_ns.cpp")
        if not os.isfile(ns_src) then
            os.rm(path.join("lib", "linkernsbypass"))
            os.vrunv("git", {"clone", "https://github.com/bylaws/liblinkernsbypass.git", path.join("lib", "linkernsbypass")})
            os.vrunv("git", {"-C", path.join("lib", "linkernsbypass"), "checkout", "aa3975893d83ef1bc84c321ec60c65fbf1287887"})
        end

        local cc  = package:tool("cc")
        local cxx = package:tool("cxx")
        local ar  = package:tool("ar")
        assert(cc and cxx and ar, "Android NDK clang/clang++/ar tools are required to build adrenotools")

        local target_flag = "--target=aarch64-linux-android" .. tostring(package:config("ndk_sdkver") or get_config("ndk_sdkver") or 29)
        local page_flags  = {"-Wl,-z,max-page-size=16384", "-Wl,-z,common-page-size=16384"}
        local build_dir   = path.join(os.curdir(), "build_xmake")
        os.mkdir(build_dir)

        local ns_inc   = path.join("lib", "linkernsbypass")
        local pub_inc  = "include"

        -- 1. Build liblinkernsbypass.a
        os.vrunv(cxx, {target_flag, "-O2", "-fPIC", "-std=c++20", "-c", path.join(ns_inc, "android_linker_ns.cpp"), "-I" .. ns_inc, "-o", path.join(build_dir, "android_linker_ns.o")})
        os.vrunv(cxx, {target_flag, "-O2", "-fPIC", "-std=c++20", "-c", path.join(ns_inc, "elf_soname_patcher.cpp"), "-I" .. ns_inc, "-o", path.join(build_dir, "elf_soname_patcher.o")})
        os.vrunv(ar, {"rcs", path.join(build_dir, "liblinkernsbypass.a"), path.join(build_dir, "android_linker_ns.o"), path.join(build_dir, "elf_soname_patcher.o")})

        -- 2. Build 16KB-aligned runtime hook libraries (kept out of lib/ so consumers never link them as DT_NEEDED).
        local hook_impl_args = {
            target_flag, "-O2", "-fPIC", "-fvisibility=hidden", "-std=c++20", "-shared",
            path.join("src", "hook", "hook_impl.cpp"),
            path.join(build_dir, "liblinkernsbypass.a"),
            "-I" .. pub_inc, "-I" .. ns_inc,
            "-llog", "-landroid", "-ldl", "-static-libstdc++",
            "-Wl,-soname,libhook_impl.so",
            "-o", path.join(build_dir, "libhook_impl.so"),
        }
        table.join2(hook_impl_args, page_flags)
        os.vrunv(cxx, hook_impl_args)

        local main_hook_args = {
            target_flag, "-O2", "-fPIC", "-fvisibility=hidden", "-shared",
            path.join("src", "hook", "main_hook.c"),
            "-L" .. build_dir, "-lhook_impl",
            "-Wl,-z,global", "-Wl,-soname,libmain_hook.so",
            "-o", path.join(build_dir, "libmain_hook.so"),
        }
        table.join2(main_hook_args, page_flags)
        os.vrunv(cc, main_hook_args)

        -- 3. Build libadrenotools.a
        os.vrunv(cxx, {target_flag, "-O2", "-fPIC", "-std=c++20", "-c", path.join("src", "bcenabler.cpp"), "-I" .. pub_inc, "-I.", "-I" .. ns_inc, "-o", path.join(build_dir, "bcenabler.o")})
        os.vrunv(cxx, {target_flag, "-O2", "-fPIC", "-std=c++20", "-c", path.join("src", "driver.cpp"), "-I" .. pub_inc, "-I.", "-I" .. ns_inc, "-o", path.join(build_dir, "driver.o")})
        os.vrunv(ar, {"rcs", path.join(build_dir, "libadrenotools.a"), path.join(build_dir, "bcenabler.o"), path.join(build_dir, "driver.o")})

        -- 4. Install headers, static libs, and isolated runtime hook .so files.
        os.cp("include/adrenotools/*.h", package:installdir("include", "adrenotools"))
        os.cp(path.join(build_dir, "libadrenotools.a"), package:installdir("lib"))
        os.cp(path.join(build_dir, "liblinkernsbypass.a"), package:installdir("lib"))
        local hooks_dir = package:installdir("share", "hooks")
        os.mkdir(hooks_dir)
        os.cp(path.join(build_dir, "libhook_impl.so"), hooks_dir)
        os.cp(path.join(build_dir, "libmain_hook.so"), hooks_dir)
    end)

    on_test(function (package)
        assert(os.isfile(path.join(package:installdir("include", "adrenotools"), "driver.h")))
        assert(os.isfile(path.join(package:installdir("lib"), "libadrenotools.a")))
        assert(os.isfile(path.join(package:installdir("share", "hooks"), "libhook_impl.so")))
        assert(os.isfile(path.join(package:installdir("share", "hooks"), "libmain_hook.so")))
    end)
