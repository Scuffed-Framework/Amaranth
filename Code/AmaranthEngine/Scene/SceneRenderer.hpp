#pragma once
#include <Assets/Materials/MaterialAsset.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/Renderer.hpp>
#include <Rendering/Visuals/HiZ/HiZSFERenderpass.hpp>
#include <Rendering/Visuals/Lighting/ClusterCullSFERenderpass.hpp>
#include <Rendering/Visuals/Lighting/GBufferPass.hpp>
#include <Rendering/Visuals/Mesh/Mesh.hpp>
#include <Rendering/Visuals/Mesh/MeshFactory.hpp>
#include <Rendering/Visuals/ReflectionProbe/ReflectionProbeSFERenderpass.hpp>
#include <Rendering/Visuals/SSR/SSRSFERenderpass.hpp>
#include <Rendering/Visuals/Sky/AtmosphereController.hpp>
#include <Rendering/Visuals/Sky/Clouds/CloudSFERenderpass.hpp>
#include <Rendering/Visuals/Lighting/LitMeshSFERenderpass.hpp>

#include <deque>

namespace Amaranth
{
    class Scene;

    struct SceneRendererConfig
    {
        bool enableAtmosphere                       = false;
        AtmosphereParams atmosphereParams /*Earth*/ = []
        {
            AtmosphereParams ap;
            ap.bottomRadius     = 6371000.0f;
            ap.topRadius        = 6471000.0f;
            ap.sunIntensity     = 40.0f;
            ap.renderUnitRadius = 6371000.0f;
            return ap;
        }();
    };

    /**
     * @brief The scene's frame: declares the passes of a deferred frame in the renderer's frame graph, and
     * RenderScene() feeds them each frame.
     *
     * Declaration order (the graph orders passes that touch the same image by it):
     *
     *   ClusterCull                              compute, light culling
     *   GBuffer                                  creates gbuf_{depth,albedo,normal,pbr}
     *   DeferredLight                            creates hdr
     *   Atmosphere/AtmosphereComposite/Clouds/CloudBlit   per planet, onto hdr
     *   HiZ -> ReflectionProbe -> SSR -> SSRComposite     reflections, onto hdr
     *   HdrCopy                                  hdr -> hdr_copy (transparents refract the opaque scene)
     *   ForwardTransparent                       onto hdr
     *   (init-registry hooks)                    may add passes that draw onto hdr
     *   Composite                                hdr -> backbuffer
     *   ImGui                                    over the backbuffer
     *
     * The atmosphere LUTs live outside the graph (AtmoLUTs) and are imported as "skyview_lut", "aerial_color",
     * "aerial_trans" and "aerial_range".
     */
    class SceneRenderer : public Renderer
    {
    public:
        explicit SceneRenderer(const SceneRendererConfig &cfg = {}) : config_(cfg) {}

        // Passes hold references into lightManager_, so they go first.
        ~SceneRenderer() override { ClearPasses(); }

        /// Declares the frame. Runs once, from RenderSystem, after the backbuffer format and view extent are known.
        void Start() override;

        void Update() override {} // Heavy per-frame work is driven by RenderScene()

        // Renders one frame for the given scene: camera update, lighting upload,
        // mesh submission, atmosphere/cloud frame data. Replaces Scene::Render().
        void RenderScene(Scene *scene);

        /// The lit scene colour ("hdr", before the composite). Empty before Start().
        /// Transient: it only holds the frame while the graph executes, so use it from a graph pass.
        [[nodiscard]] GraphImage GetHdrImage() const;

        /// The opaque depth ("gbuf_depth"). Same caveat as GetHdrImage().
        [[nodiscard]] GraphImage GetDepthImage() const;

        // Accessors
        LightManager *GetLightManager() const { return lightManager_.get(); }
        GBufferPass *GetGBuffer() const { return gbuffer_; }
        SSRSFERenderpass *GetSSR() const { return ssr_; }
        AtmosphereController *GetAtmosphereController() const { return atmoController.get(); }
        ClusterCullSFERenderpass *GetClusterCull() const { return clusterCull_; }

        std::unique_ptr<AtmosphereController> atmoController;

    private:
        SceneRendererConfig config_;
        AtmosphereData earthData{.params = config_.atmosphereParams, .ubo = {}};

        std::unique_ptr<LightManager> lightManager_;

        // Owned by the Renderer (AddPass); raw pointers because RenderScene feeds them every frame.
        // TODO: let's not do this, please and thank you
        GBufferPass *gbuffer_                  = nullptr;
        SSRSFERenderpass *ssr_                 = nullptr;
        HiZSFERenderpass *hiz_                 = nullptr;
        ReflectionProbeSFERenderpass *probe_   = nullptr;
        ClusterCullSFERenderpass *clusterCull_ = nullptr;

        ResourceHandle hdr_ = kInvalidResource;

        // Materials synthesized this frame for meshes that only carry a MeshMaterial component. The draw list holds
        // references, so they live here (a deque never moves its elements) until the next BeginFrame.
        std::deque<MaterialAsset> frameMaterials_;

        bool uiCallbackSet_   = false;
        uint32_t lastScreenH_ = 600, lastScreenW_ = 800;
    };
} // namespace Amaranth
