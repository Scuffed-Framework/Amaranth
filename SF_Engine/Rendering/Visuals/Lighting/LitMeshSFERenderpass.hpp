#pragma once

#include <memory>
#include <string>
#include <vector>

#include <Math/Math.hpp>
#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Pipelines/RhiRenderPipeline.hpp>
#include <Rendering/Visuals/Material/Material.hpp>
#include <Rendering/Visuals/Mesh/Mesh.hpp>
#include <Rendering/Visuals/Mesh/MeshFactory.hpp>

#include "LightManager.hpp"
#include "LightingTypes.hpp"
#include "MaterialSetCache.hpp"

namespace SF::Engine
{
    // Push constant layout matching Lit.shader / GBuffer.shader.
    // Fits in 128 bytes (Vulkan minimum guarantee):
    //   model mat4     = 64 bytes
    //   baseColor vec4 = 16 bytes
    //   4 floats       = 16 bytes
    //   Total          = 96 bytes
    // The normal matrix is derived in the vertex shader via inverse-transpose of the model matrix, avoiding a second
    // mat4 in push constants.
    struct alignas(4) LitPushConstants
    {
        Mat4 model;
        Vec4 baseColor        = {1, 1, 1, 1};
        float roughnessFactor = 1.0f;
        float metallicFactor  = 0.0f;
        float aoFactor        = 1.0f;
        float emissiveFactor  = 0.0f;
    };
    static_assert(sizeof(LitPushConstants) == 96, "LitPushConstants must be 96 bytes");
    static_assert(sizeof(LitPushConstants) <= 128, "LitPushConstants exceeds minimum guaranteed push constant size");

    //  Drawable instance
    struct MeshInstance
    {
        Model &mesh;
        MaterialAsset &material;
        Mat4 transform = Mat4(1.0f);
    };

    /**
     * @brief Forward-lit opaque mesh pass using Lit.shader: the single-pass equivalent of "Lit" in Unity. Evaluates the
     * full clustered light list per fragment and applies Cook-Torrance PBR + ACES tonemap.
     *
     * Renders into an existing colour + depth image of the graph (by name; "hdr" / "gbuf_depth" by default), loading
     * what is there:
     *
     *   renderer.AddPass<LitMeshSFERenderpass>("LitMesh", *lightManager)->Submit(mesh, material, model);
     *
     * Descriptor layout (set 0, matches Lit.shader):
     *   bind 0  UBO   GpuFrameData
     *   bind 1  SSBO  GpuLight[]
     *   bind 2  SSBO  GpuClusterLightList[]
     *   bind 3  SSBO  uint lightIndices[]
     *   bind 4  sampler2D albedoMap    ┐
     *   bind 5  sampler2D normalMap    │ one bind group per distinct material
     *   bind 6  sampler2D pbrMap       │
     *   bind 7  sampler2D emissiveMap  ┘
     */
    class LitMeshSFERenderpass : public RenderPass
    {
    public:
        explicit LitMeshSFERenderpass(LightManager &lightManager, std::string colorTarget = "hdr",
                                      std::string depthTarget = "gbuf_depth");
        ~LitMeshSFERenderpass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        /// Queue a mesh+material+transform for drawing this frame.
        void Submit(Model &, MaterialAsset &material, const Mat4 &transform);
        void Submit(const MeshInstance &instance);

    private:
        LightManager &lm_;
        std::string colorTarget_;
        std::string depthTarget_;

        std::unique_ptr<RhiRenderPipeline> pipeline_;
        std::unique_ptr<MaterialSetCache> materialSets_;

        // Fallback 1x1 textures so shaders never get unbound samplers
        std::shared_ptr<Image2d> fallbackWhite_;
        std::shared_ptr<Image2d> fallbackNormal_;

        std::vector<MeshInstance> drawList_;
    };
} // namespace SF::Engine
