#pragma once

#include <memory>
#include <vector>

#include <Math/Math.hpp>
#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/FrameGraph/GraphBindGroup.hpp>
#include <Rendering/RHI/Pipelines/RhiRenderPipeline.hpp>
#include <Rendering/Visuals/Mesh/Mesh.hpp>

#include "LightManager.hpp"

namespace SF::Engine
{
    // Push constants for ForwardTransparent.shader : 96 bytes
    struct alignas(4) TransparentPushConstants
    {
        Mat4 model;
        Vec4 baseColor           = {1, 1, 1, 1};
        float roughness          = 0.05f;
        float metallic           = 0.0f;
        float ior                = 1.5f; // glass default
        float refractionStrength = 0.02f;
    };
    static_assert(sizeof(TransparentPushConstants) == 96);

    /**
     * @brief Forward pass for transparent objects (glass, water, particles), drawn onto "hdr".
     *
     * Graph inputs:
     *   "hdr_copy"   the lit opaque scene colour (a copy: a pass can't sample the image it renders into)
     *   "gbuf_depth" opaque depth, used as a read-only depth attachment (test, no write) and sampled for soft
     *                particles in the same pass
     * Output: "hdr" (blended onto what is there).
     *
     * Descriptor layout (set 0):
     *   bind 0  UBO   GpuFrameData
     *   bind 1  SSBO  GpuLight[]
     *   bind 2  SSBO  GpuClusterLightList[]
     *   bind 3  SSBO  uint lightIndices[]
     *   bind 4  sampler2D sceneHDR    : lit opaque scene (for refraction)
     *   bind 5  sampler2D sceneDepth  : opaque depth (for soft particles)
     *
     * Blending: premultiplied alpha. Culling: none (glass is double-sided).
     * Queue objects each frame with Submit(); the list is drawn then cleared.
     */
    class ForwardTransparentSFERenderpass : public RenderPass
    {
    public:
        explicit ForwardTransparentSFERenderpass(LightManager &lightManager);
        ~ForwardTransparentSFERenderpass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        void Submit(std::shared_ptr<Mesh> mesh, const TransparentPushConstants &constants);

    private:
        LightManager &lm_;
        std::unique_ptr<RhiRenderPipeline> pipeline_;
        std::unique_ptr<GraphBindGroup> bindings_;

        struct DrawItem
        {
            std::shared_ptr<Mesh> mesh;
            TransparentPushConstants constants;
        };
        std::vector<DrawItem> drawList_;
    };
} // namespace SF::Engine
