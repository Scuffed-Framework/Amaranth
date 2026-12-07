#include "SceneRenderer.hpp"
#include <Assets/Materials/MaterialAsset.hpp>
#include <Gui/ImGui/ImGuiSFERenderpass.hpp>
#include <Gui/ImGui/UIRegistry.hpp>
#include <Math/Transform.hpp>
#include <Platform/Windowing/WindowManager.hpp>
#include <Rendering/FrameGraph/EngineRenderpassManager.hpp>
#include <Rendering/Visuals/Lighting/DeferredLightSFERenderpass.hpp>
#include <Rendering/Visuals/Lighting/ForwardTransparentSFERenderpass.hpp>
#include <Rendering/RHI/Renderpass/FullscreenPass.hpp>
#include <Rendering/RenderSystem.hpp>
#include <Scene/Scene.hpp>
#include <chrono>
#include <tracy/Tracy.hpp>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpragmas"
#include <glm/gtc/matrix_transform.hpp>

#pragma GCC diagnostic pop

namespace SF::Engine
{
    namespace
    {
        // What a mesh is drawn with, highest priority first:
        //   1. its MaterialAsset (Mesh::materialAsset): shared, edited in one place
        //   2. the entity's own MeshMaterial component: a per-instance override
        //   3. the material baked into the mesh by the importer
        //   4. plain white
        const MeshMaterial &ResolveMaterial(Mesh &mesh, Entity &owner)
        {
            if (const auto asset = mesh.materialAsset.Get())
                if (const MeshMaterial *runtime = asset->GetRuntime())
                    return *runtime;

            if (const auto *own = owner.GetComponent<MeshMaterial>())
                return *own;

            if (mesh.defaultMaterial)
                return *mesh.defaultMaterial;

            static const MeshMaterial fallback;
            return fallback;
        }

        std::function<Texture()> ResolveColorAttachment(std::string name)
        {
            return [name = std::move(name)]
            {
                auto *img =
                        const_cast<Image2d *>(dynamic_cast<const Image2d *>(RenderSystem::Get()->GetAttachment(name)));
                if (!img)
                    return Texture{};
                return Texture{img->GetImage(), img->GetView(), img->GetFormat(), VK_IMAGE_ASPECT_COLOR_BIT};
            };
        }

        std::function<Texture()> ResolveDepthAttachment(std::string name)
        {
            return [name = std::move(name)]
            {
                auto *img = const_cast<ImageDepth *>(
                        dynamic_cast<const ImageDepth *>(RenderSystem::Get()->GetAttachment(name)));
                if (!img)
                    return Texture{};
                return Texture{img->GetImage(), img->GetView(), img->GetFormat(), VK_IMAGE_ASPECT_DEPTH_BIT};
            };
        }
    } // namespace

