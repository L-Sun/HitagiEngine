module;
#include <vulkan/vulkan.h>

export module interop.vulkan;

export import vulkan;

export {
    using ::PFN_vkGetInstanceProcAddr;
    using ::VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT;
    using ::VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    using ::VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    using ::VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    using ::VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    using ::VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    using ::VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    using ::VK_SUCCESS;
    using ::VkAllocationCallbacks;
    using ::VkBool32;
    using ::VkBuffer;
    using ::VkBufferCreateInfo;
}
export namespace hitagi::interop {
inline constexpr auto whole_size  = VK_WHOLE_SIZE;
inline constexpr auto null_handle = VK_NULL_HANDLE;

#ifdef __ANDROID__
struct AndroidVulkanLibrary {
    void*                     handle           = nullptr;
    PFN_vkGetInstanceProcAddr get_proc_addr    = nullptr;
    bool                      is_custom_driver = false;
};

auto load_system_vulkan_library() noexcept -> AndroidVulkanLibrary;
auto load_custom_adreno_vulkan_library(
    const char* hook_lib_dir,
    const char* custom_driver_dir,
    const char* custom_driver_name = "libvulkan_turnip.so") noexcept -> AndroidVulkanLibrary;
#endif
}  // namespace hitagi::interop
