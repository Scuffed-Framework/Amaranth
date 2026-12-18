#pragma once

#include <memory>

#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>

#include "LightManager.hpp"

namespace SF::Engine
{
    /**
     * @brief Two-phase compute pass: cluster AABB build + light culling.
     *
     * Phase 1 - ClusterBuild (first frame and after a resize):
     *   CLUSTER_X x CLUSTER_Y x CLUSTER_Z threads, one per cluster. Writes view-space AABBs to clusterSSBO.
     *
     * Phase 2 - ClusterCull (every frame):
     *   64-thread groups x ceil(CLUSTER_COUNT / 64). Tests each light sphere against each cluster AABB and writes
     *   light indices + per-cluster headers into lightIndexSSBO / lightListSSBO.
     *
     * The results live in buffers, which the frame graph does not track yet, so the pass brackets its work with
     * explicit memory barriers (previous frame's fragment reads -> this frame's writes, build -> cull, and
     * compute writes -> fragment reads for the lighting passes). It is marked SideEffect because nothing in the graph
     * "reads" its output.
     */
    class ClusterCullSFERenderpass : public RenderPass
    {
    public:
        explicit ClusterCullSFERenderpass(LightManager &lightManager);
        ~ClusterCullSFERenderpass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        /// Mark clusters as dirty (call after a resize).
        void MarkDirty() { clustersDirty_ = true; }

    private:
        LightManager &lm_;

        std::unique_ptr<ComputePipeline> buildPipeline_;
        std::unique_ptr<ComputePipeline> cullPipeline_;
        std::unique_ptr<BindGroup> buildGroup_;
        std::unique_ptr<BindGroup> cullGroup_;

        bool clustersDirty_ = true;
    };
} // namespace SF::Engine
