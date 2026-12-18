#pragma once
#include <cstdint>
#include <expected>

namespace Amaranth::RHI
{
    enum class Result : int32_t
    {
        Ok = 0,

        // Init / device
        BackendUnavailable,
        NoSuitableAdapter,
        MissingRequiredFeature,
        MissingRequiredExtension,
        DeviceLost,
        OutOfHostMemory,
        OutOfDeviceMemory,

        // Validation (caught before hitting the driver)
        InvalidDescription,
        InvalidHandle, // stale generation / null / wrong pool
        InvalidState,  // bad resource state / layout for the operation
        UnsupportedFormat,
        UnsupportedFeature, // capability-gated feature used while disabled

        // Shaders / pipelines
        ShaderCreationFailed,
        PipelineCreationFailed,
        PipelineIncompatible, // shader reflection vs. layout / vertex input mismatch

        // Swapchain
        SwapchainOutOfDate, // recreate; not fatal
        SwapchainSurfaceLost,

        // Sync
        Timeout,
        NotReady,

        Unknown
    };

    [[nodiscard]] constexpr bool Succeeded(Result r) { return r == Result::Ok; }
    [[nodiscard]] constexpr bool Failed(Result r) { return r != Result::Ok; }
    [[nodiscard]] const char *ToString(Result r);

    // Creation paths return Expected<T>; no exceptions on the hot path.
    template<typename T>
    using Expected = std::expected<T, Result>;

} // namespace Amaranth::RHI
