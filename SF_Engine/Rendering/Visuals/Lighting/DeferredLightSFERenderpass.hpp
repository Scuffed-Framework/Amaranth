#pragma once

#include <memory>

#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/FrameGraph/GraphBindGroup.hpp>
#include <Rendering/RHI/Pipelines/RhiRenderPipeline.hpp>

#include "LightManager.hpp"

namespace SF::Engine
{
    /**
     * @brief Fullscreen deferred lighting pass: reads the GBuffer, creates the "hdr" colour target.
     *
     * Descriptor layout (set 0, as SPIR-V reflection sees it):
     *   bind 0  UBO   GpuFrameData
     *   bind 1  SSBO  GpuLight[]
     *   bind 2  SSBO  GpuClusterLightList[]
     *   bind 3  SSBO  uint lightIndices[]
     *   bind 4  Texture2D gbufAlbedo
     *   bind 5  Texture2D gbufNormal
     *   bind 6  Texture2D gbufPBR
     *   bind 7  Texture2D gbufDepth
     *   bind 8  Sampler (linear repeat)
     *
     * The GBuffer bindings are graph-tracked: they are rewritten automatically when the images are reallocated.
     */
    class DeferredLightSFERenderpass : public RenderPass
    {
    public:
        explicit DeferredLightSFERenderpass(LightManager &lightManager);
        ~DeferredLightSFERenderpass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        [[nodiscard]] ResourceHandle Hdr() const { return hdr_; }

    private:
        LightManager &lm_;
        ResourceHandle hdr_ = kInvalidResource;

        std::unique_ptr<RhiRenderPipeline> pipeline_;
        std::unique_ptr<GraphBindGroup> bindings_;
    };
} // namespace SF::Engine
