#include "ClusterCullSFERenderpass.hpp"

#include <Rendering/RHI/Descriptors/BindGroupBuilder.hpp>
#include <Rendering/SharedSamplers.hpp>

#include "LightingTypes.hpp"

namespace SF::Engine
{
    ClusterCullSFERenderpass::ClusterCullSFERenderpass(LightManager &lm) : lm_(lm)
    {
        buildPipeline_ = std::make_unique<ComputePipeline>("Shaders/Lighting/ClusterBuild.shader"_asset);
        cullPipeline_  = std::make_unique<ComputePipeline>("Shaders/Lighting/ClusterCull.shader"_asset);

        buildGroup_ = std::make_unique<BindGroup>(*buildPipeline_);
        cullGroup_  = std::make_unique<BindGroup>(*cullPipeline_);

        // ClusterBuild: bind=0 frame UBO, bind=1 cluster SSBO
        BindGroupWriteBuilder(*buildGroup_, *buildPipeline_)
                .Buffer(0, lm_.GetFrameUBO())
                .Buffer(1, lm_.GetClusterSSBO())
                .Build()
                .Apply();

        // ClusterCull: bind=0 frame, bind=1 lights, bind=2 clusters, bind=3 lightLists, bind=4 indices
        BindGroupWriteBuilder(*cullGroup_, *cullPipeline_)
                .Buffer(0, lm_.GetFrameUBO())
                .Buffer(1, lm_.GetLightSSBO())
                .Buffer(2, lm_.GetClusterSSBO())
                .Buffer(3, lm_.GetLightListSSBO())
                .Buffer(4, lm_.GetLightIndexSSBO())
                .Build()
                .Apply();
    }

    void ClusterCullSFERenderpass::Declare(PassBuilder &b)
    {
        // Output lives in buffers the graph doesn't see; keep the pass alive regardless.
        b.SideEffect();
    }

    void ClusterCullSFERenderpass::Execute(PassContext &ctx)
    {
        RHI::CommandList &cmd = ctx.Cmd();

        using S                  = RHI::ResourceState;
        const auto memoryBarrier = [&cmd](const S before, const S after)
        {
            const RHI::MemoryBarrier mb{before, after};
            cmd.Barrier({}, {}, std::span(&mb, 1));
        };

        // Last frame's lighting passes read these buffers in fragment shaders; don't overwrite them underneath.
        memoryBarrier(S::ShaderResource, S::UnorderedAccess);

        // Phase 1: build cluster AABBs (only when dirty: first frame or resize)
        if (clustersDirty_)
        {
            buildPipeline_->Bind(cmd);
            buildGroup_->Bind(cmd);
            cmd.Dispatch(Lighting::CLUSTER_X, Lighting::CLUSTER_Y, Lighting::CLUSTER_Z);
            memoryBarrier(S::UnorderedAccess, S::UnorderedAccess);
            clustersDirty_ = false;
        }

        // Phase 2: cull lights into clusters (every frame)
        cullPipeline_->Bind(cmd);
        cullGroup_->Bind(cmd);
        constexpr uint32_t LOCAL = 64;
        cmd.Dispatch((Lighting::CLUSTER_COUNT + LOCAL - 1) / LOCAL, 1, 1);

        // Compute writes -> fragment (and compute) reads of the light lists
        memoryBarrier(S::UnorderedAccess, S::ShaderResource);
    }
} // namespace SF::Engine
