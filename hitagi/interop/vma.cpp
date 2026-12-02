#if defined(__ANDROID__)
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#endif
#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>
