#pragma once

#include <Gui/ImGui/UIRegistry.hpp>
#include <Math/Math.hpp>
#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/FrameGraph/GraphBindGroup.hpp>
#include <Rendering/RHI/Memory/UniformBuffer.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>
#include <Rendering/RHI/Pipelines/RhiRenderPipeline.hpp>

#include <cstdint>
#include <memory>

namespace SF::Engine
{
    static constexpr uint32_t kSSRCameraBind = 31;

    struct alignas(16) SSRParams
    {
        Vec2 screenSize;
        Vec2 invScreenSize;

        int32_t maxSteps;
        float thickness;
        float strideScale;
        int32_t frameIndex;

        float maxRoughness;
        float intensity;
        float temporalBlendMin;
        float temporalBlendMax;

        float spatialRadiusPx;
        float varianceClampGamma;
        int32_t debugView;
        int32_t binarySearchSteps;

        Vec3 ambientSkyColor;
        float ambientIntensity;

        Vec3 ambientGroundColor;
        float edgeFadeStart;

        int32_t bTemporalEnabled;
        int32_t bSpatialEnabled;
        int32_t bProbeFallbackEnabled;
        float depthBufferThicknessBias;
    };

    static_assert(sizeof(SSRParams) == 112, "SSRParams size mismatch - check cpu/gpu side");
    static_assert(sizeof(SSRParams) % 16 == 0, "SSRParams must satisfy std140 alignment");

    // Debug view modes; must match SSR_DEBUG_* in Shaders/SSR/SSRCommon.si.
    enum class SSRDebugView : int32_t
    {
        None       = 0,
        RayDir     = 1,
        TraceRaw   = 2,
        Temporal   = 3,
        Spatial    = 4,
        Confidence = 5,
        HitMask    = 6, // Trace: R = validated hit, G = confidence (black = all rays missed)
        HiZ        = 7, // Hi-Z pyramid viewer; level = binarySearchSteps (0 = depth buffer)
    };

    /**
     * @brief Probed Stochastic Screen-Space Reflections, compute half.
     *
     * RayGen -> Trace (+ probe fallback on miss) -> TemporalAccumulate -> SpatialFilter, all in one graph pass.
     * Its result ("ssr_filtered") is blended into "hdr" by SSRCompositePass.
     *
     * Graph inputs (by name): "gbuf_depth", "gbuf_normal", "gbuf_pbr", "hdr" (this frame's lit scene colour),
     * "hiz_pyramid" (HiZSFERenderpass), "reflection_probe" (ReflectionProbeSFERenderpass).
     *
     * Graph images it creates:
     *   transient  ssr_ray_dir, ssr_ray_data, ssr_trace_color, ssr_trace_hit, ssr_filtered   (RGBA16F, view-sized)
     *   persistent ssr_accum_color_{0,1}, ssr_accum_moments_{0,1}  (ping-pong history; zeroed whenever reallocated)
     *
     * Inside the pass every one of those is in the General layout (storage write, sampled read), with a storage
     * barrier between dependent dispatches; the graph transitions them for the composite afterwards. History is
     * just "the other parity's accumulation image", and a resize needs no special handling: reallocated history comes
     * back zeroed, which the temporal shader treats as "no history".
     *
     * Reading "hdr" this frame (after lighting, sky and clouds) rather than last frame's means the reflected scene
     * colour no longer lags by a frame.
     */
    class SSRSFERenderpass : public RenderPass
    {
    public:
        SSRSFERenderpass();
        ~SSRSFERenderpass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        void DrawImGuiPanel();

        [[nodiscard]] UniformBuffer &GetParamsBuffer() const { return *ssrUBO_; }

        static bool isWindowOpen;

        // --- Stage toggles : each corresponds to a box in the architecture
        // diagram and can be flipped independently for debugging. ---
        bool enabled              = true;
        bool temporalEnabled      = true;
        bool spatialEnabled       = true;
        bool probeFallbackEnabled = true;

        // --- Tunables (mirrors SSRParams; kept here as the ImGui-editable
        // source of truth, written into ssrUBO_ every frame in Execute). ---
        int maxSteps                   = 64;   // max Hi-Z traversal iterations
        float thickness                = 0.1f; // world-space distance over which hit confidence fades to 0
        float strideScale              = 1.0f;
        float maxRoughness             = 0.85f;
        float intensity                = 1.0f;
        float temporalBlendMin         = 0.03f;
        float temporalBlendMax         = 1.0f;
        float spatialRadiusPx          = 8.0f;
        float varianceClampGamma       = 4.0f;
        int binarySearchSteps          = 6;
        float edgeFadeStart            = 0.1f;
        float depthBufferThicknessBias = 0.02f;
        Vec3 ambientSkyColor           = {0.45f, 0.6f, 0.9f};
        Vec3 ambientGroundColor        = {0.2f, 0.18f, 0.15f};
        float ambientIntensity         = 0.6f;
        SSRDebugView debugView         = SSRDebugView::None;

    private:
        void UpdateUBO(UVec2 resolution);

        std::unique_ptr<UniformBuffer> ssrUBO_;

        std::unique_ptr<ComputePipeline> rayGenPipeline_;
        std::unique_ptr<ComputePipeline> tracePipeline_;
        std::unique_ptr<ComputePipeline> temporalPipeline_;
        std::unique_ptr<ComputePipeline> spatialPipeline_;

        // One set per dispatch; temporal/spatial have one per history parity (cur = parity, history = 1 - parity).
        std::unique_ptr<GraphBindGroup> rayGenSet_;
        std::unique_ptr<GraphBindGroup> traceSet_;
        std::unique_ptr<GraphBindGroup> temporalSet_[2];
        std::unique_ptr<GraphBindGroup> spatialSet_[2];

        ResourceHandle hdr_ = kInvalidResource;

        uint32_t parity_       = 0; // which accumulation image this frame writes
        uint32_t frameCounter_ = 0;

        std::size_t uiHandle_ = 0;
    };

    /**
     * @brief Graphics half of SSR: a fullscreen triangle that blends the denoised reflection ("ssr_filtered") into
     * "hdr". Separate from the compute pass because it renders to an attachment.
     *
     * Reads (by name): "ssr_filtered", "ssr_ray_dir", "ssr_trace_color", "ssr_trace_hit", "hiz_pyramid" (debug view),
     * "gbuf_depth", "gbuf_normal", "gbuf_albedo", "gbuf_pbr". Writes "hdr".
     */
    class SSRCompositePass : public RenderPass
    {
    public:
        explicit SSRCompositePass(SSRSFERenderpass &ssr);
        ~SSRCompositePass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

    private:
        SSRSFERenderpass &ssr_;
        std::unique_ptr<RhiRenderPipeline> pipeline_;
        std::unique_ptr<GraphBindGroup> bindings_;
    };
} // namespace SF::Engine
