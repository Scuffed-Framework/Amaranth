#ifndef NO_SDL_VULKAN_TYPEDEFS
    #define NO_SDL_VULKAN_TYPEDEFS // we use volk's Vulkan types (same as Platform/Windowing/Window.hpp)
#endif

#include "VulkanContext.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <unordered_set>

#include <SDL3/SDL_vulkan.h>
#include <fmt/format.h>

#include <Engine/Log/Log.hpp>

namespace Amaranth::RHI::Vulkan
{
    namespace
    {
        constexpr const char *kValidationLayer = "VK_LAYER_KHRONOS_validation";

        VKAPI_ATTR VkBool32 VKAPI_CALL DebugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                     VkDebugUtilsMessageTypeFlagsEXT,
                                                     const VkDebugUtilsMessengerCallbackDataEXT *data, void *)
        {
            const char *msg = data->pMessage;
            if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
                Log::Error(fmt::runtime("{}"), msg);
            else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
                Log::Warning(fmt::runtime("{}"), msg);
            else
                Log::Info(fmt::runtime("{}"), msg);
            return VK_FALSE;
        }

        GpuVendor VendorFromId(uint32_t id)
        {
            switch (id)
            {
                case 0x10DE:
                    return GpuVendor::Nvidia;
                case 0x1002:
                    return GpuVendor::Amd;
                case 0x8086:
                    return GpuVendor::Intel;
                case 0x106B:
                    return GpuVendor::Apple;
                case 0x5143:
                    return GpuVendor::Qualcomm;
                case 0x1414:
                    return GpuVendor::Microsoft;
                default:
                    return GpuVendor::Unknown;
            }
        }

        AdapterType TypeFromVk(VkPhysicalDeviceType t)
        {
            switch (t)
            {
                case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
                    return AdapterType::Discrete;
                case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
                    return AdapterType::Integrated;
                case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
                    return AdapterType::Virtual;
                case VK_PHYSICAL_DEVICE_TYPE_CPU:
                    return AdapterType::Cpu;
                default:
                    return AdapterType::Unknown;
            }
        }

        AdapterInfo MakeAdapterInfo(VkPhysicalDevice pd, uint32_t index)
        {
            VkPhysicalDeviceProperties p = {};
            vkGetPhysicalDeviceProperties(pd, &p);
            VkPhysicalDeviceMemoryProperties m = {};
            vkGetPhysicalDeviceMemoryProperties(pd, &m);

            AdapterInfo a;
            a.name          = p.deviceName;
            a.vendorId      = p.vendorID;
            a.deviceId      = p.deviceID;
            a.vendor        = VendorFromId(p.vendorID);
            a.type          = TypeFromVk(p.deviceType);
            a.driverVersion = p.driverVersion;
            a.apiVersion    = p.apiVersion;
            a.index         = index;
            a.nativeHandle  = reinterpret_cast<void *>(pd);
            for (uint32_t i = 0; i < m.memoryHeapCount; ++i)
                (m.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT ? a.dedicatedVideoMemory
                                                                          : a.sharedSystemMemory) +=
                        m.memoryHeaps[i].size;
            return a;
        }

