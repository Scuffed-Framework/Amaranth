#pragma once

#include <memory>
#include <vector>

#include <Math/Math.hpp>
#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/FrameGraph/GraphBindGroup.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>

namespace SF::Engine
{
    /**
     * @brief Builds a hierarchical-Z (max-reduction) depth pyramid from "gbuf_depth" every frame, for a march
     * (SSR's Trace.shader) to walk with adaptive step sizes instead of fixed screen-space steps.
     *
     * Reversed-Z: near = 1, far -> 0, so max-reduction keeps the CLOSEST depth of each cell.
     *
     * Pure compute. Declares the graph image "hiz_pyramid" (R32Float, half the view size, full mip chain) as storage
     * output; the graph allocates it, transitions it and culls this pass when nothing reads the pyramid.
     *
     * Level indexing offset: this pass's pyramid mip 0 IS "Hi-Z level 1" (half resolution). "Hi-Z level 0" is the real
     * depth buffer, sampled directly - no wasted full-res copy. A consumer wanting level L: L == 0 -> sample
     * gbuf_depth, L >= 1 -> sample the pyramid at mip (L - 1). Level L has resolution max(1, depthRes >> L).
     *
     * One dispatch + barrier per mip level (not a single SPD-style pass): simpler, and the cost is a handful of tiny
     * dispatches. While this pass runs the whole pyramid is in the General layout (storage write + sampled read of
     * the previous mip); afterwards the graph moves it to a sampled layout for its readers.
     */
    class HiZSFERenderpass : public RenderPass
    {
    public:
        HiZSFERenderpass()           = default;
        ~HiZSFERenderpass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        /// The pyramid, for passes that read it.
        [[nodiscard]] ResourceHandle GetPyramid() const { return pyramid_; }

        // 17 would cover a 131072px-wide depth buffer; the pyramid is half-res so 16 is plenty.
        static constexpr uint32_t kMaxLevels = 16;

    private:
        void EnsureLevelGroups(const FrameGraph &graph, uint32_t levels);

        ResourceHandle depth_   = kInvalidResource;
        ResourceHandle pyramid_ = kInvalidResource;

        std::unique_ptr<ComputePipeline> pipeline_;

        // levelGroups_[0]:   binding 0 = gbuf_depth (sampled),        binding 1 = pyramid mip 0 (storage)
        // levelGroups_[k>0]: binding 0 = pyramid mip k-1 (sampled),   binding 1 = pyramid mip k   (storage)
        // Created on demand as the pyramid gains levels (a resize can add some).
        std::vector<std::unique_ptr<GraphBindGroup>> levelGroups_;
    };
} // namespace SF::Engine