    void SceneRenderer::Start()
    {
        lightManager_ = std::make_unique<LightManager>();


        clusterCull_ = AddSFERenderpass<ClusterCullSFERenderpass>(Pipeline::Stage{0, 0}, *lightManager_);
        gbuffer_     = AddSFERenderpass<GBufferPass>(Pipeline::Stage{0, 0}, *lightManager_);

        // Stage 1, subpass 0 : Deferred lighting resolve -> hdr.
        auto *deferredLight = AddSFERenderpass<DeferredLightSFERenderpass>(Pipeline::Stage{1, 0}, *lightManager_);

        // Hi-Z pyramid for SSR's traversal. Stage{1,0} so its PreRender runs after the gbuffer
        // renderpass (gbuf_depth readable) and before SSR's (Stage{1,1}).
        hiz_ = AddSFERenderpass<HiZSFERenderpass>(Pipeline::Stage{1, 0});

        // Environment probe (sky cubemap, GGX-prefiltered) for SSR misses / rough surfaces. Same
        // stage as the atmosphere with a high order, so its PreRender runs after the atmosphere has
        // baked the SkyView LUT and before SSR's (Stage{1,1}).
        probe_ = AddSFERenderpass<ReflectionProbeSFERenderpass>(Pipeline::Stage{1, 0});

        ssr_ = AddSFERenderpass<SSRSFERenderpass>(Pipeline::Stage{1, 1}, *lightManager_);
        ssr_->SetHiZ(hiz_);
        ssr_->SetReflectionProbe(probe_);

        // Stage 1, subpass 2 : Transparent forward pass.
        auto *forwardTransparent =
                AddSFERenderpass<ForwardTransparentSFERenderpass>(Pipeline::Stage{1, 2}, *lightManager_);

        auto *composite =
                AddSFERenderpass<FullscreenPass>(Pipeline::Stage{2, 0}, "hdr", "Shaders/CompositeSampler.shader");

        atmoController = std::make_unique<AtmosphereController>(
                Pipeline::Stage{1, 0}, Pipeline::Stage{1, 0},
                [this](const Pipeline::Stage &s, const AtmosphereParams &p)
                { return AddSFERenderpass<AtmosphereSFERenderpass>(s, p); },
                [this](const Pipeline::Stage &s, const std::shared_ptr<AtmosphereData> &p)
                { return AddSFERenderpass<CloudSFERenderpass>(s, p); });

        if (config_.enableAtmosphere)
        {
            const Vec3 earthPos = {0.0f, -config_.atmosphereParams.bottomRadius, 0.0f};
            // TODO: load from xml
            atmoController->AddAtmosphere("Earth", earthData, earthPos);
            // Disable clouds cuz broken
            // atmoController->Find("Earth")->clouds->SetEnabled(false);
        }

        GetSFERenderpassManager()->RunInitCallbacks();

        // Only the passes above that touch image resources genuinely shared across pass
        // boundaries get registered; see the ClusterCullSFERenderpass comment above and the
        // per-pass notes below for what's deliberately left out and why.
        auto &graph = GetFrameGraph();

        // restLayout = what RhiRenderStage::EndStage leaves each attachment in; async compute
        // passes need it for queue ownership transfers.
        constexpr auto kColorRest = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        constexpr auto kDepthRest = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        const auto albedo = graph.ImportResource("gbuf_albedo", ResolveColorAttachment("gbuf_albedo"), {}, kColorRest);
        const auto normal = graph.ImportResource("gbuf_normal", ResolveColorAttachment("gbuf_normal"), {}, kColorRest);
        const auto pbr    = graph.ImportResource("gbuf_pbr", ResolveColorAttachment("gbuf_pbr"), {}, kColorRest);
        const auto depth  = graph.ImportResource("gbuf_depth", ResolveDepthAttachment("gbuf_depth"), {}, kDepthRest);
        const auto hdr    = graph.ImportResource("hdr", ResolveColorAttachment("hdr"), {}, kColorRest);

        auto &gbufferNode = graph.AddPass("GBuffer", *gbuffer_);
        graph.Create(gbufferNode, albedo, ResourceUsage::ColorAttachment);
        graph.Create(gbufferNode, normal, ResourceUsage::ColorAttachment);
        graph.Create(gbufferNode, pbr, ResourceUsage::ColorAttachment);
        graph.Create(gbufferNode, depth, ResourceUsage::DepthStencilAttachment);

        auto &deferredLightNode = graph.AddPass("DeferredLight", *deferredLight);
        graph.Read(deferredLightNode, albedo, ResourceUsage::SampledTexture);
        graph.Read(deferredLightNode, normal, ResourceUsage::SampledTexture);
        graph.Read(deferredLightNode, pbr, ResourceUsage::SampledTexture);
        graph.Read(deferredLightNode, depth, ResourceUsage::SampledTexture);

        graph.Create(deferredLightNode, hdr, ResourceUsage::ColorAttachment);

        if (auto *atmosphere = GetSFERenderpassManager()->Get<AtmosphereSFERenderpass>())
        {
            auto &atmosphereNode = graph.AddPass("Atmosphere", *atmosphere);
            graph.Write(atmosphereNode, hdr, ResourceUsage::ColorAttachment);
        }

        auto &ssrNode = graph.AddPass("SSR", *ssr_);
        graph.Write(ssrNode, hdr, ResourceUsage::ColorAttachment);

        auto &forwardTransparentNode = graph.AddPass("ForwardTransparent", *forwardTransparent);
        graph.Write(forwardTransparentNode, hdr, ResourceUsage::ColorAttachment);

        auto &compositeNode = graph.AddPass("Composite", *composite);
        graph.Read(compositeNode, hdr, ResourceUsage::SampledTexture);
        // Writes the swapchain, which isn't modeled as a FrameGraph resource (its underlying
        // VkImage changes identity every frame on acquire). MarkSideEffect keeps this pass,
        // and by extension everything it transitively depends on, alive regardless.
        graph.MarkSideEffect(compositeNode);

        graph.Compile();
    }

