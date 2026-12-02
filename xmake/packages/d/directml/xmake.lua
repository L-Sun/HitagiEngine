package("directml")
    set_homepage("https://github.com/microsoft/DirectML")
    set_description("DirectML: low-level hardware-accelerated machine learning API on Direct3D 12.")
    set_license("MIT")

    add_urls("https://globalcdn.nuget.org/packages/microsoft.ai.directml.$(version).nupkg")
    add_versions("1.15.4", "4e7cb7ddce8cf837a7a75dc029209b520ca0101470fcdf275c1f49736a3615b9")

    add_configs("shared", {description = "Using shared binaries.", default = true, type = "boolean", readonly = true})

    on_install("windows|x64", function (package)
        import("utils.archive")
        local zip_file = path.filename(package:originfile()) .. ".zip"
        os.cp(package:originfile(), zip_file)
        archive.extract(zip_file, "./")
        os.rm(zip_file)

        os.cp("include/*", package:installdir("include"))
        os.cp("bin/x64-win/DirectML.dll", package:installdir("bin"))
        os.cp("bin/x64-win/DirectML.lib", package:installdir("lib"))
        package:addenv("PATH", "bin")
    end)

    on_test(function (package)
        assert(os.isfile(path.join(package:installdir("bin"), "DirectML.dll")))
    end)
