#include "SceneRenderer.hpp"
#include <Assets/Materials/MaterialAsset.hpp>

#include <Gui/ImGui/ImGuiSFERenderpass.hpp>
#include <Gui/ImGui/UIRegistry.hpp>

#include <Rendering/Camera/CameraController.hpp>
#include <Rendering/FrameGraph/FrameGraphImport.hpp>
#include <Rendering/RHI/Renderpass/FullscreenPass.hpp>
#include <Rendering/Visuals/Lighting/DeferredLightSFERenderpass.hpp>
#include <Rendering/Visuals/Lighting/ForwardTransparentSFERenderpass.hpp>
#include <Rendering/Visuals/Sky/Atmosphere/LUT/AtmoLUTs.hpp>

#include <Scene/Scene.hpp>

#include <Math/Transform.hpp>

#include <Platform/Windowing/WindowManager.hpp>

#include <algorithm>
#include <chrono>
#include <functional>
#include <span>

#include <tracy/Tracy.hpp>

namespace Amaranth
{
    namespace
    {
        // The atmosphere LUTs are process-wide images owned by AtmoLUTs, not by the graph. They are looked up on
        // every resolve, so a graph that outlives AtmoLUTs::Shutdown() just sees an empty image.
        template<typename Getter>
        std::function<GraphImage()> ResolveLut(Getter getter)
        {
            return [getter]
            {
                if (!AtmoLUTs::IsInitialized())
                    return GraphImage{};
                const Image *image = getter(AtmoLUTs::Get());
                return image ? ToGraphImage(*image) : GraphImage{};
            };
        }

        // AtmosphereSFERenderpass bakes these every frame (it writes them, so the graph transitions them to
        // storage and back); the reflection probe and the cloud passes read them. They are imported even when there
        // is no atmosphere: the probe reads "skyview_lut" regardless.
        void ImportAtmosphereLuts(FrameGraph &graph)
        {
            graph.ImportImage("skyview_lut", ResolveLut([](const AtmoLUTs &l) -> const Image *
                                                        { return l.GetSkyViewLUT()->GetTexture(); }));
            graph.ImportImage(
                    "aerial_color",
                    ResolveLut([](const AtmoLUTs &l) -> const Image *
                               { return l.GetAerialPerspectiveLUT()->GetAerialPerspectiveColorRGBTransR(); }));
            graph.ImportImage("aerial_trans",
                              ResolveLut([](const AtmoLUTs &l) -> const Image *
                                         { return l.GetAerialPerspectiveLUT()->GetAerialPerspectiveTransGB(); }));
            graph.ImportImage("aerial_range",
                              ResolveLut([](const AtmoLUTs &l) -> const Image *
                                         { return l.GetAerialPerspectiveLUT()->GetAerialPerspectiveRange(); }));
        }
    } // namespace

    void SceneRenderer::Start()
    {
        lightManager_ = std::make_unique<LightManager>();

        FrameGraph &graph = GetFrameGraph();

        // Passes look images up by name when they are added, so everything imported has to exist first.
        ImportAtmosphereLuts(graph);

        // ---- geometry + lighting
        clusterCull_ = AddPass<ClusterCullSFERenderpass>("ClusterCull", *lightManager_);
        gbuffer_     = AddPass<GBufferPass>("GBuffer", *lightManager_);

        auto *deferredLight = AddPass<DeferredLightSFERenderpass>("DeferredLight", *lightManager_);
        hdr_                = deferredLight->Hdr();

        // ---- sky: after DeferredLight (it blends onto lit geometry) and before everything that has to see it in "hdr"
        atmoController = std::make_unique<AtmosphereController>(*this);
        if (config_.enableAtmosphere)
        {
            const Vec3 earthPos = {0.0f, -config_.atmosphereParams.bottomRadius, 0.0f};
            // TODO: load from xml
            atmoController->AddAtmosphere("Earth", earthData, earthPos);
            // Disable clouds cuz broken
            // atmoController->Find("Earth")->clouds->SetEnabled(false);
        }

        // ---- reflections. Each reads the previous one's images by name: HiZ and the probe before SSR, SSR before
        // its composite.
        hiz_   = AddPass<HiZSFERenderpass>("HiZ");
        probe_ = AddPass<ReflectionProbeSFERenderpass>("ReflectionProbe");
        ssr_   = AddPass<SSRSFERenderpass>("SSR");
        AddPass<SSRCompositePass>("SSRComposite", *ssr_);

        // ---- transparents. A pass can't sample the image it renders into, so they refract a copy of the opaque
        // scene. The copy is unconditional: the graph has no way to ask whether the transparent pass has anything
        // to draw this frame.
        AddGraphPass("HdrCopy",
                     [](PassBuilder &b)
                     {
                         const ResourceHandle hdr = b.Read(b.Get("hdr"), ResourceUsage::TransferSrc);

                         GraphImageDesc desc;
                         desc.format               = RHI::ImageFormat::RGBA16Float;
                         const ResourceHandle copy = b.CreateImage("hdr_copy", desc, ResourceUsage::TransferDst);

                         return [hdr, copy](PassContext &c)
                         {
                             const GraphImage src = c.Get(hdr);
                             const GraphImage dst = c.Get(copy);
                             if (!src || !dst)
                                 return;

                             RHI::ImageCopy region;
                             region.extent = {std::min(src.width, dst.width), std::min(src.height, dst.height), 1};
                             c.Cmd().CopyImage(src.image, dst.image, std::span(&region, 1));
                         };
                     });
        AddPass<ForwardTransparentSFERenderpass>("ForwardTransparent", *lightManager_);

        // Init hooks may add passes that draw onto "hdr"; they land after the transparents and before the composite.
        RunInitCallbacks();

        // ---- present
        AddPass<FullscreenPass>("Composite", "hdr", "Shaders/CompositeSampler.shader");
        AddPass<ImGuiSFERenderpass>("ImGui"); // after the composite: both write the backbuffer, in declaration order

        graph.Compile();
    }

