#pragma once
#ifndef VK_NO_PROTOTYPES
    #define VK_NO_PROTOTYPES
#endif
#include <volk.h>

#ifdef None
    #undef None
#endif

#include <memory>
#include <string>
#include <vector>

#include <Rendering/RHI/Device.hpp>

namespace Amaranth::RHI::Vulkan
{
    /**
     * Owns VkInstance, the chosen VkPhysicalDevice and the VkDevice, plus everything queried about them.
     *
     * This replaces the engine's old Instance / PhysicalDevice / LogicalDevice trio, which depended on RenderSystem,
     * WindowManager and Engine singletons and ignored the DeviceDesc. It lives entirely inside the Vulkan backend:
     * nothing outside Rendering/RHI/Vulkan/ should include it.
     *
     * Baseline (adapter is rejected without these): Vulkan 1.3 dynamicRendering + synchronization2 +
     * timelineSemaphore. Everything else is enabled if present and reported through DeviceFeatures.
     */
    class VulkanContext
    {
    public:
        static Expected<std::unique_ptr<VulkanContext>> Create(const DeviceDesc &desc);
        /// Lists every adapter with Vulkan support (builds a throwaway instance). Indices match
        /// DeviceDesc::adapterIndex.
        static std::vector<AdapterInfo> EnumerateAdapters();

        ~VulkanContext();
        VulkanContext(const VulkanContext &)            = delete;
        VulkanContext &operator=(const VulkanContext &) = delete;

        [[nodiscard]] VkInstance GetInstance() const { return instance_; }
        [[nodiscard]] VkPhysicalDevice GetPhysicalDevice() const { return physical_; }
        [[nodiscard]] VkDevice GetLogicalDevice() const { return device_; }

        [[nodiscard]] const VkPhysicalDeviceProperties &GetProperties() const { return props_; }
        [[nodiscard]] const VkPhysicalDeviceMemoryProperties &GetMemoryProperties() const { return memProps_; }
        [[nodiscard]] const VkPhysicalDeviceDescriptorIndexingProperties &GetDescriptorIndexingProperties() const
        {
            return indexingProps_;
        }

        // ENABLED features (what the device was actually created with), not merely supported ones.
        [[nodiscard]] const VkPhysicalDeviceFeatures &GetEnabledFeatures() const { return enabled10_; }
        [[nodiscard]] const VkPhysicalDeviceVulkan12Features &GetVulkan12Features() const { return enabled12_; }
        [[nodiscard]] const VkPhysicalDeviceVulkan13Features &GetVulkan13Features() const { return enabled13_; }
        [[nodiscard]] bool MeshShaderEnabled() const { return meshShader_; }
        [[nodiscard]] bool MemoryBudgetEnabled() const { return memoryBudget_; }
        [[nodiscard]] bool DebugUtilsEnabled() const { return debugUtils_; }
        [[nodiscard]] bool ValidationEnabled() const { return validation_; }

        [[nodiscard]] VkQueue GetGraphicsQueue() const { return graphicsQueue_; }
        [[nodiscard]] VkQueue GetPresentQueue() const { return presentQueue_; }
        [[nodiscard]] VkQueue GetComputeQueue() const { return computeQueue_; }
        [[nodiscard]] VkQueue GetTransferQueue() const { return transferQueue_; }
        [[nodiscard]] uint32_t GetGraphicsFamily() const { return graphicsFamily_; }
        [[nodiscard]] uint32_t GetPresentFamily() const { return presentFamily_; }
        [[nodiscard]] uint32_t GetComputeFamily() const { return computeFamily_; }
        [[nodiscard]] uint32_t GetTransferFamily() const { return transferFamily_; }

    private:
        VulkanContext() = default;
        Result CreateInstance(const DeviceDesc &desc);
        Result SelectPhysicalDevice(const DeviceDesc &desc);
        Result CreateDevice();
        void FindQueueFamilies();

        VkInstance instance_                = VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
        VkPhysicalDevice physical_          = VK_NULL_HANDLE;
        VkDevice device_                    = VK_NULL_HANDLE;

        VkPhysicalDeviceProperties props_                           = {};
        VkPhysicalDeviceMemoryProperties memProps_                  = {};
        VkPhysicalDeviceDescriptorIndexingProperties indexingProps_ = {};
        VkPhysicalDeviceFeatures enabled10_                         = {};
        VkPhysicalDeviceVulkan12Features enabled12_                 = {};
        VkPhysicalDeviceVulkan13Features enabled13_                 = {};

        bool validation_   = false;
        bool debugUtils_   = false;
        bool meshShader_   = false;
        bool memoryBudget_ = false;

        uint32_t graphicsFamily_ = 0, presentFamily_ = 0, computeFamily_ = 0, transferFamily_ = 0;
        VkQueue graphicsQueue_ = VK_NULL_HANDLE, presentQueue_ = VK_NULL_HANDLE, computeQueue_ = VK_NULL_HANDLE,
                transferQueue_ = VK_NULL_HANDLE;
    };

} // namespace Amaranth::RHI::Vulkan
