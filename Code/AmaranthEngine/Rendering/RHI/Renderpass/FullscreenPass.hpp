#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/FrameGraph/GraphBindGroup.hpp>
#include <Rendering/RHI/Pipelines/RhiRenderPipeline.hpp>

namespace Amaranth
{
    // TODO: RENAME
    /**
     * @brief Fullscreen-triangle blit of a graph image onto the backbuffer.
     *
     * Reads the graph image `sourceImage` (by name, resolved at declare time, so it must already exist when the pass
     * is added) and draws it over the whole backbuffer with `shaderPath` (default: Shaders/CompositeSampler.shader).
     * No vertex input, no depth, no blending: the shader owns every pixel it writes.
     *
     * Shader contract: binding 1 = combined image sampler (source), nothing else.
     *
     *   renderer.AddPass<FullscreenPass>("Composite", "hdr");
     */
    class FullscreenPass : public RenderPass
    {
    public:
        explicit FullscreenPass(std::string sourceImage          = "scene",
                                std::filesystem::path shaderPath = "Shaders/CompositeSampler.shader");
        ~FullscreenPass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

    private:
        std::string sourceImage_;
        std::filesystem::path shaderPath_;

        std::unique_ptr<RhiRenderPipeline> pipeline_;
        std::unique_ptr<GraphBindGroup> bindings_;
    };
} // namespace Amaranth