    GraphImage SceneRenderer::GetHdrImage() const
    {
        return hdr_ == kInvalidResource ? GraphImage{} : GetFrameGraph().Resolve(hdr_);
    }

    GraphImage SceneRenderer::GetDepthImage() const
    {
        return gbuffer_ ? GetFrameGraph().Resolve(gbuffer_->Depth()) : GraphImage{};
    }

    void SceneRenderer::RenderScene(Scene *scene)
    {
        ZoneScopedN("SceneRenderer::RenderScene");
        if (!gbuffer_ || !lightManager_ || !scene)
            return;

        if (!uiCallbackSet_)
        {
            uiCallbackSet_ = true;

            if (auto *imgui = GetPass<ImGuiSFERenderpass>())
            {
                imgui->SetDrawCallback([] { UIRegistry::Get().DrawAll(); });
            }
        }

        auto now              = std::chrono::steady_clock::now();
        float dt              = std::min(std::chrono::duration<float>(now - scene->lastFrameTime_).count(), 0.1f);
        scene->lastFrameTime_ = now;
        scene->elapsed_ += dt;

        auto *wnd = WindowManager::Get()->GetWindow(0);
        auto &io  = ImGui::GetIO();

        CameraController *cameraController = &CameraController::Get();
        cameraController->SetFrameInput(wnd, io.WantCaptureMouse, io.WantCaptureKeyboard);
        {
            ZoneScopedN("CameraController::Update");
            cameraController->Update(dt);
        }
        Camera *cam = cameraController->GetActive();

        // The size the frame is actually rendered at: RenderSystem feeds the graph the real swapchain extent every
        // frame (it can differ from the window size, e.g. HiDPI clamping), so the camera and shaders use that.
        const UVec2 viewExtent = GetFrameGraph().GetViewExtent();
        const bool haveView    = viewExtent.x != 0 && viewExtent.y != 0;

        const Vec2 screenSize = haveView ? Vec2(static_cast<float>(viewExtent.x), static_cast<float>(viewExtent.y))
                                : wnd    ? Vec2(wnd->GetSize().x, wnd->GetSize().y)
                                         : Vec2(800.0f, 600.0f);
        const float aspect    = haveView ? screenSize.x / screenSize.y : (wnd ? wnd->GetAspectRatio() : 1.0f);

        auto curW = static_cast<uint32_t>(screenSize.x);
        auto curH = static_cast<uint32_t>(screenSize.y);
        if ((curW != lastScreenW_ || curH != lastScreenH_) && clusterCull_)
        {
            clusterCull_->MarkDirty();
            lastScreenW_ = curW;
            lastScreenH_ = curH;
        }

        Mat4 view = cam->GetView();
        Mat4 proj = cam->GetProjection(aspect);

        {
            ZoneScopedN("Scene::SyncLights");
            scene->SyncLights();
        }

        Lighting::GpuFrameData fd{};
        fd.view          = view;
        fd.proj          = proj;
        fd.viewProj      = proj * view;
        fd.invView       = inverse(view);
        fd.invProj       = inverse(proj);
        fd.invViewProj   = inverse(fd.viewProj);
        fd.cameraPos     = Vec4(cam->GetPosition(), cam->GetNearPlane());
        fd.cameraDir     = Vec4(cam->GetFront(), cam->GetFarPlane());
        fd.screenSize    = screenSize;
        fd.invScreenSize = 1.0f / screenSize;
        fd.nearPlane     = cam->GetNearPlane();
        fd.farPlane      = cam->GetFarPlane();
        fd.time          = scene->elapsed_;
        fd.deltaTime     = dt;
        fd.lightCount    = lightManager_->GetLightCount();
        fd.frameIndex    = scene->frameIndex_++;

        auto sunDir   = Vec3(0.0f);
        auto sunColor = Vec3(1.0f, 1.0f, 1.0f);
        float sunInt  = 1.0f;
        if (const Light *sun = scene->GetSunLight())
        {
            sunDir   = -normalize(sun->direction);
            sunColor = sun->color;
            sunInt   = sun->intensity;
        }
        fd.sunDirIntensity = Vec4(sunDir, sunInt);

        // Ambient sky/ground colour: sourced from SSR's own tunables so deferred lighting's
        // ambient and SSR's reflected sky colour agree (see LightingTypes.hpp's GpuFrameData
        // comment). Falls back to SSR's own defaults if no SSR pass exists this frame, rather
        // than duplicating those defaults here where they could drift out of sync.
        if (ssr_)
        {
            fd.ambientSkyColor    = Vec4(ssr_->ambientSkyColor, ssr_->ambientIntensity);
            fd.ambientGroundColor = Vec4(ssr_->ambientGroundColor, 0.0f);
        } else
        {
            fd.ambientSkyColor    = Vec4(0.45f, 0.6f, 0.9f, 0.6f);
            fd.ambientGroundColor = Vec4(0.2f, 0.18f, 0.15f, 0.0f);
        }

        {
            ZoneScopedN("LightManager::Upload");
            lightManager_->Upload(fd);
        }

        // Reflection probe: capture the sky from the atmosphere when one exists (planets are added and removed at
        // runtime by the controller, so look it up every frame); otherwise it falls back to the same analytic
        // sky/ground SSR/deferred ambient use.
        if (probe_)
        {
            probe_->SetAtmosphere(atmoController ? atmoController->Primary() : nullptr);
            if (ssr_)
                probe_->SetAnalyticSky(ssr_->ambientSkyColor, ssr_->ambientIntensity, ssr_->ambientGroundColor);
        }

        gbuffer_->BeginFrame();
        frameMaterials_.clear();
        {
            ZoneScopedN("Submit draw list");
            // Drawables are whatever carries a Mesh component; no scene-side object list.
            const auto meshes = scene->QueryComponents<Mesh>();
            ZoneValue(meshes.size());
            for (Mesh *mesh: meshes)
            {
                Entity *owner       = mesh->GetOwner();
                const auto modelRef = mesh->model.Get();
                if (!modelRef || !Scene::IsEntityLive(owner))
                    continue;

                const auto worldMatrix = owner->GetComponent<Transform>()->ToWorldMatrix();
                Model *model           = modelRef.get();

                // A model with no nodes is geometry itself (builtin primitives, an imported node's GPU model): draw
                // it directly. Only the node-less case used to be skipped here: the zip below is empty for it.
                if (model->nodes.empty())
                {
                    MaterialAsset *material =
                            mesh->materialAssets.empty() ? nullptr : mesh->materialAssets.front().Get().get();
                    if (!material)
                    {
                        // No material asset: use the entity's MeshMaterial component (scene defaults, quads).
                        material = &frameMaterials_.emplace_back();
                        if (const auto *mm = owner->GetComponent<MeshMaterial>())
                        {
                            material->baseColor       = mm->baseColor;
                            material->roughnessFactor = mm->roughnessFactor;
                            material->metallicFactor  = mm->metallicFactor;
                            material->aoFactor        = mm->aoFactor;
                            material->emissiveFactor  = mm->emissiveFactor;
                            if (mm->albedo)
                                material->albedo = mm->albedo;
                            if (mm->normal)
                                material->normal = mm->normal;
                            if (mm->pbr)
                                material->pbr = mm->pbr;
                            if (mm->emissive)
                                material->emissive = mm->emissive;
                        }
                    }
                    gbuffer_->Submit(*model, *material, worldMatrix);
                    continue;
                }

                for (const auto &[node, materialRef]: std::views::zip(model->nodes, mesh->materialAssets))
                {
                    MaterialAsset *material = materialRef.Get().get();
                    if (node.model && material)
                        gbuffer_->Submit(*node.model, *material, worldMatrix);
                }
            }
        }

        if (atmoController && !atmoController->Empty())
        {
            // sunDir already follows the sun light; zero means "no sun", keep it as is.
            atmoController->SetFrameData(inverse(proj), inverse(view), cam->GetPosition(), sunDir, screenSize);
        }
    }
} // namespace Amaranth
