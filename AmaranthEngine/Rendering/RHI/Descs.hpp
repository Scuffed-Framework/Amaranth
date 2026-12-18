#pragma once
#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include "Handle.hpp"
#include "Result.hpp"
#include "Types.hpp"

// Descriptions for everything except images/samplers (those live in Types.hpp).
// All descs are plain data and hashable -> immutable pipeline cache keys.

namespace Amaranth::RHI
{
    enum class QueueType : uint8_t
    {
        Graphics,
        Compute,
        Transfer,
        Count
    };

    enum class ShaderStage : uint16_t
    {
        None         = 0,
        Vertex       = 1 << 0,
        TessControl  = 1 << 1,
        TessEval     = 1 << 2,
        Geometry     = 1 << 3,
        Fragment     = 1 << 4,
        Compute      = 1 << 5,
        Task         = 1 << 6,
        Mesh         = 1 << 7,
        RayGen       = 1 << 8,
        AnyHit       = 1 << 9,
        ClosestHit   = 1 << 10,
        Miss         = 1 << 11,
        Intersection = 1 << 12,
        Callable     = 1 << 13,
        AllGraphics  = Vertex | TessControl | TessEval | Geometry | Fragment,
        All          = 0x3FFF,
    };
    template<>
    struct EnableFlags<ShaderStage> : std::true_type
    {
    };

    // ---------------------------------------------------------------- Buffers
    struct BufferDesc
    {
        uint64_t size           = 0;
        BufferUsageFlags usage  = BufferUsageFlags::None;
        MemoryUsage memory      = MemoryUsage::DeviceLocal;
        bool persistentlyMapped = false; // honoured for Upload/Readback/Dynamic
        const char *debugName   = nullptr;
    };

    // ---------------------------------------------------------------- Shaders
    // Input is already-compiled bytecode (SPIR-V or DXIL). Compilation lives in the Slang pipeline,
    // never in the RHI.
    struct ShaderDesc
    {
        ShaderStage stage = ShaderStage::None;
        std::span<const std::byte> bytecode;
        std::string_view entryPoint = "main";
        const char *debugName       = nullptr;
    };

    // ---------------------------------------------------------------- Bindings
    enum class DescriptorType : uint8_t
    {
        Sampler,
        CombinedImageSampler, // Vulkan only; D3D12 emulates as SRV+Sampler pair
        SampledImage,
        StorageImage,
        UniformBuffer,
        StorageBuffer,
        UniformBufferDynamic,
        StorageBufferDynamic,
        InputAttachment,
        AccelerationStructure,
        UniformTexelBuffer,
        StorageTexelBuffer
    };

    enum class BindingFlags : uint8_t
    {
        None            = 0,
        PartiallyBound  = 1 << 0, // descriptor indexing
        UpdateAfterBind = 1 << 1,
        VariableCount   = 1 << 2, // unbounded array; last binding only
    };
    template<>
    struct EnableFlags<BindingFlags> : std::true_type
    {
    };

    struct BindLayoutEntry
    {
        uint32_t binding    = 0;
        DescriptorType type = DescriptorType::UniformBuffer;
        uint32_t count      = 1; // upper bound when VariableCount
        ShaderStage stages  = ShaderStage::All;
        BindingFlags flags  = BindingFlags::None;
    };

    struct BindLayoutDesc
    {
        std::span<const BindLayoutEntry> entries;
        const char *debugName = nullptr;
    };

    struct PushConstantRange
    {
        ShaderStage stages = ShaderStage::All;
        uint32_t offset    = 0;
        uint32_t size      = 0;
    };

    // One write into a bind group. Exactly one resource field is meaningful per type.
    struct BindGroupEntry
    {
        uint32_t binding      = 0;
        uint32_t arrayElement = 0;
        DescriptorType type   = DescriptorType::UniformBuffer;
        RhiBuffer buffer{};
        uint64_t offset = 0, range = ~0ull;
        RhiImageView view{};
        RhiSampler sampler{};
        ImageLayout layout = ImageLayout::ShaderReadOnly;
    };

    struct BindGroupDesc
    {
        RhiBindLayout layout{};
        std::span<const BindGroupEntry> entries;
        const char *debugName = nullptr;
    };

    // ---------------------------------------------------------------- Pipeline state
    enum class PrimitiveTopology : uint8_t
    {
        PointList,
        LineList,
        LineStrip,
        TriangleList,
        TriangleStrip,
        PatchList // tessellation
    };
    enum class PolygonMode : uint8_t
    {
        Fill,
        Line,
        Point
    };
    enum class CullMode : uint8_t
    {
        None,
        Front,
        Back
    };
    enum class FrontFace : uint8_t
    {
        CounterClockwise,
        Clockwise
    };
    enum class StencilOp : uint8_t
    {
        Keep,
        Zero,
        Replace,
        IncrementClamp,
        DecrementClamp,
        Invert,
        IncrementWrap,
        DecrementWrap
    };
    enum class BlendFactor : uint8_t
    {
        Zero,
        One,
        SrcColor,
        OneMinusSrcColor,
        DstColor,
        OneMinusDstColor,
        SrcAlpha,
        OneMinusSrcAlpha,
        DstAlpha,
        OneMinusDstAlpha,
        ConstantColor,
        OneMinusConstantColor
    };
    enum class BlendOp : uint8_t
    {
        Add,
        Subtract,
        ReverseSubtract,
        Min,
        Max
    };
    enum class ColorWriteMask : uint8_t
    {
        None = 0,
        R    = 1,
        G    = 2,
        B    = 4,
        A    = 8,
        All  = 15
    };
    template<>
    struct EnableFlags<ColorWriteMask> : std::true_type
    {
    };

