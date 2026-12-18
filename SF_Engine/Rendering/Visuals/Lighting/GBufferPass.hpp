#pragma once

#include <memory>
#include <vector>

#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Pipelines/RhiRenderPipeline.hpp>
#include <Rendering/Visuals/Mesh/Mesh.hpp>

#include "LightManager.hpp"
#include "MaterialSetCache.hpp"

namespace SF::Engine
{
    /**
     * @brief Geometry pass: creates and fills the GBuffer (deferred pipeline).
     *
     * Graph images it creates (all view-sized, cleared by this pass):
     *   "gbuf_depth"  D32 (or best supported depth format), reverse-Z, cleared to 0
     *   "gbuf_albedo" RGBA8Unorm
     *   "gbuf_normal" RG16Snorm
     *   "gbuf_pbr"    RGBA8Unorm
     *
     * Descriptor layout (set 0, matches GBuffer.shader):
     *   bind 0  UBO     GpuFrameData
     *   bind 1  Texture2D albedoMap
     *   bind 2  Texture2D normalMap
     *   bind 3  Texture2D pbrMap
     *   bind 4  Texture2D emissiveMap
     *   bind 5  Sampler   (linear repeat)
     * Push constants: LitPushConstants (model, material scalars).
     *
     * Each distinct material gets its own bind group (see MaterialSetCache).
     */
    class GBufferPass : public RenderPass
    {
    public:
        explicit GBufferPass(LightManager &lightManager);
        ~GBufferPass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        /// Queue a mesh for rendering this frame.
        void Submit(Model &mesh, MaterialAsset &material, const Mat4 &transform);
        void BeginFrame() { drawList_.clear(); }

        [[nodiscard]] RhiRenderPipeline &GetPipeline() const { return *pipeline_; }

        [[nodiscard]] ResourceHandle Depth() const { return depth_; }
        [[nodiscard]] ResourceHandle Albedo() const { return albedo_; }
        [[nodiscard]] ResourceHandle Normal() const { return normal_; }
        [[nodiscard]] ResourceHandle Pbr() const { return pbr_; }

    private:
        LightManager &lm_;

        ResourceHandle depth_  = kInvalidResource;
        ResourceHandle albedo_ = kInvalidResource;
        ResourceHandle normal_ = kInvalidResource;
        ResourceHandle pbr_    = kInvalidResource;

        std::unique_ptr<RhiRenderPipeline> pipeline_;
        std::unique_ptr<MaterialSetCache> materialSets_;

        std::shared_ptr<Image2d> fallbackWhite_;
        std::shared_ptr<Image2d> fallbackNormal_;

        struct DrawItem
        {
            Model &mesh;
            MaterialAsset &material;
            Mat4 transform;
        };
        std::vector<DrawItem> drawList_;
    };
} // namespace SF::Engine
