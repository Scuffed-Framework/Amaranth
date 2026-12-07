#pragma once

#include <3rdPartyLibs/Rocket.hpp>
#include <EntityComponentSystem/EntityHolder.hpp>
#include <Rendering/Camera/Camera.hpp>
#include "SystemHolder.hpp"

#include <Math/Transform.hpp>
#include <Rendering/Visuals/Lighting/Light.hpp>
#include <Rendering/Visuals/Lighting/LitMeshSFERenderpass.hpp>
#include <Rendering/Visuals/Material/Material.hpp>
#include <Rendering/Visuals/Mesh/Mesh.hpp>
#include <Rendering/Visuals/Sky/Atmosphere/AtmosphereSFERenderpass.hpp>

#include <Assets/AssetPipeline.hpp>
#include <LowLevel/XML/XMLModule.hpp>
#include <Rendering/Visuals/Sky/Clouds/CloudSFERenderpass.hpp>
#include <Scene/SceneRenderer.hpp>
#include "SceneSerialization.hpp"

#include <Controllers/CameraController.hpp>
#include <Rendering/RHI/Images/Image.hpp>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace SF::Engine
{
    // A scene is an EntityHolder plus systems. There are no scene-side entity types or caches:
    // an entity is whatever its components say it is (Light = a light, Mesh = drawable, ...), and
    // lights / drawables are found by querying components.
    // todo: can we move some boilerplate out of this class?
    class Scene : public virtual rocket::trackable, public Serializable
    {
        friend class SceneManager;
        friend class SceneRenderer;

    public:
        // 3: flat "Entity" list (every component serialized by type name), replaces the 2.x Object/Light nodes.
        // Files older than that are refused rather than half-loaded.
        static constexpr int kSceneVersion = 3;

        // populateDefaults = false lets subclasses start from an empty scene instead of
        // getting the sun / point light / cube / floor.
        explicit Scene(::std::unique_ptr<CameraController> &&cameraController, std::string name,
                       const SceneRendererConfig &cfg = {}, bool populateDefaults = true);
        virtual ~Scene();

        virtual void Start() = 0;
        virtual void Update();
        virtual void Render();

        template<typename T>
        bool HasSystem() const
        {
            return systems.Has<T>();
        }
        template<typename T>
        T *GetSystem() const
        {
            return systems.Get<T>();
        }
        template<typename T, typename... Args>
        void AddSystem(Args &&...args)
        {
            systems.Add<T>(std::make_unique<T>(std::forward<Args>(args)...));
        }
        template<typename T>
        void RemoveSystem()
        {
            systems.Remove<T>();
        }
        void ClearSystems();

        // ---- Entities ----------------------------------------------------------------------------------------
        Entity *GetEntity(const std::string &name) const;
        Entity *GetEntity(const EntityId &id);
        Entity *CreateEntity();
        EntityHolder *GetEntities() { return &entities; }
        std::vector<Entity *> QueryAllEntities() const;

        Entity *AddEntity(const std::string &name, Entity *parent = nullptr);
        Entity *AddEntity(const std::string &name, const Transform &transform, Entity *parent = nullptr);

        // Entity + Mesh (builtin primitive: __cube__, __sphere__, __quad__) + MeshMaterial.
        Entity *AddBuiltinMesh(const std::string &name, const char *builtin, Entity *parent = nullptr);

        // Entity + Light component. Position / direction are driven by the entity's Transform.
        Entity *AddLight(const std::string &name, Lighting::LightType type, const Vec3 &color, float intensity,
                         const Vec3 &position, Rotation rotation, Entity *parent = nullptr);
        Entity *AddLight(const std::string &name, Lighting::LightType type, const Vec3 &color, float intensity,
                         const Transform &transform, Entity *parent = nullptr);

        // Deferred (safe mid-frame): the entity and its subtree are marked and destroyed at the end of Update().
        // Marked entities are already skipped by GetLights() and the renderer.
        void RemoveEntity(Entity *entity);

        void ReparentEntity(EntityId childId, EntityId newParentId)
        {
            auto *child     = entities.FindById(childId);
            auto *newParent = entities.FindById(newParentId);
            if (!child || !newParent || child == newParent)
                return;
            if (IsAncestorOrSelf(child, newParent)) // would create a cycle
                return;
            entities.Reparent(child, newParent);
        }

        template<typename T>
        T *GetComponent(bool allowDisabled = false)
        {
            return entities.GetComponent<T>(allowDisabled);
        }

        template<typename T>
        std::vector<T *> QueryComponents(bool allowDisabled = false)
        {
            return entities.QueryComponents<T>(allowDisabled);
        }

        void ClearEntities();

        // Enabled Light components on live entities (active in hierarchy, not marked for removal).
        std::vector<Light *> GetLights();

        // First enabled directional light as of the last SyncLights(); null if there is none.
        // Only valid until the entity set next changes, so don't hold on to it.
        [[nodiscard]] const Light *GetSunLight() const { return sunLight_; }

        // True if `e` and every ancestor is active and none is marked for removal.
        static bool IsEntityLive(const Entity *e)
        {
            for (; e; e = e->GetParent())
                if (!e->IsActive() || e->IsMarkedForRemoval())
                    return false;
            return true;
        }

        // ---- Camera / rendering ------------------------------------------------------------------------------
        CameraController *GetCamera() const { return cameraController_.get(); }
        void SetCamera(std::unique_ptr<CameraController> c) { cameraController_ = std::move(c); }

        virtual bool IsPaused() const = 0;

        LightManager *GetLightManager() const { return sceneRenderer_ ? sceneRenderer_->GetLightManager() : nullptr; }
        SceneRenderer *GetRenderer() const { return sceneRenderer_; }

        template<typename T, typename... Args>
        T *InjectSFERenderpass(const Pipeline::Stage &stage, Args &&...args)
        {
            assert(sceneRenderer_ && "InjectSFERenderpass called before renderer is ready");
            return sceneRenderer_->AddSFERenderpass<T>(stage, std::forward<Args>(args)...);
        }

        template<typename T>
        T *GetSFERenderpass() const
        {
            if (!sceneRenderer_)
                return nullptr;
            return GetRenderer()->GetSFERenderpass<T>();
        }

        // ---- Files -------------------------------------------------------------------------------------------
        // Atomic save (temp file + rename).
        bool SaveXML(const std::string &filename = "scene.xml") const;
        // Returns false if the file couldn't be parsed or was written by an incompatible version.
        // Prefer OpenScene() (deferred, safe mid-frame) over calling this directly on a live scene.
        bool ReadXML(const std::string &filename = "scene.xml");

        // File this scene was loaded from / saved to. Empty if none. Lives and dies with the scene.
        const std::filesystem::path &GetPath() const { return scenePath_; }
        void SetPath(std::filesystem::path p) { scenePath_ = std::move(p); }
        void ClearPath() { scenePath_.clear(); }

        void Initialize();

        void Serialize(XMLNode &node) const override;
        void Deserialize(const XMLNode &node) override;

        void Stop()
        {
            started_     = false;
            initialized_ = false;
            ClearSystems();
            ClearEntities();
            sunLight_ = nullptr;
            // The renderer is owned by RenderSystem and gets replaced by the next scene;
            // don't keep dangling pointers to it or its passes.
            sceneRenderer_ = nullptr;
            litPass_       = nullptr;
            atmoPass_      = nullptr;
            cloudPass_     = nullptr;
        }

        /**
         * Places an imported asset in the scene at `position` (world units).
         *  - MeshAsset : the model's node tree, one entity per node (Transform, plus Mesh + MeshMaterial on
         *                nodes that carry geometry). The root rests its lowest point on `position`.
         *  - ImageAsset: a textured quad standing on `position`, aspect-correct, 1 unit tall.
         *  - AudioAsset: an emitter entity carrying an AudioClip (not auto-played).
         * Returns the new root entity, or nullptr if the asset can't be placed (type unsupported / load failed).
         */
        Entity *InstantiateAsset(const std::shared_ptr<AssetBase> &asset, const Vec3 &position,
                                 Entity *parent = nullptr);

        std::string GetName() const { return name; }
        static const ImageDepth *GetDepthTexture();

    protected:
        // Subclasses can set these before Initialize() to opt out of / into features.
        // atmosphereEnabled defaults to true to preserve the previous always-on behaviour.
        // sunEnabled is currently reserved (not read by Scene).
        bool sunEnabled        = false;
        bool atmosphereEnabled = true;

    private:
        bool started_     = false;
        bool initialized_ = false;
        bool lastLoadOk_  = true;

        SceneRendererConfig rendererCfg_;
        SceneRenderer *sceneRenderer_ = nullptr;

        SystemHolder systems;
        EntityHolder entities;

        std::unique_ptr<CameraController> cameraController_;

        LitMeshSFERenderpass *litPass_     = nullptr;
        AtmosphereSFERenderpass *atmoPass_ = nullptr;
        CloudSFERenderpass *cloudPass_     = nullptr;

        float elapsed_       = 0.0f;
        uint32_t frameIndex_ = 0;

        Mat4 prevViewProj_ = Mat4(1.0f);

        uint32_t lastScreenW_ = 0;
        uint32_t lastScreenH_ = 0;

        std::chrono::steady_clock::time_point lastFrameTime_;

        const Light *sunLight_ = nullptr;

        std::filesystem::path scenePath_;
        std::string name;

        // Pulls every live Light's position / direction from its entity's world transform, rebuilds the
        // LightManager from them and refreshes sunLight_.
        void SyncLights();

        void PopulateDefaults(); // sun, point light, cube, floor

        // Mesh handle -> shared GPU mesh (builtin by sourcePath, otherwise by MeshAsset UUID + node).
        // Needs the renderer, so it runs from Initialize() / after load / when an entity is placed.
        static void ResolveMesh(Mesh &mesh);
        void ResolveMeshes();

        static bool IsAncestorOrSelf(const Entity *anc, const Entity *e)
        {
            for (; e; e = e->GetParent())
                if (e == anc)
                    return true;
            return false;
        }
    };

    inline constexpr std::string_view SceneFileExtension = ".scene";

} // namespace SF::Engine
