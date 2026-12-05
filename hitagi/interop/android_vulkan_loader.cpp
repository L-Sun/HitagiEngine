module;

#ifdef __ANDROID__
#include <dlfcn.h>
#include <android/log.h>
#include <vulkan/vulkan.h>
#if defined(__aarch64__)
#include <adrenotools/driver.h>
#endif
#endif

module interop.vulkan;

import std;

#ifdef __ANDROID__
namespace hitagi::interop {

auto load_system_vulkan_library() noexcept -> AndroidVulkanLibrary {
    void* handle = ::dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        __android_log_print(ANDROID_LOG_ERROR, "HitagiVulkan", "dlopen(libvulkan.so) failed: %s", ::dlerror());
        return {};
    }
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(::dlsym(handle, "vkGetInstanceProcAddr"));
    if (!gipa) {
        __android_log_print(ANDROID_LOG_ERROR, "HitagiVulkan", "dlsym(vkGetInstanceProcAddr) failed on system libvulkan.so");
        ::dlclose(handle);
        return {};
    }
    return AndroidVulkanLibrary{
        .handle           = handle,
        .get_proc_addr    = gipa,
        .is_custom_driver = false,
    };
}

auto load_custom_adreno_vulkan_library(
    const char* hook_lib_dir,
    const char* custom_driver_dir,
    const char* custom_driver_name) noexcept -> AndroidVulkanLibrary {
#if defined(__aarch64__)
    if (!hook_lib_dir || !*hook_lib_dir || !custom_driver_dir || !*custom_driver_dir || !custom_driver_name || !*custom_driver_name) {
        return {};
    }
    std::string driver_dir(custom_driver_dir);
    if (driver_dir.back() != '/') {
        driver_dir.push_back('/');
    }
    void* handle = ::adrenotools_open_libvulkan(
        RTLD_NOW,
        ADRENOTOOLS_DRIVER_CUSTOM,
        nullptr,
        hook_lib_dir,
        driver_dir.c_str(),
        custom_driver_name,
        nullptr,
        nullptr);
    if (!handle) {
        __android_log_print(
            ANDROID_LOG_WARN,
            "HitagiVulkan",
            "adrenotools_open_libvulkan failed (hook_dir=%s, driver=%s%s): %s",
            hook_lib_dir, driver_dir.c_str(), custom_driver_name, ::dlerror());
        return {};
    }
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(::dlsym(handle, "vkGetInstanceProcAddr"));
    if (!gipa) {
        __android_log_print(ANDROID_LOG_ERROR, "HitagiVulkan", "dlsym(vkGetInstanceProcAddr) failed on adrenotools libvulkan handle");
        ::dlclose(handle);
        return {};
    }
    __android_log_print(ANDROID_LOG_INFO, "HitagiVulkan",
                        "Loaded custom Adreno Vulkan driver via libadrenotools: %s%s",
                        driver_dir.c_str(), custom_driver_name);
    return AndroidVulkanLibrary{
        .handle           = handle,
        .get_proc_addr    = gipa,
        .is_custom_driver = true,
    };
#else
    (void)hook_lib_dir;
    (void)custom_driver_dir;
    (void)custom_driver_name;
    return {};
#endif
}

}  // namespace hitagi::interop
#endif
