#include <atomic>
#include <cassert>

#include <Rendering/RHI/Device.hpp>

#include <Engine/Log/Log.hpp>

#include "Vulkan/VulkanContext.hpp"
#include "Vulkan/VulkanDevice.hpp"

namespace Amaranth::RHI
{
    const char *ToString(Result r)
    {
        switch (r)
        {
            case Result::Ok:
                return "Ok";
            case Result::BackendUnavailable:
                return "BackendUnavailable";
            case Result::NoSuitableAdapter:
                return "NoSuitableAdapter";
            case Result::MissingRequiredFeature:
                return "MissingRequiredFeature";
            case Result::MissingRequiredExtension:
                return "MissingRequiredExtension";
            case Result::DeviceLost:
                return "DeviceLost";
            case Result::OutOfHostMemory:
                return "OutOfHostMemory";
            case Result::OutOfDeviceMemory:
                return "OutOfDeviceMemory";
            case Result::InvalidDescription:
                return "InvalidDescription";
            case Result::InvalidHandle:
                return "InvalidHandle";
            case Result::InvalidState:
                return "InvalidState";
            case Result::UnsupportedFormat:
                return "UnsupportedFormat";
            case Result::UnsupportedFeature:
                return "UnsupportedFeature";
            case Result::ShaderCreationFailed:
                return "ShaderCreationFailed";
            case Result::PipelineCreationFailed:
                return "PipelineCreationFailed";
            case Result::PipelineIncompatible:
                return "PipelineIncompatible";
            case Result::SwapchainOutOfDate:
                return "SwapchainOutOfDate";
            case Result::SwapchainSurfaceLost:
                return "SwapchainSurfaceLost";
            case Result::Timeout:
                return "Timeout";
            case Result::NotReady:
                return "NotReady";
            case Result::Unknown:
                return "Unknown";
        }
        return "Invalid";
    }

    bool IsBackendAvailable(Backend backend)
    {
        switch (backend)
        {
            case Backend::Vulkan:
                return true;
            case Backend::D3D12:
                return false; // Phase 4
        }
        return false;
    }

    std::vector<AdapterInfo> EnumerateAdapters(Backend backend)
    {
        switch (backend)
        {
            case Backend::Vulkan:
                return Vulkan::VulkanContext::EnumerateAdapters();
            case Backend::D3D12:
                return {}; // Phase 4
        }
        return {};
    }

    Expected<std::unique_ptr<Device>> CreateDevice(const DeviceDesc &desc)
    {
        switch (desc.backend)
        {
            case Backend::Vulkan:
            {
                auto dev = Vulkan::VulkanDevice::Create(desc);
                if (!dev)
                    return std::unexpected(dev.error());
                return std::unique_ptr<Device>(std::move(*dev));
            }
            case Backend::D3D12:
                Log::Error("[RHI] D3D12 backend is not implemented yet");
                return std::unexpected(Result::BackendUnavailable);
        }
        return std::unexpected(Result::BackendUnavailable);
    }

    namespace
    {
        std::atomic<Device *> g_mainDevice{nullptr};
    }

    void SetMainDevice(Device *device) { g_mainDevice.store(device, std::memory_order_release); }

    bool HasMainDevice() { return g_mainDevice.load(std::memory_order_acquire) != nullptr; }

    Device &MainDevice()
    {
        Device *d = g_mainDevice.load(std::memory_order_acquire);
        assert(d && "RHI::SetMainDevice() has not been called");
        return *d;
    }

} // namespace Amaranth::RHI
