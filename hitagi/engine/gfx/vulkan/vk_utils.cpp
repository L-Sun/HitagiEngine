export module gfx.vulkan:utils;
#if defined(__ANDROID__)
import interop.android;
#else
import interop.sdl;
#endif
import interop.fmt;
import interop.spdlog;
import interop.vulkan;
import interop.magic_enum;

import std;
import core;
import utils;
import math;
import gfx.base;
import :configs;

export namespace hitagi::gfx {

struct VulkanAllocationRecord {
    std::mutex mutex;
    std::pmr::unordered_map<void*, std::pair<std::size_t, std::size_t>> allocations;
};

auto custom_vk_allocation_fn(void* p_this, std::size_t size, std::size_t alignment, vk::SystemAllocationScope) -> void*;
auto custom_vk_reallocation_fn(void* p_this, void* origin_ptr, std::size_t new_size, std::size_t alignment, vk::SystemAllocationScope) -> void*;
auto custom_vk_free_fn(void* p_this, void* ptr) -> void;
auto custom_debug_message_fn(vk::DebugUtilsMessageSeverityFlagBitsEXT _severity, vk::DebugUtilsMessageTypeFlagsEXT _type, vk::DebugUtilsMessengerCallbackDataEXT const* p_data, void* p_logger) -> VkBool32;

auto create_initial_vulkan_context() -> vk::raii::Context;
auto create_vulkan_instance(const vk::raii::Context& context, const vk::AllocationCallbacks& allocator, spdlog::logger& logger) -> std::unique_ptr<vk::raii::Instance>;
#ifdef HITAGI_DEBUG
auto create_vulkan_debug_messenger(const vk::raii::Instance& instance, const vk::AllocationCallbacks& allocator, spdlog::logger& logger) -> std::unique_ptr<vk::raii::DebugUtilsMessengerEXT>;
#endif
auto enumerate_suitable_physical_devices(const vk::raii::Instance& instance, spdlog::logger& logger) -> std::pair<vk::raii::PhysicalDevices, bool>;
#ifdef __ANDROID__
auto has_custom_adreno_vulkan_driver() -> bool;
auto create_custom_adreno_vulkan_context() -> std::optional<vk::raii::Context>;
#endif

inline auto is_adreno_physical_device(const vk::raii::PhysicalDevice& device) -> bool {
    const auto             props = device.getProperties();
    const std::string_view name(props.deviceName.data());
    return props.vendorID == 0x5143u || name.find("Adreno") != std::string_view::npos;
}

inline auto compute_physical_device_score(const vk::raii::PhysicalDevice& device) noexcept {
    int score = 0;

    const auto device_properties = device.getProperties();

    if (device_properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu) {
        score += 1000;
    }

    score += device_properties.limits.maxImageDimension2D;

    return score;
}

inline auto has_device_extension(const vk::raii::PhysicalDevice& device, std::string_view ext_name) -> bool {
    const auto extensions = device.enumerateDeviceExtensionProperties();
    return std::ranges::any_of(extensions, [ext_name](const auto& extension) {
        return std::string_view(extension.extensionName.data()) == ext_name;
    });
}

inline auto supports_descriptor_heap(const vk::raii::PhysicalDevice& device) -> bool {
    if (!has_device_extension(device, vk::EXTDescriptorHeapExtensionName)) return false;
    return device.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceDescriptorHeapFeaturesEXT>()
        .get<vk::PhysicalDeviceDescriptorHeapFeaturesEXT>().descriptorHeap;
}

inline auto supports_host_image_copy(const vk::raii::PhysicalDevice& device) -> bool {
    if (!has_device_extension(device, vk::EXTHostImageCopyExtensionName)) return false;
    return device.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceHostImageCopyFeaturesEXT>()
        .get<vk::PhysicalDeviceHostImageCopyFeaturesEXT>().hostImageCopy;
}

inline auto supports_untyped_pointers(const vk::raii::PhysicalDevice& device) -> bool {
    return has_device_extension(device, vk::KHRShaderUntypedPointersExtensionName);
}

inline auto get_queue_create_info(const vk::raii::PhysicalDevice& device) -> std::optional<vk::DeviceQueueCreateInfo> {
    const auto queue_family_properties = device.getQueueFamilyProperties();

    constexpr static auto priorities = utils::create_enum_array<float, CommandType>(1.0f);

    for (std::uint32_t family_index = 0; family_index < queue_family_properties.size(); family_index++) {
        if (queue_family_properties[family_index].queueCount >= 1 &&
            (queue_family_properties[family_index].queueFlags & vk::QueueFlagBits::eGraphics) &&
            (queue_family_properties[family_index].queueFlags & vk::QueueFlagBits::eCompute) &&
            (queue_family_properties[family_index].queueFlags & vk::QueueFlagBits::eTransfer)) {
            return vk::DeviceQueueCreateInfo{
                .queueFamilyIndex = family_index,
                .queueCount       = std::min(queue_family_properties[family_index].queueCount, std::uint32_t{3}),
                .pQueuePriorities = priorities.data(),
            };
        };
    }
    return std::nullopt;
}

inline auto is_physical_suitable(const vk::raii::PhysicalDevice& physical_device) -> bool {
#ifdef __APPLE__
    const auto driver_id = physical_device.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceDriverProperties>()
                               .get<vk::PhysicalDeviceDriverProperties>()
                               .driverID;
    if (driver_id != vk::DriverId::eMesaKosmickrisp) return false;
#endif

    const auto supported_extensions = physical_device.enumerateDeviceExtensionProperties();

    std::pmr::set<std::pmr::string> required_extensions = {required_device_extensions.begin(), required_device_extensions.end()};

    for (const auto& extension : supported_extensions) {
        required_extensions.erase(std::pmr::string{extension.extensionName});
    }
    if (!get_queue_create_info(physical_device) || !required_extensions.empty()) return false;
    const auto  features = physical_device.getFeatures2<vk::PhysicalDeviceFeatures2,
                                                        vk::PhysicalDeviceVulkan11Features,
                                                        vk::PhysicalDeviceVulkan12Features, vk::PhysicalDeviceVulkan13Features>();
    const auto& vulkan12 = features.get<vk::PhysicalDeviceVulkan12Features>();
    return features.get<vk::PhysicalDeviceVulkan11Features>().shaderDrawParameters &&
           vulkan12.bufferDeviceAddress &&
           vulkan12.runtimeDescriptorArray &&
           vulkan12.shaderSampledImageArrayNonUniformIndexing &&
           vulkan12.shaderStorageBufferArrayNonUniformIndexing &&
           vulkan12.shaderStorageImageArrayNonUniformIndexing &&
           vulkan12.timelineSemaphore &&
           features.get<vk::PhysicalDeviceVulkan13Features>().synchronization2 &&
           features.get<vk::PhysicalDeviceVulkan13Features>().dynamicRendering &&
           (supports_descriptor_heap(physical_device) ||
            (vulkan12.descriptorBindingPartiallyBound &&
             vulkan12.descriptorBindingUpdateUnusedWhilePending &&
             vulkan12.descriptorBindingSampledImageUpdateAfterBind &&
             vulkan12.descriptorBindingStorageImageUpdateAfterBind &&
             vulkan12.descriptorBindingStorageBufferUpdateAfterBind));
}

#if !defined(__ANDROID__)
inline auto get_sdl3_window_size(SDL_Window* window) -> math::vec2u {
    int width, height;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    return {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
}
#endif

inline constexpr auto get_command_label_color(CommandType type) {
    constexpr std::array graphics_color = {0.48f, 0.76f, 0.47f, 1.0f};
    constexpr std::array compute_color  = {0.38f, 0.69f, 0.94f, 1.0f};
    constexpr std::array copy_color     = {0.88f, 0.39f, 0.35f, 1.0f};

    switch (type) {
        case CommandType::Graphics:
            return graphics_color;
        case CommandType::Compute:
            return compute_color;
        case CommandType::Copy:
            return copy_color;
    };
}

template <typename T>
inline void create_vk_debug_object_info(const T& obj, std::string_view name, const vk::raii::Device& vk_device) {
#ifdef HITAGI_DEBUG
    std::uintptr_t object_handle;
    if constexpr (std::is_convertible_v<decltype(*obj), typename T::CType>) {
        object_handle = reinterpret_cast<std::uintptr_t>(static_cast<typename T::CType>(*obj));
    } else if constexpr (std::is_convertible_v<decltype(obj), typename T::CType>) {
        object_handle = reinterpret_cast<std::uintptr_t>(static_cast<typename T::CType>(obj));
    } else {
        []<bool flag = false>() { static_assert(flag, "Unsupported type"); }();
    }

    vk_device.setDebugUtilsObjectNameEXT({
        .objectType   = obj.objectType,
        .objectHandle = object_handle,
        .pObjectName  = name.data(),
    });
#endif
}

inline constexpr auto to_vk_format(Format format) noexcept -> vk::Format {
    switch (format) {
        case Format::UNKNOWN:
            return vk::Format::eUndefined;
        case Format::R32G32B32A32_FLOAT:
            return vk::Format::eR32G32B32A32Sfloat;
        case Format::R32G32B32A32_UINT:
            return vk::Format::eR32G32B32A32Uint;
        case Format::R32G32B32A32_SINT:
            return vk::Format::eR32G32B32A32Sint;
        case Format::R32G32B32_FLOAT:
            return vk::Format::eR32G32B32Sfloat;
        case Format::R32G32B32_UINT:
            return vk::Format::eR32G32B32Uint;
        case Format::R32G32B32_SINT:
            return vk::Format::eR32G32B32Sint;
        case Format::R16G16B16A16_FLOAT:
            return vk::Format::eR16G16B16A16Sfloat;
        case Format::R16G16B16A16_UNORM:
            return vk::Format::eR16G16B16A16Unorm;
        case Format::R16G16B16A16_UINT:
            return vk::Format::eR16G16B16A16Uint;
        case Format::R16G16B16A16_SNORM:
            return vk::Format::eR16G16B16A16Snorm;
        case Format::R16G16B16A16_SINT:
            return vk::Format::eR16G16B16A16Sint;
        case Format::R32G32_FLOAT:
            return vk::Format::eR32G32Sfloat;
        case Format::R32G32_UINT:
            return vk::Format::eR32G32Uint;
        case Format::R32G32_SINT:
            return vk::Format::eR32G32Sint;
        case Format::D32_FLOAT_S8X24_UINT:
            return vk::Format::eD32SfloatS8Uint;
        case Format::R11G11B10_FLOAT:
            return vk::Format::eB10G11R11UfloatPack32;
        case Format::R8G8B8A8_UNORM:
            return vk::Format::eR8G8B8A8Unorm;
        case Format::R8G8B8A8_UNORM_SRGB:
            return vk::Format::eR8G8B8A8Srgb;
        case Format::R8G8B8A8_UINT:
            return vk::Format::eR8G8B8A8Uint;
        case Format::R8G8B8A8_SNORM:
            return vk::Format::eR8G8B8A8Snorm;
        case Format::R8G8B8A8_SINT:
            return vk::Format::eR8G8B8A8Sint;
        case Format::R16G16_FLOAT:
            return vk::Format::eR16G16Sfloat;
        case Format::R16G16_UNORM:
            return vk::Format::eR16G16Unorm;
        case Format::R16G16_UINT:
            return vk::Format::eR16G16Uint;
        case Format::R16G16_SNORM:
            return vk::Format::eR16G16Snorm;
        case Format::R16G16_SINT:
            return vk::Format::eR16G16Sint;
        case Format::D32_FLOAT:
            return vk::Format::eD32Sfloat;
        case Format::R32_FLOAT:
            return vk::Format::eR32Sfloat;
        case Format::R32_UINT:
            return vk::Format::eR32Uint;
        case Format::R32_SINT:
            return vk::Format::eR32Sint;
        case Format::D24_UNORM_S8_UINT:
            return vk::Format::eD24UnormS8Uint;
        case Format::R8G8_UNORM:
            return vk::Format::eR8G8Unorm;
        case Format::R8G8_UINT:
            return vk::Format::eR8G8Uint;
        case Format::R8G8_SNORM:
            return vk::Format::eR8G8Snorm;
        case Format::R8G8_SINT:
            return vk::Format::eR8G8Sint;
        case Format::R16_FLOAT:
            return vk::Format::eR16Sfloat;
        case Format::D16_UNORM:
            return vk::Format::eD16Unorm;
        case Format::R16_UNORM:
            return vk::Format::eR16Unorm;
        case Format::R16_UINT:
            return vk::Format::eR16Uint;
        case Format::R16_SNORM:
            return vk::Format::eR16Snorm;
        case Format::R16_SINT:
            return vk::Format::eR16Sint;
        case Format::R8_UNORM:
            return vk::Format::eR8Unorm;
        case Format::R8_UINT:
            return vk::Format::eR8Uint;
        case Format::R8_SNORM:
            return vk::Format::eR8Snorm;
        case Format::R8_SINT:
            return vk::Format::eR8Sint;
        case Format::B5G6R5_UNORM:
            return vk::Format::eB5G6R5UnormPack16;
        case Format::B5G5R5A1_UNORM:
            return vk::Format::eB5G5R5A1UnormPack16;
        case Format::B8G8R8A8_UNORM:
            return vk::Format::eB8G8R8A8Unorm;
        case Format::B8G8R8X8_UNORM:
            return vk::Format::eB8G8R8A8Unorm;
        case Format::B8G8R8A8_UNORM_SRGB:
            return vk::Format::eB8G8R8A8Srgb;
        case Format::B8G8R8X8_UNORM_SRGB:
            return vk::Format::eB8G8R8A8Srgb;
        case Format::BC6H_UF16:
            return vk::Format::eBc6HUfloatBlock;
        case Format::BC6H_SF16:
            return vk::Format::eBc6HSfloatBlock;
        case Format::BC7_UNORM:
            return vk::Format::eBc7UnormBlock;
        case Format::BC7_UNORM_SRGB:
            return vk::Format::eBc7SrgbBlock;
        default:
            return vk::Format::eUndefined;
    }
}

inline constexpr auto from_vk_format(vk::Format format) noexcept -> Format {
    switch (format) {
        case vk::Format::eR32G32B32A32Sfloat:
            return Format::R32G32B32A32_FLOAT;
        case vk::Format::eR32G32B32A32Uint:
            return Format::R32G32B32A32_UINT;
        case vk::Format::eR32G32B32A32Sint:
            return Format::R32G32B32A32_SINT;
        case vk::Format::eR32G32B32Sfloat:
            return Format::R32G32B32_FLOAT;
        case vk::Format::eR32G32B32Uint:
            return Format::R32G32B32_UINT;
        case vk::Format::eR32G32B32Sint:
            return Format::R32G32B32_SINT;
        case vk::Format::eR16G16B16A16Sfloat:
            return Format::R16G16B16A16_FLOAT;
        case vk::Format::eR16G16B16A16Unorm:
            return Format::R16G16B16A16_UNORM;
        case vk::Format::eR16G16B16A16Uint:
            return Format::R16G16B16A16_UINT;
        case vk::Format::eR16G16B16A16Snorm:
            return Format::R16G16B16A16_SNORM;
        case vk::Format::eR16G16B16A16Sint:
            return Format::R16G16B16A16_SINT;
        case vk::Format::eR32G32Sfloat:
            return Format::R32G32_FLOAT;
        case vk::Format::eR32G32Uint:
            return Format::R32G32_UINT;
        case vk::Format::eR32G32Sint:
            return Format::R32G32_SINT;
        case vk::Format::eD32SfloatS8Uint:
            return Format::D32_FLOAT_S8X24_UINT;
        case vk::Format::eB10G11R11UfloatPack32:
            return Format::R11G11B10_FLOAT;
        case vk::Format::eR8G8B8A8Unorm:
            return Format::R8G8B8A8_UNORM;
        case vk::Format::eR8G8B8A8Srgb:
            return Format::R8G8B8A8_UNORM_SRGB;
        case vk::Format::eR8G8B8A8Uint:
            return Format::R8G8B8A8_UINT;
        case vk::Format::eR8G8B8A8Snorm:
            return Format::R8G8B8A8_SNORM;
        case vk::Format::eR8G8B8A8Sint:
            return Format::R8G8B8A8_SINT;
        case vk::Format::eR16G16Sfloat:
            return Format::R16G16_FLOAT;
        case vk::Format::eR16G16Unorm:
            return Format::R16G16_UNORM;
        case vk::Format::eR16G16Uint:
            return Format::R16G16_UINT;
        case vk::Format::eR16G16Snorm:
            return Format::R16G16_SNORM;
        case vk::Format::eR16G16Sint:
            return Format::R16G16_SINT;
        case vk::Format::eD32Sfloat:
            return Format::D32_FLOAT;
        case vk::Format::eR32Sfloat:
            return Format::R32_FLOAT;
        case vk::Format::eR32Uint:
            return Format::R32_UINT;
        case vk::Format::eR32Sint:
            return Format::R32_SINT;
        case vk::Format::eD24UnormS8Uint:
            return Format::D24_UNORM_S8_UINT;
        case vk::Format::eR8G8Unorm:
            return Format::R8G8_UNORM;
        case vk::Format::eR8G8Uint:
            return Format::R8G8_UINT;
        case vk::Format::eR8G8Snorm:
            return Format::R8G8_SNORM;
        case vk::Format::eR8G8Sint:
            return Format::R8G8_SINT;
        case vk::Format::eR16Sfloat:
            return Format::R16_FLOAT;
        case vk::Format::eD16Unorm:
            return Format::D16_UNORM;
        case vk::Format::eR16Unorm:
            return Format::R16_UNORM;
        case vk::Format::eR16Uint:
            return Format::R16_UINT;
        case vk::Format::eR16Snorm:
            return Format::R16_SNORM;
        case vk::Format::eR16Sint:
            return Format::R16_SINT;
        case vk::Format::eR8Unorm:
            return Format::R8_UNORM;
        case vk::Format::eR8Uint:
            return Format::R8_UINT;
        case vk::Format::eR8Snorm:
            return Format::R8_SNORM;
        case vk::Format::eR8Sint:
            return Format::R8_SINT;
        case vk::Format::eB5G6R5UnormPack16:
            return Format::B5G6R5_UNORM;
        case vk::Format::eB5G5R5A1UnormPack16:
            return Format::B5G5R5A1_UNORM;
        case vk::Format::eB8G8R8A8Unorm:
            return Format::B8G8R8A8_UNORM;
        case vk::Format::eB8G8R8A8Srgb:
            return Format::B8G8R8A8_UNORM_SRGB;
        case vk::Format::eBc6HUfloatBlock:
            return Format::BC6H_UF16;
        case vk::Format::eBc6HSfloatBlock:
            return Format::BC6H_SF16;
        case vk::Format::eBc7UnormBlock:
            return Format::BC7_UNORM;
        case vk::Format::eBc7SrgbBlock:
            return Format::BC7_UNORM_SRGB;
        default:
            return Format::UNKNOWN;
    }
}

inline constexpr auto to_vk_address_mode(AddressMode mode) noexcept -> vk::SamplerAddressMode {
    switch (mode) {
        case AddressMode::Clamp:
            return vk::SamplerAddressMode::eClampToEdge;
        case AddressMode::Repeat:
            return vk::SamplerAddressMode::eRepeat;
        case AddressMode::MirrorRepeat:
            return vk::SamplerAddressMode::eMirroredRepeat;
        default:
            return vk::SamplerAddressMode::eClampToEdge;
    }
}

inline constexpr auto to_vk_filter_mode(FilterMode mode) noexcept -> vk::Filter {
    switch (mode) {
        case FilterMode::Point:
            return vk::Filter::eNearest;
        case FilterMode::Linear:
            return vk::Filter::eLinear;
        default:
            return vk::Filter::eNearest;
    }
}

inline constexpr auto to_vk_mipmap_filter_mode(FilterMode mode) noexcept -> vk::SamplerMipmapMode {
    switch (mode) {
        case FilterMode::Point:
            return vk::SamplerMipmapMode::eNearest;
        case FilterMode::Linear:
            return vk::SamplerMipmapMode::eLinear;
        default:
            return vk::SamplerMipmapMode::eNearest;
    }
}

inline constexpr auto to_vk_rect(Rect rect) noexcept -> vk::Rect2D {
    return {
        .offset = {.x = static_cast<std::int32_t>(rect.x), .y = static_cast<std::int32_t>(rect.y)},
        .extent = {.width = rect.width, .height = rect.height},
    };
}

inline constexpr auto to_vk_extent3D(math::vec3u value) noexcept -> vk::Extent3D {
    return {.width = value.x, .height = value.y, .depth = value.z};
};

inline constexpr auto to_vk_offset3D(math::vec3i value) noexcept -> vk::Offset3D {
    return {.x = value.x, .y = value.y, .z = value.z};
};

inline constexpr auto to_vk_buffer_usage(GPUBufferUsageFlags usages) noexcept -> vk::BufferUsageFlags {
    vk::BufferUsageFlags vk_usages;

    if (utils::has_flag(usages, GPUBufferUsageFlags::CopySrc)) {
        vk_usages |= vk::BufferUsageFlagBits::eTransferSrc;
    }
    if (utils::has_flag(usages, GPUBufferUsageFlags::CopyDst)) {
        vk_usages |= vk::BufferUsageFlagBits::eTransferDst;
    }
    if (utils::has_flag(usages, GPUBufferUsageFlags::Vertex)) {
        vk_usages |= vk::BufferUsageFlagBits::eVertexBuffer;
    }
    if (utils::has_flag(usages, GPUBufferUsageFlags::Index)) {
        vk_usages |= vk::BufferUsageFlagBits::eIndexBuffer;
    }
    if (utils::has_flag(usages, GPUBufferUsageFlags::StorageRead) ||
        utils::has_flag(usages, GPUBufferUsageFlags::StorageWrite)) {
        vk_usages |= vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress;
    }
    return vk_usages;
}

inline constexpr auto to_vk_image_usage(TextureUsageFlags usages, bool host_image_copy = true) noexcept -> vk::ImageUsageFlags {
    vk::ImageUsageFlags vk_usages;
    if (utils::has_flag(usages, TextureUsageFlags::CopySrc)) {
        vk_usages |= vk::ImageUsageFlagBits::eTransferSrc;
    }
    if (utils::has_flag(usages, TextureUsageFlags::CopyDst)) {
        vk_usages |= vk::ImageUsageFlagBits::eTransferDst;
        if (host_image_copy) vk_usages |= vk::ImageUsageFlagBits::eHostTransferEXT;
    }
    if (utils::has_flag(usages, TextureUsageFlags::SRV)) {
        vk_usages |= vk::ImageUsageFlagBits::eSampled;
    }
    if (utils::has_flag(usages, TextureUsageFlags::UAV)) {
        vk_usages |= vk::ImageUsageFlagBits::eStorage;
    }
    if (utils::has_flag(usages, TextureUsageFlags::RenderTarget)) {
        vk_usages |= vk::ImageUsageFlagBits::eColorAttachment;
    }
    if (utils::has_flag(usages, TextureUsageFlags::DepthStencil)) {
        vk_usages |= vk::ImageUsageFlagBits::eDepthStencilAttachment;
    }
    return vk_usages;
}

inline constexpr auto to_vk_compare_op(CompareOp op) noexcept -> vk::CompareOp {
    switch (op) {
        case CompareOp::Never:
            return vk::CompareOp::eNever;
        case CompareOp::Less:
            return vk::CompareOp::eLess;
        case CompareOp::Equal:
            return vk::CompareOp::eEqual;
        case CompareOp::LessEqual:
            return vk::CompareOp::eLessOrEqual;
        case CompareOp::Greater:
            return vk::CompareOp::eGreater;
        case CompareOp::NotEqual:
            return vk::CompareOp::eNotEqual;
        case CompareOp::GreaterEqual:
            return vk::CompareOp::eGreaterOrEqual;
        case CompareOp::Always:
            return vk::CompareOp::eAlways;
        default:
            return vk::CompareOp::eNever;
    }
}

inline constexpr auto to_vk_sampler_create_info(const SamplerDesc& desc) noexcept -> vk::SamplerCreateInfo {
    return {
        .magFilter     = to_vk_filter_mode(desc.mag_filter),
        .minFilter     = to_vk_filter_mode(desc.min_filter),
        .mipmapMode    = to_vk_mipmap_filter_mode(desc.mipmap_filter),
        .addressModeU  = to_vk_address_mode(desc.address_u),
        .addressModeV  = to_vk_address_mode(desc.address_v),
        .addressModeW  = to_vk_address_mode(desc.address_w),
        .maxAnisotropy = desc.max_anisotropy,
        .compareOp     = to_vk_compare_op(desc.compare_op),
        .minLod        = desc.min_lod,
        .maxLod        = desc.max_lod,
    };
}

inline constexpr auto to_vk_shader_stage(ShaderType type) noexcept -> vk::ShaderStageFlagBits {
    switch (type) {
        case ShaderType::Vertex:
            return vk::ShaderStageFlagBits::eVertex;
        case ShaderType::Pixel:
            return vk::ShaderStageFlagBits::eFragment;
        case ShaderType::Geometry:
            return vk::ShaderStageFlagBits::eGeometry;
        case ShaderType::Compute:
            return vk::ShaderStageFlagBits::eCompute;
        default:
            utils::unreachable();
    }
}

inline constexpr auto to_vk_primitive_topology(PrimitiveTopology primitive) noexcept -> vk::PrimitiveTopology {
    switch (primitive) {
        case PrimitiveTopology::PointList:
            return vk::PrimitiveTopology::ePointList;
        case PrimitiveTopology::LineList:
            return vk::PrimitiveTopology::eLineList;
        case PrimitiveTopology::LineStrip:
            return vk::PrimitiveTopology::eLineStrip;
        case PrimitiveTopology::TriangleList:
            return vk::PrimitiveTopology::eTriangleList;
        case PrimitiveTopology::TriangleStrip:
            return vk::PrimitiveTopology::eTriangleStrip;
        default:
            return vk::PrimitiveTopology::ePointList;
    }
}

inline constexpr auto to_vk_polygon_mode(FillMode mode) noexcept -> vk::PolygonMode {
    switch (mode) {
        case FillMode::Solid:
            return vk::PolygonMode::eFill;
        case FillMode::Wireframe:
            return vk::PolygonMode::eLine;
        default:
            return vk::PolygonMode::eFill;
    }
}

inline constexpr auto to_vk_cull_mode(CullMode mode) noexcept -> vk::CullModeFlagBits {
    switch (mode) {
        case CullMode::None:
            return vk::CullModeFlagBits::eNone;
        case CullMode::Front:
            return vk::CullModeFlagBits::eFront;
        case CullMode::Back:
            return vk::CullModeFlagBits::eBack;
        default:
            return vk::CullModeFlagBits::eNone;
    }
}

inline constexpr auto to_vk_blend_factor(BlendFactor factor) noexcept -> vk::BlendFactor {
    switch (factor) {
        case BlendFactor::Zero:
            return vk::BlendFactor::eZero;
        case BlendFactor::One:
            return vk::BlendFactor::eOne;
        case BlendFactor::SrcColor:
            return vk::BlendFactor::eSrcColor;
        case BlendFactor::InvSrcColor:
            return vk::BlendFactor::eOneMinusSrcColor;
        case BlendFactor::SrcAlpha:
            return vk::BlendFactor::eSrcAlpha;
        case BlendFactor::InvSrcAlpha:
            return vk::BlendFactor::eOneMinusSrcAlpha;
        case BlendFactor::DstColor:
            return vk::BlendFactor::eDstColor;
        case BlendFactor::InvDstColor:
            return vk::BlendFactor::eOneMinusDstColor;
        case BlendFactor::DstAlpha:
            return vk::BlendFactor::eDstAlpha;
        case BlendFactor::InvDstAlpha:
            return vk::BlendFactor::eOneMinusDstAlpha;
        case BlendFactor::Constant:
            return vk::BlendFactor::eConstantColor;
        case BlendFactor::InvConstant:
            return vk::BlendFactor::eOneMinusConstantColor;
        case BlendFactor::SrcAlphaSat:
            return vk::BlendFactor::eSrcAlphaSaturate;
        default:
            return vk::BlendFactor::eZero;
    }
}

inline constexpr auto to_vk_color_mask(ColorMask mask) noexcept -> vk::ColorComponentFlags {
    switch (mask) {
        case ColorMask::R:
            return vk::ColorComponentFlagBits::eR;
        case ColorMask::G:
            return vk::ColorComponentFlagBits::eG;
        case ColorMask::B:
            return vk::ColorComponentFlagBits::eB;
        case ColorMask::A:
            return vk::ColorComponentFlagBits::eA;
        default:
            return vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    }
}

inline constexpr auto to_vk_blend_op(BlendOp op) noexcept -> vk::BlendOp {
    switch (op) {
        case BlendOp::Add:
            return vk::BlendOp::eAdd;
        case BlendOp::Subtract:
            return vk::BlendOp::eSubtract;
        case BlendOp::ReverseSubtract:
            return vk::BlendOp::eReverseSubtract;
        case BlendOp::Min:
            return vk::BlendOp::eMin;
        case BlendOp::Max:
            return vk::BlendOp::eMax;
        default:
            return vk::BlendOp::eAdd;
    }
}

inline constexpr auto to_vk_logic_op(LogicOp op) noexcept -> vk::LogicOp {
    switch (op) {
        case LogicOp::Clear:
            return vk::LogicOp::eClear;
        case LogicOp::And:
            return vk::LogicOp::eAnd;
        case LogicOp::AndReverse:
            return vk::LogicOp::eAndReverse;
        case LogicOp::Copy:
            return vk::LogicOp::eCopy;
        case LogicOp::AndInverted:
            return vk::LogicOp::eAndInverted;
        case LogicOp::NoOp:
            return vk::LogicOp::eNoOp;
        case LogicOp::Xor:
            return vk::LogicOp::eXor;
        case LogicOp::Or:
            return vk::LogicOp::eOr;
        case LogicOp::Nor:
            return vk::LogicOp::eNor;
        case LogicOp::Equiv:
            return vk::LogicOp::eEquivalent;
        case LogicOp::Invert:
            return vk::LogicOp::eInvert;
        case LogicOp::OrReverse:
            return vk::LogicOp::eOrReverse;
        case LogicOp::CopyInverted:
            return vk::LogicOp::eCopyInverted;
        case LogicOp::OrInverted:
            return vk::LogicOp::eOrInverted;
        case LogicOp::Nand:
            return vk::LogicOp::eNand;
        case LogicOp::Set:
            return vk::LogicOp::eSet;
        default:
            return vk::LogicOp::eClear;
    }
}

inline constexpr auto to_vk_assembly_state(AssemblyState assembly_state) noexcept {
    return vk::PipelineInputAssemblyStateCreateInfo{
        .topology               = to_vk_primitive_topology(assembly_state.primitive),
        .primitiveRestartEnable = assembly_state.restart_enable,
    };
}

inline constexpr auto to_vk_rasterization_state(RasterizationState rasterization_state) noexcept {
    return vk::PipelineRasterizationStateCreateInfo{
        .depthClampEnable        = rasterization_state.depth_clamp_enable,
        .polygonMode             = to_vk_polygon_mode(rasterization_state.fill_mode),
        .cullMode                = to_vk_cull_mode(rasterization_state.cull_mode),
        .frontFace               = rasterization_state.front_counter_clockwise ? vk::FrontFace::eCounterClockwise : vk::FrontFace::eClockwise,
        .depthBiasEnable         = rasterization_state.depth_bias_enable,
        .depthBiasConstantFactor = rasterization_state.depth_bias,
        .depthBiasClamp          = rasterization_state.depth_bias_clamp,
        .depthBiasSlopeFactor    = rasterization_state.depth_bias_slope_factor,
        .lineWidth               = 1.0f,
    };
}

inline constexpr auto to_vk_stencil_op(StencilOp op) noexcept -> vk::StencilOp {
    switch (op) {
        case StencilOp::Keep:
            return vk::StencilOp::eKeep;
        case StencilOp::Zero:
            return vk::StencilOp::eZero;
        case StencilOp::Replace:
            return vk::StencilOp::eReplace;
        case StencilOp::IncrementClamp:
            return vk::StencilOp::eIncrementAndClamp;
        case StencilOp::DecrementClamp:
            return vk::StencilOp::eDecrementAndClamp;
        case StencilOp::Invert:
            return vk::StencilOp::eInvert;
        case StencilOp::IncrementWrap:
            return vk::StencilOp::eIncrementAndWrap;
        case StencilOp::DecrementWrap:
            return vk::StencilOp::eDecrementAndWrap;
        default:
            return vk::StencilOp::eKeep;
    }
}

inline constexpr auto to_vk_stencil_op_state(StencilOpState stencil_op_state) noexcept {
    return vk::StencilOpState{
        .failOp      = to_vk_stencil_op(stencil_op_state.fail_op),
        .passOp      = to_vk_stencil_op(stencil_op_state.pass_op),
        .depthFailOp = to_vk_stencil_op(stencil_op_state.depth_fail_op),
        .compareOp   = to_vk_compare_op(stencil_op_state.compare_op),
        .compareMask = stencil_op_state.compare_mask,
        .writeMask   = stencil_op_state.write_mask,
        .reference   = stencil_op_state.reference,
    };
}

inline constexpr auto to_vk_depth_stencil_state(DepthStencilState depth_stencil_state) noexcept {
    return vk::PipelineDepthStencilStateCreateInfo{
        .depthTestEnable       = depth_stencil_state.depth_test_enable,
        .depthWriteEnable      = depth_stencil_state.depth_write_enable,
        .depthCompareOp        = to_vk_compare_op(depth_stencil_state.depth_compare_op),
        .depthBoundsTestEnable = depth_stencil_state.depth_bounds_test_enable,
        .stencilTestEnable     = depth_stencil_state.stencil_test_enable,
        .front                 = to_vk_stencil_op_state(depth_stencil_state.front),
        .back                  = to_vk_stencil_op_state(depth_stencil_state.back),
        .minDepthBounds        = depth_stencil_state.depth_bounds.x,
        .maxDepthBounds        = depth_stencil_state.depth_bounds.y,
    };
}

inline constexpr auto to_vk_blend_attachment_state(BlendState blend_state) noexcept {
    return vk::PipelineColorBlendAttachmentState{
        .blendEnable         = blend_state.blend_enable,
        .srcColorBlendFactor = to_vk_blend_factor(blend_state.src_color_blend_factor),
        .dstColorBlendFactor = to_vk_blend_factor(blend_state.dst_color_blend_factor),
        .colorBlendOp        = to_vk_blend_op(blend_state.color_blend_op),
        .srcAlphaBlendFactor = to_vk_blend_factor(blend_state.src_alpha_blend_factor),
        .dstAlphaBlendFactor = to_vk_blend_factor(blend_state.dst_alpha_blend_factor),
        .alphaBlendOp        = to_vk_blend_op(blend_state.alpha_blend_op),
        .colorWriteMask      = to_vk_color_mask(blend_state.color_write_mask),
    };
}

inline constexpr auto to_vk_viewport(ViewPort view_port) noexcept {
    // Flip viewport because engine NDC is Y-up.
    return vk::Viewport{
        .x        = view_port.x,
        .y        = view_port.y + view_port.height,
        .width    = view_port.width,
        .height   = -view_port.height,
        .minDepth = view_port.min_depth,
        .maxDepth = view_port.max_depth,
    };
}

inline constexpr auto to_vk_clear_value(ClearValue clear_value) noexcept -> vk::ClearValue {
    if (std::holds_alternative<ClearColor>(clear_value)) {
        return {
            .color = {.float32 = std::get<ClearColor>(clear_value).data},
        };
    } else {
        return {
            .depthStencil = {.depth = std::get<ClearDepthStencil>(clear_value).depth, .stencil = std::get<ClearDepthStencil>(clear_value).stencil},
        };
    }
}

inline constexpr auto to_vk_access_flags(BarrierAccess access) noexcept -> vk::AccessFlags2 {
    vk::AccessFlags2 result = vk::AccessFlagBits2::eNone;
    if (access == BarrierAccess::None) {
        return result;
    }
    if (utils::has_flag(access, BarrierAccess::CopySrc)) {
        result |= vk::AccessFlagBits2::eTransferRead;
    }
    if (utils::has_flag(access, BarrierAccess::CopyDst)) {
        result |= vk::AccessFlagBits2::eTransferWrite;
    }
    if (utils::has_flag(access, BarrierAccess::Index)) {
        result |= vk::AccessFlagBits2::eIndexRead;
    }
    if (utils::has_flag(access, BarrierAccess::Vertex)) {
        result |= vk::AccessFlagBits2::eVertexAttributeRead;
    }
    if (utils::has_flag(access, BarrierAccess::ShaderRead)) {
        result |= vk::AccessFlagBits2::eShaderRead;
    }
    if (utils::has_flag(access, BarrierAccess::ShaderWrite)) {
        result |= vk::AccessFlagBits2::eShaderWrite;
    }
    if (utils::has_flag(access, BarrierAccess::DepthStencilRead)) {
        result |= vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    }
    if (utils::has_flag(access, BarrierAccess::DepthStencilWrite)) {
        result |= vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    }
    if (utils::has_flag(access, BarrierAccess::RenderTarget)) {
        result |= vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite;
    }
    if (utils::has_flag(access, BarrierAccess::Present)) {
        result |= vk::AccessFlagBits2::eMemoryRead;
    }
    return result;
}

inline constexpr auto to_vk_pipeline_stage2(PipelineStage stage) noexcept -> vk::PipelineStageFlags2 {
    if (utils::has_flag(stage, PipelineStage::All)) {
        return vk::PipelineStageFlagBits2::eAllCommands;
    }
    vk::PipelineStageFlags2 result = vk::PipelineStageFlagBits2::eNone;
    if (utils::has_flag(stage, PipelineStage::VertexInput)) {
        result |= vk::PipelineStageFlagBits2::eVertexInput;
    }
    if (utils::has_flag(stage, PipelineStage::VertexShader)) {
        result |= vk::PipelineStageFlagBits2::eVertexShader;
    }
    if (utils::has_flag(stage, PipelineStage::PixelShader)) {
        result |= vk::PipelineStageFlagBits2::eFragmentShader;
    }
    if (utils::has_flag(stage, PipelineStage::DepthStencil)) {
        result |= vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
    }
    if (utils::has_flag(stage, PipelineStage::Render)) {
        result |= vk::PipelineStageFlagBits2::eColorAttachmentOutput;
    }
    if (utils::has_flag(stage, PipelineStage::AllGraphics)) {
        result |= vk::PipelineStageFlagBits2::eAllGraphics;
    }
    if (utils::has_flag(stage, PipelineStage::ComputeShader)) {
        result |= vk::PipelineStageFlagBits2::eComputeShader;
    }
    if (utils::has_flag(stage, PipelineStage::Copy)) {
        result |= vk::PipelineStageFlagBits2::eCopy;
    }
    if (utils::has_flag(stage, PipelineStage::Resolve)) {
        result |= vk::PipelineStageFlagBits2::eResolve;
    }
    return result;
}

inline constexpr auto get_vk_image_aspect(const TextureDesc& desc) noexcept -> vk::ImageAspectFlags {
    switch (desc.format) {
        case Format::D32_FLOAT_S8X24_UINT:
        case Format::D24_UNORM_S8_UINT:
            return vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil;
        case Format::D32_FLOAT:
        case Format::D16_UNORM:
            return vk::ImageAspectFlagBits::eDepth;
        case Format::UNKNOWN:
            return vk::ImageAspectFlagBits::eNone;
        default:
            return vk::ImageAspectFlagBits::eColor;
    }
}

inline constexpr auto to_vk_image_layout(TextureLayout layout) noexcept -> vk::ImageLayout {
    switch (layout) {
        case TextureLayout::Unkown:
            return vk::ImageLayout::eUndefined;
        case TextureLayout::Common:
            return vk::ImageLayout::eGeneral;
        case TextureLayout::CopySrc:
            return vk::ImageLayout::eTransferSrcOptimal;
        case TextureLayout::CopyDst:
            return vk::ImageLayout::eTransferDstOptimal;
        case TextureLayout::ShaderRead:
            return vk::ImageLayout::eShaderReadOnlyOptimal;
        case TextureLayout::ShaderWrite:
            return vk::ImageLayout::eGeneral;
        case TextureLayout::DepthStencilRead:
            return vk::ImageLayout::eDepthStencilReadOnlyOptimal;
        case TextureLayout::DepthStencilWrite:
            return vk::ImageLayout::eDepthStencilAttachmentOptimal;
        case TextureLayout::RenderTarget:
        case TextureLayout::ResolveSrc:
        case TextureLayout::ResolveDst:
            return vk::ImageLayout::eColorAttachmentOptimal;
        case TextureLayout::Present:
            return vk::ImageLayout::ePresentSrcKHR;
        default:
            return vk::ImageLayout::eUndefined;
    }
}

inline constexpr auto to_vk_image_type(const TextureDesc& desc) noexcept -> vk::ImageType {
    if (desc.height == 1 && desc.depth == 1) {
        return vk::ImageType::e1D;
    } else if (desc.depth == 1) {
        return vk::ImageType::e2D;
    } else {
        return vk::ImageType::e3D;
    }
}

inline constexpr auto to_vk_image_create_info(const TextureDesc& desc, bool host_image_copy = true) noexcept -> vk::ImageCreateInfo {
    return {
        .imageType = to_vk_image_type(desc),
        .format    = to_vk_format(desc.format),
        .extent    = vk::Extent3D{
            .width  = desc.width,
            .height = desc.height,
            .depth  = desc.depth,
        },
        .mipLevels     = desc.mip_levels,
        .arrayLayers   = desc.array_size,
        .samples       = vk::SampleCountFlagBits::e1,
        .tiling        = vk::ImageTiling::eOptimal,
        .usage         = to_vk_image_usage(desc.usages, host_image_copy),
        .sharingMode   = vk::SharingMode::eExclusive,
        .initialLayout = vk::ImageLayout::eUndefined,
    };
};

inline constexpr auto to_vk_image_view_type(const TextureDesc& desc) noexcept -> vk::ImageViewType {
    vk::ImageViewType image_view_type;
    if (desc.height == 1 && desc.depth == 1) {
        image_view_type = desc.array_size == 1 ? vk::ImageViewType::e1D : vk::ImageViewType::e1DArray;
    } else if (desc.depth == 1) {
        image_view_type = desc.array_size == 1 ? vk::ImageViewType::e2D : vk::ImageViewType::e2DArray;
    } else {
        image_view_type = vk::ImageViewType::e3D;
    }
    if (utils::has_flag(desc.usages, TextureUsageFlags::Cube)) {
        image_view_type = vk::ImageViewType::eCube;
    }
    if (utils::has_flag(desc.usages, TextureUsageFlags::CubeArray)) {
        image_view_type = vk::ImageViewType::eCubeArray;
    }
    return image_view_type;
}

inline constexpr auto to_vk_image_view_create_info(const TextureDesc& desc, vk::Image image) noexcept -> vk::ImageViewCreateInfo {
    return {
        .image            = image,
        .viewType         = to_vk_image_view_type(desc),
        .format           = to_vk_format(desc.format),
        .subresourceRange = vk::ImageSubresourceRange{
            .aspectMask     = get_vk_image_aspect(desc),
            .baseMipLevel   = 0,
            .levelCount     = desc.mip_levels,
            .baseArrayLayer = 0,
            .layerCount     = desc.array_size,
        },
    };
}

inline auto to_vk_image_view_create_info(const TextureViewDesc& view_desc, vk::Image image) noexcept -> vk::ImageViewCreateInfo {
    const auto& desc = view_desc.texture->GetDesc();
    return {
        .image            = image,
        .viewType         = to_vk_image_view_type(desc),
        .format           = to_vk_format(desc.format),
        .subresourceRange = vk::ImageSubresourceRange{
            .aspectMask     = get_vk_image_aspect(desc),
            .baseMipLevel   = view_desc.base_mip_level,
            .levelCount     = view_desc.mip_levels,
            .baseArrayLayer = view_desc.base_array_layer,
            .layerCount     = view_desc.layer_count,
        },
    };
}

inline constexpr auto to_vk_image_subresource_layer(const TextureSubresourceLayer subresource, const TextureDesc& desc) -> vk::ImageSubresourceLayers {
    return vk::ImageSubresourceLayers{
        .aspectMask     = get_vk_image_aspect(desc),
        .mipLevel       = subresource.mip_level,
        .baseArrayLayer = subresource.base_array_layer,
        .layerCount     = subresource.layer_count,
    };
}

inline constexpr auto to_vk_memory_barrier(GlobalBarrier barrier) noexcept -> vk::MemoryBarrier2 {
    return {
        .srcStageMask  = to_vk_pipeline_stage2(barrier.src_stage),
        .srcAccessMask = to_vk_access_flags(barrier.src_access),
        .dstStageMask  = to_vk_pipeline_stage2(barrier.dst_stage),
        .dstAccessMask = to_vk_access_flags(barrier.dst_access),
    };
}

inline auto to_bindless_type(const vk::DescriptorType vk_type) -> BindlessHandleType {
    switch (vk_type) {
        case vk::DescriptorType::eSampler:
            return BindlessHandleType::Sampler;
        case vk::DescriptorType::eSampledImage:
            return BindlessHandleType::Texture;
        case vk::DescriptorType::eUniformBuffer:
        case vk::DescriptorType::eStorageBuffer:
            return BindlessHandleType::Buffer;
        default:
            return BindlessHandleType::Invalid;
    }
}

}  // namespace hitagi::gfx

namespace hitagi::gfx {

auto custom_vk_allocation_fn(
    void* p_this, std::size_t size, std::size_t alignment, vk::SystemAllocationScope) -> void* {
    auto& record = *static_cast<VulkanAllocationRecord*>(p_this);
    std::scoped_lock lock(record.mutex);
    auto& allocation_record = record.allocations;
    auto  allocator         = std::pmr::get_default_resource();
    auto  ptr               = allocator->allocate(size, alignment);
    allocation_record.emplace(ptr, std::make_pair(size, alignment));
    return ptr;
}

auto custom_vk_reallocation_fn(
    void* p_this, void* origin_ptr, std::size_t new_size, std::size_t alignment, vk::SystemAllocationScope) -> void* {
    auto& record = *static_cast<VulkanAllocationRecord*>(p_this);
    std::scoped_lock lock(record.mutex);
    auto& allocation_record = record.allocations;

    auto allocator = std::pmr::get_default_resource();
    // just like allocation
    if (origin_ptr == nullptr) {
        auto new_ptr = allocator->allocate(new_size, alignment);
        allocation_record.emplace(new_ptr, std::make_pair(new_size, alignment));
        return new_ptr;
    }
    // just like free
    else if (new_size == 0) {
        auto [old_size, old_alignment] = allocation_record.at(origin_ptr);
        allocation_record.erase(origin_ptr);
        allocator->deallocate(origin_ptr, old_size, old_alignment);
        return nullptr;
    }
    // reallocation
    else {
        // allocate new memory
        auto new_ptr = allocator->allocate(new_size, alignment);
        allocation_record.emplace(new_ptr, std::make_pair(new_size, alignment));

        auto [old_size, old_alignment] = allocation_record.at(origin_ptr);
        allocation_record.erase(origin_ptr);

        // copy origin data to new one
        std::memcpy(new_ptr, origin_ptr, std::min(old_size, new_size));

        // free origin data
        allocator->deallocate(origin_ptr, old_size, old_alignment);

        return new_ptr;
    }
}

auto custom_vk_free_fn(void* p_this, void* ptr) -> void {
    if (ptr == nullptr) return;

    auto& record = *static_cast<VulkanAllocationRecord*>(p_this);
    std::scoped_lock lock(record.mutex);
    auto& allocation_record = record.allocations;

    auto allocator         = std::pmr::get_default_resource();
    auto [size, alignment] = allocation_record.at(ptr);
    allocation_record.erase(ptr);
    allocator->deallocate(ptr, size, alignment);
}

auto custom_debug_message_fn(vk::DebugUtilsMessageSeverityFlagBitsEXT severity, vk::DebugUtilsMessageTypeFlagsEXT type, vk::DebugUtilsMessengerCallbackDataEXT const* p_data, void* p_logger) -> VkBool32 {
    auto logger = static_cast<spdlog::logger*>(p_logger);

    std::pmr::vector<std::pmr::string> messages;

    auto message_id = std::format("{:#x}", static_cast<std::uint32_t>(p_data->messageIdNumber));
    messages.emplace_back(fmt::format(
        "{}[ {} ]:{} -------------",
        fmt::styled(vk::to_string(type), fmt::fg(type == vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance ? fmt::color::orange : fmt::color::red)),
        p_data->pMessageIdName,
        message_id));

    std::string_view detail{p_data->pMessage};
    detail.remove_prefix(detail.find(message_id) + message_id.size() + 3);
    messages.emplace_back(detail);

    if (p_data->queueLabelCount > 0) {
        messages.emplace_back("Queue Labels:");
        for (std::uint32_t i = 0; i < p_data->queueLabelCount; i++) {
            auto color     = math::to_hex(p_data->pQueueLabels->color);
            auto fmt_color = fmt::rgb(color.r, color.g, color.b);
            messages.emplace_back(fmt::format("{}, ", fmt::styled(p_data->pQueueLabels[i].pLabelName, fmt::fg(fmt_color))));
        }
    }

    if (p_data->cmdBufLabelCount > 0) {
        messages.emplace_back("Command Buffer Labels: ");
        for (std::uint32_t i = 0; i < p_data->cmdBufLabelCount; i++) {
            auto color     = math::to_hex(p_data->pCmdBufLabels->color);
            auto fmt_color = fmt::rgb(color.r, color.g, color.b);
            messages.emplace_back(fmt::format("{}, ", fmt::styled(p_data->pCmdBufLabels[i].pLabelName, fmt::fg(fmt_color))));
        }
    }

    if (p_data->objectCount > 0) {
        messages.emplace_back("Objects:");
        for (std::uint32_t i = 0; i < p_data->objectCount; i++) {
            messages.emplace_back(std::format(
                "\t {}({:>12}, {:#018x})",
                p_data->pObjects->pObjectName == nullptr ? "" : p_data->pObjects->pObjectName,
                vk::to_string(static_cast<vk::ObjectType>(p_data->pObjects[i].objectType)),
                p_data->pObjects[i].objectHandle));
        }
    }

    messages.emplace_back(messages.front() + "End");
    bool error = false;
    for (const auto& message : messages) {
        switch (severity) {
            case vk::DebugUtilsMessageSeverityFlagBitsEXT::eVerbose:
                logger->trace(message);
                break;
            case vk::DebugUtilsMessageSeverityFlagBitsEXT::eInfo:
                logger->info(message);
                break;
            case vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning:
                logger->warn(message);
                break;
            case vk::DebugUtilsMessageSeverityFlagBitsEXT::eError:
                logger->error(message);
                error = true;
                break;
            default:
                break;
        }
    }
    return error;
}

auto create_initial_vulkan_context() -> vk::raii::Context {
#ifdef __ANDROID__
    const auto system_vk = interop::load_system_vulkan_library();
    if (!system_vk.get_proc_addr) {
        throw std::runtime_error("Failed to load Android system libvulkan.so");
    }
    return vk::raii::Context{system_vk.get_proc_addr};
#else
    return vk::raii::Context{};
#endif
}

auto create_vulkan_instance(const vk::raii::Context& context, const vk::AllocationCallbacks& allocator, spdlog::logger& logger) -> std::unique_ptr<vk::raii::Instance> {
    logger.trace("Create Vulkan Instance...");
    const vk::ApplicationInfo app_info{
        .pApplicationName   = "Hitagi",
        .applicationVersion = vk::makeVersion(0, 0, 1),
        .pEngineName        = "Hitagi",
        .engineVersion      = vk::makeVersion(0, 0, 1),
        .apiVersion         = context.enumerateInstanceVersion(),
    };
    logger.trace("Vulkan API Version: {}.{}.{}",
                 vk::versionMajor(app_info.apiVersion),
                 vk::versionMinor(app_info.apiVersion),
                 vk::versionPatch(app_info.apiVersion));

    const auto instance_extensions = get_instance_extensions();
    return std::make_unique<vk::raii::Instance>(
        context,
        vk::InstanceCreateInfo{
            .pApplicationInfo        = &app_info,
            .enabledExtensionCount   = static_cast<std::uint32_t>(instance_extensions.size()),
            .ppEnabledExtensionNames = instance_extensions.data(),
        },
        allocator);
}

#ifdef HITAGI_DEBUG
auto create_vulkan_debug_messenger(const vk::raii::Instance& instance, const vk::AllocationCallbacks& allocator, spdlog::logger& logger) -> std::unique_ptr<vk::raii::DebugUtilsMessengerEXT> {
    logger.trace("Enable validation message logger...");
    return std::make_unique<vk::raii::DebugUtilsMessengerEXT>(
        instance,
        vk::DebugUtilsMessengerCreateInfoEXT{
            .messageSeverity =
                vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning |
                vk::DebugUtilsMessageSeverityFlagBitsEXT::eError,
            .messageType =
                vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral |
                vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance |
                vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation,
            .pfnUserCallback = custom_debug_message_fn,
            .pUserData       = &logger,
        },
        allocator);
}
#endif

auto enumerate_suitable_physical_devices(const vk::raii::Instance& instance, spdlog::logger& logger) -> std::pair<vk::raii::PhysicalDevices, bool> {
    auto physical_devices = instance.enumeratePhysicalDevices();
    logger.trace("Found {} Vulkan physical devices", physical_devices.size());
    bool saw_adreno = false;
    for (const auto& device : physical_devices) {
        const auto props = device.getProperties();
        logger.trace("\t - {} (Vulkan {}.{}.{})",
                     props.deviceName.data(),
                     vk::versionMajor(props.apiVersion),
                     vk::versionMinor(props.apiVersion),
                     vk::versionPatch(props.apiVersion));
        if (is_adreno_physical_device(device)) {
            saw_adreno = true;
        }
    }
    std::erase_if(physical_devices, [](const auto& device) { return !is_physical_suitable(device); });
    return {std::move(physical_devices), saw_adreno};
}

#ifdef __ANDROID__
auto has_custom_adreno_vulkan_driver() -> bool {
    return !interop::android::GetCachedAndroidNativeLibraryDir().empty();
}

auto create_custom_adreno_vulkan_context() -> std::optional<vk::raii::Context> {
    const auto native_lib_dir = interop::android::GetCachedAndroidNativeLibraryDir();
    if (native_lib_dir.empty()) return std::nullopt;
    const auto custom_vk = interop::load_custom_adreno_vulkan_library(native_lib_dir.c_str(), native_lib_dir.c_str());
    if (!custom_vk.get_proc_addr) return std::nullopt;
    return vk::raii::Context{custom_vk.get_proc_addr};
}
#endif

}  // namespace hitagi::gfx