        std::vector<VkExtensionProperties> DeviceExtensions(VkPhysicalDevice pd)
        {
            uint32_t n = 0;
            vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, nullptr);
            std::vector<VkExtensionProperties> v(n);
            vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, v.data());
            return v;
        }

        bool HasExt(const std::vector<VkExtensionProperties> &v, const char *name)
        {
            return std::any_of(v.begin(), v.end(),
                               [&](const auto &e) { return std::strcmp(e.extensionName, name) == 0; });
        }

        std::vector<const char *> SdlInstanceExtensions()
        {
            uint32_t count        = 0;
            const char *const *ex = SDL_Vulkan_GetInstanceExtensions(&count);
            if (!ex)
                Log::Warning("[RHI/Vulkan] SDL reports no Vulkan instance extensions (video subsystem not "
                             "initialised yet?); surfaces will not be creatable");
            return ex ? std::vector<const char *>(ex, ex + count) : std::vector<const char *>{};
        }

        /// 0 = unsuitable. Higher is better.
        uint32_t ScoreDevice(VkPhysicalDevice pd)
        {
            const auto exts = DeviceExtensions(pd);
            if (!HasExt(exts, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
                return 0;

            VkPhysicalDeviceProperties p = {};
            vkGetPhysicalDeviceProperties(pd, &p);
            if (VK_VERSION_MAJOR(p.apiVersion) < 1 ||
                (VK_VERSION_MAJOR(p.apiVersion) == 1 && VK_VERSION_MINOR(p.apiVersion) < 3))
                return 0; // Vulkan 1.3 baseline

            VkPhysicalDeviceVulkan13Features f13 = {};
            f13.sType                            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
            VkPhysicalDeviceVulkan12Features f12 = {};
            f12.sType                            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
            f12.pNext                            = &f13;
            VkPhysicalDeviceFeatures2 f2         = {};
            f2.sType                             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            f2.pNext                             = &f12;
            vkGetPhysicalDeviceFeatures2(pd, &f2);

            if (!f13.dynamicRendering || !f13.synchronization2 || !f12.timelineSemaphore)
                return 0; // RHI baseline

            uint32_t score = 0;
            switch (p.deviceType)
            {
                case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
                    score += 10000;
                    break;
                case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
                    score += 1000;
                    break;
                case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
                    score += 500;
                    break;
                case VK_PHYSICAL_DEVICE_TYPE_CPU:
                    score += 100;
                    break;
                default:
                    score += 50;
                    break;
            }
            if (f12.descriptorIndexing)
                score += 50;
            if (f12.bufferDeviceAddress)
                score += 50;

            VkPhysicalDeviceMemoryProperties mem = {};
            vkGetPhysicalDeviceMemoryProperties(pd, &mem);
            VkDeviceSize vram = 0;
            for (uint32_t i = 0; i < mem.memoryHeapCount; ++i)
                if (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                    vram += mem.memoryHeaps[i].size;
            score += static_cast<uint32_t>(std::min<VkDeviceSize>(vram / (1024ull * 1024 * 1024), 16) * 10);
            score += p.limits.maxImageDimension2D / 1000;
            return score;
        }

        bool Available(VkBool32 v) { return v == VK_TRUE; }
    } // namespace

    // ================================================================ lifetime
    Expected<std::unique_ptr<VulkanContext>> VulkanContext::Create(const DeviceDesc &desc)
    {
        std::unique_ptr<VulkanContext> ctx(new VulkanContext());
        if (const Result r = ctx->CreateInstance(desc); Failed(r))
            return std::unexpected(r);
        if (const Result r = ctx->SelectPhysicalDevice(desc); Failed(r))
            return std::unexpected(r);
        ctx->FindQueueFamilies();
        if (const Result r = ctx->CreateDevice(); Failed(r))
            return std::unexpected(r);
        return ctx;
    }

    VulkanContext::~VulkanContext()
    {
        if (device_)
            vkDestroyDevice(device_, nullptr);
        if (messenger_ && vkDestroyDebugUtilsMessengerEXT)
            vkDestroyDebugUtilsMessengerEXT(instance_, messenger_, nullptr);
        if (instance_)
            vkDestroyInstance(instance_, nullptr);
    }

    Result VulkanContext::CreateInstance(const DeviceDesc &desc)
    {
        if (const VkResult vr = volkInitialize(); vr != VK_SUCCESS)
        {
            Log::Error("[RHI/Vulkan] No Vulkan loader found (volkInitialize failed)");
            return Result::BackendUnavailable;
        }

        // ---- layers
        validation_ = desc.enableValidation;
        if (validation_)
        {
            uint32_t n = 0;
            vkEnumerateInstanceLayerProperties(&n, nullptr);
            std::vector<VkLayerProperties> layers(n);
            vkEnumerateInstanceLayerProperties(&n, layers.data());
            const bool found = std::any_of(layers.begin(), layers.end(), [](const auto &l)
                                           { return std::strcmp(l.layerName, kValidationLayer) == 0; });
            if (!found)
            {
                Log::Warning("[RHI/Vulkan] Validation requested but {} is not installed; continuing without",
                             kValidationLayer);
                validation_ = false;
            }
        }

        // ---- extensions
        uint32_t extCount = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &extCount, nullptr);
        std::vector<VkExtensionProperties> available(extCount);
        vkEnumerateInstanceExtensionProperties(nullptr, &extCount, available.data());

        std::vector<const char *> extensions = SdlInstanceExtensions();
        if ((validation_ || desc.enableDebugLabels) && HasExt(available, "VK_EXT_debug_utils"))
        {
            extensions.push_back("VK_EXT_debug_utils");
            debugUtils_ = true;
        }
        if (HasExt(available, "VK_EXT_swapchain_colorspace")) // lets surfaces report HDR10 / scRGB formats
            extensions.push_back("VK_EXT_swapchain_colorspace");

        VkApplicationInfo app = {};
        app.sType             = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName  = desc.applicationName;
        app.pEngineName       = "SF Engine";
        app.apiVersion        = VK_API_VERSION_1_3;

        VkDebugUtilsMessengerCreateInfoEXT dbg = {};
        dbg.sType                              = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        dbg.messageSeverity =
                VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        dbg.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                          VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        dbg.pfnUserCallback = &DebugCallback;

        VkInstanceCreateInfo ci    = {};
        ci.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ci.pApplicationInfo        = &app;
        ci.enabledExtensionCount   = static_cast<uint32_t>(extensions.size());
        ci.ppEnabledExtensionNames = extensions.data();
        if (validation_)
        {
            ci.enabledLayerCount   = 1;
            ci.ppEnabledLayerNames = &kValidationLayer;
            if (debugUtils_)
                ci.pNext = &dbg; // also covers instance create/destroy
        }

        if (const VkResult vr = vkCreateInstance(&ci, nullptr, &instance_); vr != VK_SUCCESS)
        {
            Log::Error("[RHI/Vulkan] vkCreateInstance failed ({})", static_cast<int>(vr));
            return Result::BackendUnavailable;
        }
        volkLoadInstanceOnly(instance_);

        if (validation_ && debugUtils_ && vkCreateDebugUtilsMessengerEXT)
            vkCreateDebugUtilsMessengerEXT(instance_, &dbg, nullptr, &messenger_);
        return Result::Ok;
    }

    Result VulkanContext::SelectPhysicalDevice(const DeviceDesc &desc)
    {
        uint32_t n = 0;
        vkEnumeratePhysicalDevices(instance_, &n, nullptr);
        if (n == 0)
        {
            Log::Error("[RHI/Vulkan] No GPUs with Vulkan support found");
            return Result::NoSuitableAdapter;
        }
        std::vector<VkPhysicalDevice> devices(n);
        vkEnumeratePhysicalDevices(instance_, &n, devices.data());

        if (desc.adapterIndex != ~0u)
        {
            if (desc.adapterIndex >= n)
                return Result::NoSuitableAdapter;
            if (ScoreDevice(devices[desc.adapterIndex]) == 0)
            {
                Log::Error("[RHI/Vulkan] Adapter {} lacks the Vulkan 1.3 baseline (dynamic rendering, "
                           "synchronization2, timeline semaphores) or swapchain support",
                           desc.adapterIndex);
                return Result::MissingRequiredFeature;
            }
            physical_ = devices[desc.adapterIndex];
        } else
        {
            uint32_t best = 0;
            for (VkPhysicalDevice d: devices)
            {
                const uint32_t s = ScoreDevice(d);
                if (s > best)
                {
                    best      = s;
                    physical_ = d;
                }
            }
            if (!physical_)
            {
                Log::Error("[RHI/Vulkan] No adapter meets the Vulkan 1.3 baseline");
                return Result::NoSuitableAdapter;
            }
        }

        // ---- cache properties
        VkPhysicalDeviceVulkan12Properties p12 = {};
        p12.sType                              = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES;
        VkPhysicalDeviceProperties2 p2         = {};
        p2.sType                               = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        p2.pNext                               = &p12;
        vkGetPhysicalDeviceProperties2(physical_, &p2);
        props_ = p2.properties;
        vkGetPhysicalDeviceMemoryProperties(physical_, &memProps_);

        indexingProps_.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES;
        indexingProps_.maxDescriptorSetUpdateAfterBindSamplers = p12.maxDescriptorSetUpdateAfterBindSamplers;
        indexingProps_.maxDescriptorSetUpdateAfterBindUniformBuffers =
                p12.maxDescriptorSetUpdateAfterBindUniformBuffers;
        indexingProps_.maxDescriptorSetUpdateAfterBindStorageBuffers =
                p12.maxDescriptorSetUpdateAfterBindStorageBuffers;
        indexingProps_.maxDescriptorSetUpdateAfterBindSampledImages = p12.maxDescriptorSetUpdateAfterBindSampledImages;
        indexingProps_.maxDescriptorSetUpdateAfterBindStorageImages = p12.maxDescriptorSetUpdateAfterBindStorageImages;
        indexingProps_.maxUpdateAfterBindDescriptorsInAllPools      = p12.maxUpdateAfterBindDescriptorsInAllPools;
        return Result::Ok;
    }

    void VulkanContext::FindQueueFamilies()
    {
        uint32_t n = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &n, nullptr);
        std::vector<VkQueueFamilyProperties> fam(n);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &n, fam.data());

        bool haveGraphics = false, haveCompute = false, haveTransfer = false;
        bool dedicatedCompute = false, dedicatedTransfer = false;
        uint32_t firstCompute = 0, firstTransfer = 0;

        for (uint32_t i = 0; i < n; ++i)
        {
            const auto flags = fam[i].queueFlags;
            if (fam[i].queueCount == 0)
                continue;
            if ((flags & VK_QUEUE_GRAPHICS_BIT) && !haveGraphics)
            {
                graphicsFamily_ = i;
                haveGraphics    = true;
            }
            if ((flags & VK_QUEUE_COMPUTE_BIT) && !haveCompute)
            {
                firstCompute = i;
                haveCompute  = true;
            }
            if ((flags & VK_QUEUE_COMPUTE_BIT) && !(flags & VK_QUEUE_GRAPHICS_BIT) && !dedicatedCompute)
            {
                computeFamily_   = i;
                dedicatedCompute = true;
            }
            if ((flags & VK_QUEUE_TRANSFER_BIT) && !haveTransfer)
            {
                firstTransfer = i;
                haveTransfer  = true;
            }
            if (flags == VK_QUEUE_TRANSFER_BIT && !dedicatedTransfer) // transfer-only family
            {
                transferFamily_   = i;
                dedicatedTransfer = true;
            }
        }
        if (!dedicatedCompute)
            computeFamily_ = haveCompute ? firstCompute : graphicsFamily_;
        if (!dedicatedTransfer)
            transferFamily_ = haveTransfer ? firstTransfer : graphicsFamily_;

        // Presentation support depends on the surface; the swapchain code verifies it per surface. Graphics
        // families can present on every desktop driver we target.
        presentFamily_ = graphicsFamily_;
    }

    Result VulkanContext::CreateDevice()
    {
        // ---- what the GPU supports
        VkPhysicalDeviceMeshShaderFeaturesEXT availMesh = {};
        availMesh.sType                                 = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
        VkPhysicalDeviceVulkan13Features a13            = {};
        a13.sType                                       = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        a13.pNext                                       = &availMesh;
        VkPhysicalDeviceVulkan12Features a12            = {};
        a12.sType                                       = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        a12.pNext                                       = &a13;
        VkPhysicalDeviceVulkan11Features a11            = {};
        a11.sType                                       = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        a11.pNext                                       = &a12;
        VkPhysicalDeviceFeatures2 a2                    = {};
        a2.sType                                        = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        a2.pNext                                        = &a11;
        vkGetPhysicalDeviceFeatures2(physical_, &a2);
        const auto &a10 = a2.features;

        const auto exts = DeviceExtensions(physical_);

        // ---- core 1.0
        VkPhysicalDeviceFeatures r10 = {};
        auto on10                    = [&](VkBool32 avail, VkBool32 &dst)
        {
            if (Available(avail))
                dst = VK_TRUE;
        };
        on10(a10.sampleRateShading, r10.sampleRateShading);
        on10(a10.fillModeNonSolid, r10.fillModeNonSolid);
        on10(a10.wideLines, r10.wideLines);
        on10(a10.samplerAnisotropy, r10.samplerAnisotropy);
        if (Available(a10.textureCompressionBC))
            r10.textureCompressionBC = VK_TRUE;
        else if (Available(a10.textureCompressionASTC_LDR))
            r10.textureCompressionASTC_LDR = VK_TRUE;
        else if (Available(a10.textureCompressionETC2))
            r10.textureCompressionETC2 = VK_TRUE;
        on10(a10.vertexPipelineStoresAndAtomics, r10.vertexPipelineStoresAndAtomics);
        on10(a10.fragmentStoresAndAtomics, r10.fragmentStoresAndAtomics);
        on10(a10.shaderStorageImageExtendedFormats, r10.shaderStorageImageExtendedFormats);
        on10(a10.shaderStorageImageWriteWithoutFormat, r10.shaderStorageImageWriteWithoutFormat);
        on10(a10.shaderStorageImageReadWithoutFormat, r10.shaderStorageImageReadWithoutFormat);
        on10(a10.geometryShader, r10.geometryShader);
        on10(a10.tessellationShader, r10.tessellationShader);
        on10(a10.multiViewport, r10.multiViewport);
        on10(a10.multiDrawIndirect, r10.multiDrawIndirect);
        on10(a10.drawIndirectFirstInstance, r10.drawIndirectFirstInstance);
        on10(a10.depthClamp, r10.depthClamp);
        on10(a10.depthBiasClamp, r10.depthBiasClamp);
        on10(a10.independentBlend, r10.independentBlend);
        on10(a10.imageCubeArray, r10.imageCubeArray);
        on10(a10.shaderInt16, r10.shaderInt16);
        on10(a10.shaderInt64, r10.shaderInt64);
        on10(a10.shaderFloat64, r10.shaderFloat64);
        on10(a10.pipelineStatisticsQuery, r10.pipelineStatisticsQuery);
        on10(a10.occlusionQueryPrecise, r10.occlusionQueryPrecise);
        enabled10_ = r10;

        // ---- 1.1 / 1.2 / 1.3
        VkPhysicalDeviceVulkan11Features r11 = {};
        r11.sType                            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        on10(a11.shaderDrawParameters, r11.shaderDrawParameters);

        VkPhysicalDeviceVulkan12Features r12 = {};
        r12.sType                            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        r12.timelineSemaphore                = VK_TRUE; // guaranteed by ScoreDevice
        on10(a12.drawIndirectCount, r12.drawIndirectCount);
        on10(a12.bufferDeviceAddress, r12.bufferDeviceAddress);
        on10(a12.scalarBlockLayout, r12.scalarBlockLayout);
        on10(a12.hostQueryReset, r12.hostQueryReset);
        on10(a12.shaderFloat16, r12.shaderFloat16);
        if (Available(a12.descriptorIndexing))
        {
            r12.descriptorIndexing = VK_TRUE;
            on10(a12.runtimeDescriptorArray, r12.runtimeDescriptorArray);
            on10(a12.shaderSampledImageArrayNonUniformIndexing, r12.shaderSampledImageArrayNonUniformIndexing);
            on10(a12.shaderStorageImageArrayNonUniformIndexing, r12.shaderStorageImageArrayNonUniformIndexing);
            on10(a12.shaderStorageBufferArrayNonUniformIndexing, r12.shaderStorageBufferArrayNonUniformIndexing);
            on10(a12.shaderUniformBufferArrayNonUniformIndexing, r12.shaderUniformBufferArrayNonUniformIndexing);
            on10(a12.descriptorBindingPartiallyBound, r12.descriptorBindingPartiallyBound);
            on10(a12.descriptorBindingVariableDescriptorCount, r12.descriptorBindingVariableDescriptorCount);
            on10(a12.descriptorBindingUpdateUnusedWhilePending, r12.descriptorBindingUpdateUnusedWhilePending);
            // Required for vkUpdateDescriptorSets while command buffers using the set are pending.
            on10(a12.descriptorBindingUniformBufferUpdateAfterBind, r12.descriptorBindingUniformBufferUpdateAfterBind);
            on10(a12.descriptorBindingStorageBufferUpdateAfterBind, r12.descriptorBindingStorageBufferUpdateAfterBind);
            on10(a12.descriptorBindingSampledImageUpdateAfterBind, r12.descriptorBindingSampledImageUpdateAfterBind);
            on10(a12.descriptorBindingStorageImageUpdateAfterBind, r12.descriptorBindingStorageImageUpdateAfterBind);
            on10(a12.descriptorBindingUniformTexelBufferUpdateAfterBind,
                 r12.descriptorBindingUniformTexelBufferUpdateAfterBind);
            on10(a12.descriptorBindingStorageTexelBufferUpdateAfterBind,
                 r12.descriptorBindingStorageTexelBufferUpdateAfterBind);
        }

        VkPhysicalDeviceVulkan13Features r13 = {};
        r13.sType                            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        r13.dynamicRendering                 = VK_TRUE; // baseline
        r13.synchronization2                 = VK_TRUE; // baseline

        // ---- optional extensions
        std::vector<const char *> extensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};

        VkPhysicalDeviceMeshShaderFeaturesEXT rMesh = {};
        rMesh.sType                                 = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
        if (HasExt(exts, "VK_EXT_mesh_shader") && Available(availMesh.meshShader))
        {
            extensions.push_back("VK_EXT_mesh_shader");
            rMesh.meshShader = VK_TRUE;
            on10(availMesh.taskShader, rMesh.taskShader);
            meshShader_ = true;
        }
        if (HasExt(exts, "VK_EXT_memory_budget"))
        {
            extensions.push_back("VK_EXT_memory_budget");
            memoryBudget_ = true;
        }

        enabled12_ = r12;
        enabled13_ = r13;

        // ---- chain: Features2 -> 1.1 -> 1.2 -> 1.3 -> [mesh]
        VkPhysicalDeviceFeatures2 req2 = {};
        req2.sType                     = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        req2.features                  = r10;
        req2.pNext                     = &r11;
        r11.pNext                      = &r12;
        r12.pNext                      = &r13;
        r13.pNext                      = meshShader_ ? static_cast<void *>(&rMesh) : nullptr;

        // ---- queues (one per distinct family)
        std::unordered_set<uint32_t> families = {graphicsFamily_, presentFamily_, computeFamily_, transferFamily_};
        std::vector<VkDeviceQueueCreateInfo> queueInfos;
        const float priority = 1.0f;
        for (uint32_t f: families)
        {
            VkDeviceQueueCreateInfo qi = {};
            qi.sType                   = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            qi.queueFamilyIndex        = f;
            qi.queueCount              = 1;
            qi.pQueuePriorities        = &priority;
            queueInfos.push_back(qi);
        }

        VkDeviceCreateInfo dci      = {};
        dci.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.pNext                   = &req2;
        dci.queueCreateInfoCount    = static_cast<uint32_t>(queueInfos.size());
        dci.pQueueCreateInfos       = queueInfos.data();
        dci.enabledExtensionCount   = static_cast<uint32_t>(extensions.size());
        dci.ppEnabledExtensionNames = extensions.data();

        if (const VkResult vr = vkCreateDevice(physical_, &dci, nullptr, &device_); vr != VK_SUCCESS)
        {
            Log::Error("[RHI/Vulkan] vkCreateDevice failed ({})", static_cast<int>(vr));
            return vr == VK_ERROR_EXTENSION_NOT_PRESENT ? Result::MissingRequiredExtension
                   : vr == VK_ERROR_FEATURE_NOT_PRESENT ? Result::MissingRequiredFeature
                                                        : Result::Unknown;
        }
        volkLoadDevice(device_);

        vkGetDeviceQueue(device_, graphicsFamily_, 0, &graphicsQueue_);
        vkGetDeviceQueue(device_, presentFamily_, 0, &presentQueue_);
        vkGetDeviceQueue(device_, computeFamily_, 0, &computeQueue_);
        vkGetDeviceQueue(device_, transferFamily_, 0, &transferQueue_);

        // The pNext chain above was stack-local; the stored copies must not dangle.
        enabled12_.pNext = nullptr;
        enabled13_.pNext = nullptr;

        Log::Info("[RHI/Vulkan] Using {} (API {}.{}.{}), graphics family {}, compute family {}, transfer family {}{}{}",
                  props_.deviceName, VK_VERSION_MAJOR(props_.apiVersion), VK_VERSION_MINOR(props_.apiVersion),
                  VK_VERSION_PATCH(props_.apiVersion), graphicsFamily_, computeFamily_, transferFamily_,
                  meshShader_ ? ", mesh shaders" : "", validation_ ? ", validation ON" : "");
        return Result::Ok;
    }

    // ================================================================ adapter enumeration
    std::vector<AdapterInfo> VulkanContext::EnumerateAdapters()
    {
        if (volkInitialize() != VK_SUCCESS)
            return {};

        VkApplicationInfo app = {};
        app.sType             = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.apiVersion        = VK_API_VERSION_1_3;
        const auto ext        = SdlInstanceExtensions();

        VkInstanceCreateInfo ci    = {};
        ci.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ci.pApplicationInfo        = &app;
        ci.enabledExtensionCount   = static_cast<uint32_t>(ext.size());
        ci.ppEnabledExtensionNames = ext.data();

        VkInstance inst = VK_NULL_HANDLE;
        if (vkCreateInstance(&ci, nullptr, &inst) != VK_SUCCESS)
            return {};
        volkLoadInstanceOnly(inst);

        uint32_t n = 0;
        vkEnumeratePhysicalDevices(inst, &n, nullptr);
        std::vector<VkPhysicalDevice> devices(n);
        vkEnumeratePhysicalDevices(inst, &n, devices.data());

        std::vector<AdapterInfo> out;
        for (uint32_t i = 0; i < n; ++i)
        {
            AdapterInfo a  = MakeAdapterInfo(devices[i], i);
            a.nativeHandle = nullptr; // the throwaway instance is destroyed below
            out.push_back(std::move(a));
        }
        vkDestroyInstance(inst, nullptr);
        return out;
    }

} // namespace Amaranth::RHI::Vulkan
