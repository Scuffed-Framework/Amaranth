// VMA's implementation lives in exactly one translation unit. It used to be in Images/Image.cpp.
#ifndef VK_NO_PROTOTYPES
    #define VK_NO_PROTOTYPES
#endif
#include <volk.h>

#ifndef VMA_STATIC_VULKAN_FUNCTIONS
    #define VMA_STATIC_VULKAN_FUNCTIONS 0
#endif
#ifndef VMA_DYNAMIC_VULKAN_FUNCTIONS
    #define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#endif

#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>