    enum class VertexFormat : uint8_t
    {
        Float,
        Float2,
        Float3,
        Float4,
        UInt,
        UInt2,
        UInt3,
        UInt4,
        SInt,
        SInt2,
        SInt3,
        SInt4,
        UByte4Norm,
        UByte4,
        Half2,
        Half4
    };
    enum class VertexInputRate : uint8_t
    {
        PerVertex,
        PerInstance
    };

    struct VertexBinding
    {
        uint32_t binding     = 0;
        uint32_t stride      = 0;
        VertexInputRate rate = VertexInputRate::PerVertex;
    };
    struct VertexAttribute
    {
        uint32_t location   = 0;
        uint32_t binding    = 0;
        VertexFormat format = VertexFormat::Float3;
        uint32_t offset     = 0;
    };

    struct RasterState
    {
        PolygonMode polygonMode = PolygonMode::Fill;
        CullMode cullMode       = CullMode::Back;
        FrontFace frontFace     = FrontFace::CounterClockwise;
        bool depthClamp         = false;
        bool depthBias          = false;
        float depthBiasConstant = 0.f, depthBiasSlope = 0.f, depthBiasClamp = 0.f;
        float lineWidth   = 1.f;
        bool conservative = false; // capability-gated
    };

    struct StencilFace
    {
        StencilOp fail = StencilOp::Keep, pass = StencilOp::Keep, depthFail = StencilOp::Keep;
        CompareOp compare = CompareOp::Always;
    };
    struct DepthStencilState
    {
        bool depthTest = false, depthWrite = false;
        CompareOp depthCompare = CompareOp::Less; // flip to Greater for reverse-Z at call site
        bool stencilTest       = false;
        StencilFace front{}, back{};
        uint8_t stencilReadMask = 0xFF, stencilWriteMask = 0xFF;
    };

    struct BlendAttachment
    {
        bool enable          = false;
        BlendFactor srcColor = BlendFactor::One, dstColor = BlendFactor::Zero;
        BlendOp colorOp      = BlendOp::Add;
        BlendFactor srcAlpha = BlendFactor::One, dstAlpha = BlendFactor::Zero;
        BlendOp alphaOp          = BlendOp::Add;
        ColorWriteMask writeMask = ColorWriteMask::All;
    };

    inline constexpr uint32_t kMaxColorAttachments = 8;
    inline constexpr uint32_t kMaxBindLayouts      = 8;

    // Dynamic rendering: pipelines declare attachment formats, not render passes.
    struct RenderingFormats
    {
        std::array<ImageFormat, kMaxColorAttachments> color{};
        uint32_t colorCount      = 0;
        ImageFormat depthStencil = ImageFormat::Undefined;
        uint32_t samples         = 1;
    };

    struct PipelineLayoutDesc
    {
        std::array<RhiBindLayout, kMaxBindLayouts> sets{};
        uint32_t setCount = 0;
        PushConstantRange pushConstants{};
    };

    struct GraphicsPipelineDesc
    {
        // Slots: any subset of Vertex/TessControl/TessEval/Geometry/Fragment, or Task/Mesh/Fragment.
        std::array<RhiShader, 6> shaders{};
        uint32_t shaderCount = 0;

        PipelineLayoutDesc layout{};

        std::span<const VertexBinding> vertexBindings;
        std::span<const VertexAttribute> vertexAttributes;

        PrimitiveTopology topology  = PrimitiveTopology::TriangleList;
        uint32_t patchControlPoints = 0; // required when topology == PatchList

        RasterState raster{};
        DepthStencilState depthStencil{};
        std::array<BlendAttachment, kMaxColorAttachments> blend{};
        RenderingFormats formats{};

        const char *debugName = nullptr;
    };

    struct ComputePipelineDesc
    {
        RhiShader shader{};
        PipelineLayoutDesc layout{};
        const char *debugName = nullptr;
    };

    // ---------------------------------------------------------------- Swapchain
    enum class PresentMode : uint8_t
    {
        Immediate,
        VSync,
        Mailbox,
        VSyncRelaxed
    };

    struct SwapchainDesc
    {
        void *nativeWindow  = nullptr; // HWND / GLFWwindow* / etc; backend interprets via platform layer
        void *nativeDisplay = nullptr;
        uint32_t width = 0, height = 0;
        uint32_t imageCount = 3;
        ImageFormat format  = ImageFormat::BGRA8Unorm;
        PresentMode present = PresentMode::VSync;
        bool hdr            = false; // honoured only if the surface reports HDR support
        RhiSwapchain oldSwapchain{};
    };

    struct SwapchainImage
    {
        RhiImage image{};
        RhiImageView view{};
        uint32_t index = 0;
    };

    // ---------------------------------------------------------------- Queries
    enum class QueryType : uint8_t
    {
        Timestamp,
        Occlusion,
        PipelineStatistics
    };
    struct QueryPoolDesc
    {
        QueryType type = QueryType::Timestamp;
        uint32_t count = 0;
    };

} // namespace Amaranth::RHI
