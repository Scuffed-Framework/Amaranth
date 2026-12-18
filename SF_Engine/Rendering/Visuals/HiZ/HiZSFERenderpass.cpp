#include "HiZSFERenderpass.hpp"

#include <algorithm>

#include <Rendering/SharedSamplers.hpp>

namespace SF::Engine
{
    void HiZSFERenderpass::Declare(PassBuilder &b)
    {
        depth_ = b.Read(b.Get("gbuf_depth"), ResourceUsage::SampledTexture);

        // R32_SFLOAT: same precision as the 32-bit depth buffer, so no precision lost to the reduction.
        // mipLevels = 0: the graph allocates the full chain for the current size.
        GraphImageDesc desc;
        desc.format    = RHI::ImageFormat::R32Float;
        desc.scale     = 0.5f;
        desc.mipLevels = 0;
        pyramid_       = b.Create(b.NewImage("hiz_pyramid", desc), ResourceUsage::StorageWrite);

        pipeline_ = std::make_unique<ComputePipeline>("Shaders/HiZ/HiZDownsample.shader"_asset);
    }

    void HiZSFERenderpass::EnsureLevelGroups(const FrameGraph &graph, const uint32_t levels)
    {
        for (auto k = static_cast<uint32_t>(levelGroups_.size()); k < levels; ++k)
        {
            auto group = std::make_unique<GraphBindGroup>(*pipeline_, graph);
            if (k == 0)
                group->Sampled(0, depth_);
            else
                group->SampledMip(0, pyramid_, k - 1, RHI::ImageLayout::General);
            group->StorageMip(1, pyramid_, k);
            levelGroups_.push_back(std::move(group));
        }
    }

    void HiZSFERenderpass::Execute(PassContext &ctx)
    {
        const GraphImage pyramid = ctx.Get(pyramid_);
        if (!pyramid)
            return;

        const uint32_t levels = std::min(pyramid.mipLevels, kMaxLevels);
        EnsureLevelGroups(ctx.Graph(), levels);

        RHI::CommandList &cmd = ctx.Cmd();
        pipeline_->Bind(cmd);
        SharedSamplers::Bind(cmd, 1);

        for (uint32_t k = 0; k < levels; ++k)
        {
            levelGroups_[k]->Bind(cmd);

            const UVec3 levelRes{std::max(1u, pyramid.width >> k), std::max(1u, pyramid.height >> k), 1u};
            pipeline_->Dispatch(cmd, levelRes, {8, 8, 1});

            // Level k+1 reads level k (storage write -> sampled read in the same image).
            ctx.StorageBarrier();
        }
    }
} // namespace SF::Engine