    Image2d *SceneRenderer::GetHdrColorTarget()
    {
        const auto *rs = RenderSystem::Get();
        auto *hdr      = dynamic_cast<const Image2d *>(rs->GetAttachment("swapchain"));
        return const_cast<Image2d *>(hdr);
    }

    void SceneRenderer::RenderScene(Scene *scene)
    {
        ZoneScopedN("SceneRenderer::RenderScene");
        if (!gbuffer_ || !lightManager_ || !scene)
            return;

        if (!uiCallbackSet_)
        {
            uiCallbackSet_ = true;

            if (auto *imgui = GetSFERenderpassManager()->Get<ImGuiSFERenderpass>())
            {
                imgui->SetDrawCallback([this, scene]() { UIRegistry::Get().DrawAll(); });
            }
        }

        auto now              = std::chrono::steady_clock::now();
        float dt              = std::min(std::chrono::duration<float>(now - scene->lastFrameTime_).count(), 0.1f);
        scene->lastFrameTime_ = now;
        scene->elapsed_ += dt;

        auto *wnd = WindowManager::Get()->GetWindow(0);
        auto &io  = ImGui::GetIO();

        CameraController *cameraController = scene->GetCamera();
        cameraController->SetFrameInput(wnd, io.WantCaptureMouse, io.WantCaptureKeyboard);
        {
            ZoneScopedN("CameraController::Update");
            cameraController->Update(dt);
        }
        Camera *cam = cameraController->GetActive();

        float aspect    = wnd ? wnd->GetAspectRatio() : 1.0f;
        Vec2 screenSize = wnd ? Vec2(wnd->GetSize().x, wnd->GetSize().y) : Vec2(800.0f, 600.0f);

        auto curW = static_cast<uint32_t>(screenSize.x);
        auto curH = static_cast<uint32_t>(screenSize.y);
        GetFrameGraph().SetViewExtent(UVec2(curW, curH)); // sizes/reallocates view-relative transients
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

        // Reflection probe: capture the sky from the atmosphere when one exists (it is created and
        // destroyed at runtime by the controller, so look it up every frame); otherwise it falls
        // back to the same analytic sky/ground SSR/deferred ambient use.
        if (probe_)
        {
            probe_->SetAtmosphere(GetSFERenderpassManager()->Get<AtmosphereSFERenderpass>());
            if (ssr_)
                probe_->SetAnalyticSky(ssr_->ambientSkyColor, ssr_->ambientIntensity, ssr_->ambientGroundColor);
        }

        gbuffer_->BeginFrame();
        {
            ZoneScopedN("Submit draw list");
            // Drawables are whatever carries a Mesh component; no scene-side object list.
            const auto meshes = scene->QueryComponents<Mesh>();
            ZoneValue(meshes.size());
            for (Mesh *mesh: meshes)
            {
                Entity *owner = mesh->GetOwner();
                if (!mesh->gpu || !Scene::IsEntityLive(owner))
                    continue;

                gbuffer_->Submit(mesh->gpu, ResolveMaterial(*mesh, *owner),
                                 owner->GetComponent<Transform>()->ToWorldMatrix());
            }
        }

        if (atmoController && !atmoController->Empty())
        {
            // sunDir already follows the sun light; zero means "no sun", keep it as is.
            atmoController->SetFrameData(inverse(proj), inverse(view), cam->GetPosition(), sunDir, screenSize);
        }
    }
} // namespace SF::Engine
