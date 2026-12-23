
#pragma once
#include <compare>
#include <cstdint>

namespace Amaranth::RHI
{
    template<typename Tag>
    struct Handle
    {
        uint32_t index      = 0; // 0 = null
        uint32_t generation = 0;

        constexpr explicit operator bool() const { return index != 0; }
        constexpr auto operator<=>(const Handle &) const = default;
    };

    struct ImageTag;
    struct ImageViewTag;
    struct SamplerTag;
    struct BufferTag;
    struct ShaderTag;
    struct PipelineTag;
    struct BindGroupTag;
    struct BindLayoutTag;
    struct FenceTag;
    struct SwapchainTag;
    struct QueryPoolTag;


    using RhiImage      = Handle<ImageTag>;
    using RhiImageView  = Handle<ImageViewTag>;
    using RhiSampler    = Handle<SamplerTag>;
    using RhiBuffer     = Handle<BufferTag>;
    using RhiShader     = Handle<ShaderTag>;
    using RhiPipeline   = Handle<PipelineTag>;
    using RhiBindGroup  = Handle<BindGroupTag>;
    using RhiBindLayout = Handle<BindLayoutTag>;
    using RhiFence      = Handle<FenceTag>;
    using RhiSwapchain  = Handle<SwapchainTag>;
    using RhiQueryPool  = Handle<QueryPoolTag>;

    // Opaque; backend decides contents (VmaAllocation / D3D12MA::Allocation).
    struct GpuAllocation
    {
        uint64_t opaque = 0;
    };

} // namespace Amaranth::RHI
