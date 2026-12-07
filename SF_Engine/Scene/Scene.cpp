#include "Scene.hpp"
#include <Gui/ImGui/ImGuiSFERenderpass.hpp>
#include <Platform/Windowing/WindowManager.hpp>
#include <Rendering/FrameGraph/Stage.hpp>
#include <Rendering/Visuals/Lighting/LightingTypes.hpp>
#include <Rendering/Visuals/Mesh/MeshFactory.hpp>
#include <Rendering/Renderer.hpp>
#include <Rendering/Visuals/Sky/Atmosphere/AtmosphereSFERenderpass.hpp>

#include <Rendering/FrameGraph/EngineRenderpassManager.hpp>

#include <Math/BasicMath.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <ranges>
#include <string>

#include <Assets/Audio/AudioAsset.hpp>
#include <Assets/Audio/AudioClip.hpp>
#include <Assets/Bitmaps/Bitmap.hpp>
#include <Assets/Models/MeshAsset.hpp>
#include <Rendering/RenderSystem.hpp>

#include <Gui/ImGui/UIRegistry.hpp>
#include <Scene/SceneManager.hpp>
#include <cstring>
#include <tracy/Tracy.hpp>
#include <typeinfo>
#include <utility>

namespace SF::Engine
{
    // Entity <-> XML
    //
    // An entity is serialized as its name / active flag / tags plus every component, each one tagged with its
    // registered type name (Component::Create(name) rebuilds it on load). Nothing here knows about specific
    // component types, so new components persist without touching the scene.
    namespace
    {
        constexpr const char *kEntityNode    = "Entity";
        constexpr const char *kComponentNode = "Comp";
        // "ctype", not "type": Light::Serialize writes its own "type" attribute onto the same node.
        constexpr const char *kComponentType = "ctype";

        void SerializeEntity(const Entity &e, XMLNode &node)
        {
            node.SetAttribute("name", e.GetName());
            node.SetAttribute("active", e.IsActive());

            if (!e.tags.empty())
            {
                XMLNode tags = node.AddChild("Tags");
                for (const auto &tag: e.tags)
                {
                    XMLNode t = tags.AddChild("Tag");
                    t.SetAttribute("value", tag);
                }
            }

            // components is an unordered_map; sort by type name so saves are stable / diffable.
            std::vector<const Component *> comps;
            comps.reserve(e.components.size());
            for (const auto &c: e.components | std::views::values)
                if (c && !c->IsRemoved())
                    comps.push_back(c.get());
            std::ranges::sort(comps, [](const Component *a, const Component *b)
                              { return a->GetTypeName() < b->GetTypeName(); });

            for (const Component *c: comps)
            {
                XMLNode cn = node.AddChild(kComponentNode);
                cn.SetAttribute(kComponentType, std::string(c->GetTypeName()));
                c->Serialize(cn);
            }
        }

        Component *FindComponent(Entity &e, std::string_view typeName)
        {
            for (auto &c: e.components | std::views::values)
                if (c && c->GetTypeName() == typeName)
                    return c.get();
            return nullptr;
        }

        void DeserializeEntity(Entity &e, const XMLNode &node)
        {
            bool active = true;
            node.GetAttribute("active", active);
            e.SetActive(active);

            if (XMLNode tags = node.GetChild("Tags"); tags.IsValid())
            {
                for (XMLNode t: tags.GetChildren("Tag"))
                {
                    std::string value;
                    t.GetAttribute("value", value);
                    if (!value.empty())
                        e.tags.push_back(std::move(value));
                }
            }

            for (XMLNode cn: node.GetChildren(kComponentNode))
            {
                std::string type;
                cn.GetAttribute(kComponentType, type);
                if (type.empty())
                    continue;

                // Transform already exists on every entity; anything else is created from the factory.
                Component *comp = FindComponent(e, type);
                if (!comp)
                {
                    if (!Component::IsRegistered(type))
                    {
                        Log::Warning("Scene: entity '{}' has unknown component '{}', skipped.", e.GetName(), type);
                        continue;
                    }
                    comp = e.AddComponent(Component::Create(type));
                    if (!comp)
                        continue;
                }
                comp->Deserialize(cn);
            }
        }
    } // namespace

    Scene::Scene(std::unique_ptr<CameraController> &&cameraController, std::string name, const SceneRendererConfig &cfg,
                 bool populateDefaults) :
        rendererCfg_(cfg), cameraController_(std::move(cameraController)), name(std::move(name))
    {
        if (populateDefaults)
            PopulateDefaults();

        lastFrameTime_ = std::chrono::steady_clock::now();
    }

    void Scene::ResolveMesh(Mesh &mesh)
    {
        if (mesh.gpu)
            return;

        const std::string owner = mesh.GetOwner() ? mesh.GetOwner()->GetName() : std::string("<detached>");

        // Imported mesh: asset UUID + node index.
        if (!mesh.ID.IsNull() && mesh.assetNode >= 0)
        {
            auto *assets = AssetController::Get();
            auto asset   = assets ? ::SF::Reflection::rtti_pointer_cast<MeshAsset>(assets->FindByUUID(mesh.ID))
                                  : std::shared_ptr<MeshAsset>{};
            if (!asset)
            {
                Log::Warning("Scene: '{}' references mesh asset {} which is not in the project.", owner,
                             mesh.ID.ToString());
                return;
            }
            if (!asset->EnsureLoaded())
            {
                Log::Warning("Scene: '{}': mesh asset '{}' failed to load.", owner, asset->name);
                return;
            }

            const auto *node = asset->GetNode(mesh.assetNode);
            if (!node || !node->mesh)
            {
                Log::Warning("Scene: '{}': mesh asset '{}' has no mesh at node {}.", owner, asset->name,
                             mesh.assetNode);
                return;
            }
            mesh.gpu = node->mesh;
            return;
        }

        // Builtin primitive.
        if (!mesh.sourcePath)
            return;

        const std::string &src = *mesh.sourcePath;
        if (src == "__cube__")
            mesh.gpu = MeshFactory::CreateCube();
        else if (src == "__sphere__")
            mesh.gpu = MeshFactory::CreateSphere();
        else if (src == "__quad__")
            mesh.gpu = MeshFactory::CreateQuad();
        else
            Log::Warning("Scene: '{}' uses unknown builtin mesh '{}'.", owner, src);
    }

    void Scene::ResolveMeshes()
    {
        for (Mesh *mesh: entities.QueryComponents<Mesh>(true))
            ResolveMesh(*mesh);
    }

    Entity *Scene::InstantiateAsset(const std::shared_ptr<AssetBase> &asset, const Vec3 &position, Entity *parent)
    {
        if (!asset)
            return nullptr;
        if (!asset->EnsureLoaded())
        {
            Log::Error("Scene: cannot place '{}': the asset failed to load.", asset->name);
            return nullptr;
        }

        Entity *root = nullptr;

        if (auto model = ::SF::Reflection::rtti_pointer_cast<MeshAsset>(asset))
        {
            if (model->nodes.empty())
            {
                Log::Error("Scene: cannot place '{}': the model has no nodes.", model->name);
                return nullptr;
            }

            // Nodes are stored parents-first, so one pass is enough.
            std::vector<Entity *> created(model->nodes.size(), nullptr);
            for (size_t i = 0; i < model->nodes.size(); ++i)
            {
                const auto &node = model->nodes[i];

                Entity *parentEntity = node.parent >= 0 ? created[static_cast<size_t>(node.parent)] : parent;
                Entity *e            = AddEntity(node.name, parentEntity);

                auto *t     = e->GetComponent<Transform>();
                t->position = node.position;
                t->rotation = node.rotation;
                t->scale    = node.scale;

                if (node.mesh)
                {
                    auto *mesh            = e->AddComponent<Mesh>();
                    mesh->ID              = model->uuid;
                    mesh->assetNode       = static_cast<int32_t>(i);
                    mesh->gpu             = node.mesh; // already uploaded, nothing left to resolve
                    mesh->defaultMaterial = node.mesh->defaultMaterial;

                    // Per-instance material, starting from the mesh's imported one. A MaterialAsset assigned
                    // to Mesh::materialAsset later takes priority over it.
                    if (node.mesh->defaultMaterial)
                        e->AddComponent<MeshMaterial>(*node.mesh->defaultMaterial);
                    else
                        e->AddComponent<MeshMaterial>();
                }
                created[i] = e;
            }

            // Rest the model's lowest point on `position` rather than burying its pivot in the ground.
            root = created.front();
            root->GetComponent<Transform>()->position += position - Vec3(0.0f, model->boundsMin.y, 0.0f);
        } else if (auto image = ::SF::Reflection::rtti_pointer_cast<ImageAsset<Image2d>>(asset))
        {
            const auto extent  = image->texture->GetExtent();
            const float aspect = extent.y > 0 ? static_cast<float>(extent.x) / static_cast<float>(extent.y) : 1.0f;

            root                                       = AddBuiltinMesh(image->name, "__quad__", parent);
            root->GetComponent<MeshMaterial>()->albedo = image->texture;

            auto *t     = root->GetComponent<Transform>();
            t->position = position + Vec3(0.0f, 0.5f, 0.0f);
            t->scale    = Vec3(aspect, 1.0f, 1.0f);
        } else if (auto audio = ::SF::Reflection::rtti_pointer_cast<AudioAsset>(asset))
        {
            root                                      = AddEntity(audio->name, parent);
            root->GetComponent<Transform>()->position = position;
            root->AddComponent<AudioClip>(audio->buffer, static_cast<Audio::Type>(audio->settings.busType), false,
                                          audio->settings.defaultLoop, audio->settings.defaultGain, 1.0f);
        } else
        {
            Log::Warning("Scene: assets of this type can't be placed in a scene yet ('{}').", asset->name);
            return nullptr;
        }

        return root;
    }

    Entity *Scene::AddBuiltinMesh(const std::string &entityName, const char *builtin, Entity *parent)
    {
        Entity *e        = AddEntity(entityName, parent);
        auto *mesh       = e->AddComponent<Mesh>();
        mesh->sourcePath = builtin;
        e->AddComponent<MeshMaterial>();

        // Before Initialize() the renderer doesn't exist; Initialize() resolves every mesh then.
        if (initialized_)
            ResolveMesh(*mesh);
        return e;
    }

    void Scene::PopulateDefaults()
    {
        AddLight("Sun", Lighting::LightType::Directional, Vec3(1.0f, 1.0f, 1.0f), 3.0f, Vec3(0.0f, 5.0f, 0.0f),
                 Rotation{});
        AddLight("Point", Lighting::LightType::Point, Vec3(1.0f, 1.0f, 1.0f), 10.0f, Vec3(0.0f, 20.0f, 0.0f),
                 Rotation{});

        Entity *cube = AddBuiltinMesh("Cube", "__cube__");
        {
            auto *mat                                 = cube->GetComponent<MeshMaterial>();
            mat->baseColor                            = {0.72f, 0.72f, 0.78f, 1.0f};
            mat->roughnessFactor                      = 0.25f;
            mat->metallicFactor                       = 0.85f;
            cube->GetComponent<Transform>()->position = {0.0f, 2.0f, 0.0f};
        }

        Entity *floor = AddBuiltinMesh("Cube 2", "__cube__");
        {
            auto *mat                               = floor->GetComponent<MeshMaterial>();
            mat->baseColor                          = {1.0f, 1.0f, 1.0f, 1.0f};
            mat->roughnessFactor                    = 0.0f;
            mat->metallicFactor                     = 0.0f;
            floor->GetComponent<Transform>()->scale = {1000.0f, 1.0f, 1000.0f};
        }
    }

    void Scene::Initialize()
    {
        if (initialized_)
            return;

        auto *rs = RenderSystem::Get();
        if (!rs)
            return; // not ready yet; SceneManager::Update retries next frame

        auto *wm = WindowManager::Get();
        if (const auto *mainWindow = wm ? wm->GetWindow(0) : nullptr;
            !mainWindow || mainWindow->GetSize().x == 0 || mainWindow->GetSize().y == 0)
            return; // SceneManager::Update retries next frame

        initialized_ = true;

        SceneRendererConfig cfg = rendererCfg_;
        if (atmosphereEnabled && !cfg.enableAtmosphere)
        {
            cfg.enableAtmosphere                  = true;
            cfg.atmosphereParams.bottomRadius     = 6371000.0f;
            cfg.atmosphereParams.topRadius        = 6471000.0f;
            cfg.atmosphereParams.sunIntensity     = 40.0f;
            cfg.atmosphereParams.renderUnitRadius = cfg.atmosphereParams.bottomRadius;
        }

        auto ownedRenderer = std::make_unique<SceneRenderer>(cfg);
        sceneRenderer_     = ownedRenderer.get(); // only assigned once ownership is guaranteed below
        ImGuiSFERenderpass::SetTargetStage(Pipeline::Stage{2, 0});

        rs->SetRenderer(std::move(ownedRenderer));
        rs->ResetRenderStages();
        rs->GetRenderer()->Start();
        rs->GetRenderer()->SetStarted(true);

        ResolveMeshes();
        SyncLights();
    }

    Entity *Scene::AddEntity(const std::string &entityName, Entity *parent)
    {
        return parent ? entities.CreateChildEntity<Entity>(parent, entityName)
                      : entities.CreateEntity<Entity>(entityName);
    }

    Entity *Scene::AddEntity(const std::string &entityName, const Transform &transform, Entity *parent)
    {
        Entity *e = AddEntity(entityName, parent);

        auto *t     = e->GetComponent<Transform>();
        t->position = transform.position;
        t->rotation = transform.rotation;
        t->scale    = transform.scale;
        return e;
    }

    Entity *Scene::AddLight(const std::string &entityName, Lighting::LightType type, const Vec3 &color, float intensity,
                            const Vec3 &position, Rotation rotation, Entity *parent)
    {
        return AddLight(entityName, type, color, intensity, Transform(position, rotation), parent);
    }

    Entity *Scene::AddLight(const std::string &entityName, Lighting::LightType type, const Vec3 &color, float intensity,
                            const Transform &transform, Entity *parent)
    {
        Entity *e = AddEntity(entityName, parent);

        auto *t     = e->GetComponent<Transform>();
        t->position = transform.position;
        t->rotation = transform.rotation;

        auto *light      = e->AddComponent<Light>();
        light->type      = type;
        light->color     = color;
        light->intensity = intensity;
        light->name      = entityName;

        SyncLights();
        return e;
    }

    std::vector<Light *> Scene::GetLights()
    {
        auto lights = entities.QueryComponents<Light>();
        std::erase_if(lights, [](const Light *l) { return !IsEntityLive(l->GetOwner()); });
        return lights;
    }

    void Scene::SyncLights()
    {
        auto *lm = GetLightManager();
        if (lm)
            lm->ClearLights();

        sunLight_ = nullptr;
        for (Light *light: GetLights())
        {
            // NOTE: ToWorldMatrix() composes local TRS up the parent chain, so parented lights work.
            const Mat4 world = light->GetOwner()->GetComponent<Transform>()->ToWorldMatrix();

            light->position = Vec3(world[3]);
            if (light->type == Lighting::LightType::Directional)
            {
                light->direction = glm::normalize(Vec3(world * Vec4(0.f, -1.f, 0.f, 0.f))); // w=0: ignores translation
                if (!sunLight_)
                    sunLight_ = light;
            }

            if (lm)
                lm->AddLight(*light);
        }
    }

    void Scene::RemoveEntity(Entity *entity)
    {
        if (!entity)
            return;

        entities.Remove(entity); // marks the whole subtree dead (IsEntityLive); destroyed after Update()
        SyncLights();
    }

    void Scene::Update()
    {
        ZoneScopedN("Scene::Update systems");
        if (!IsPaused())
        {
            ZoneScopedN("Entity lifecycle");
            entities.Tick(); // OnEnable/OnDisable/Start/Update on components
        }
        systems.ForEach(
                [](auto, auto system)
                {
                    if (system->IsEnabled())
                    {
                        ZoneScopedN("System::Update");
                        const char *sysName = typeid(*system).name();
                        ZoneText(sysName, std::strlen(sysName));
                        system->Update();
                    }
                });
        {
            ZoneScopedN("CleanupRemovedEntities");
            entities.CleanupRemovedEntities();
        }
    }

    void Scene::Render()
    {
        if (sceneRenderer_)
            sceneRenderer_->RenderScene(this);
    }

    void Scene::Serialize(XMLNode &node) const
    {
        node.SetAttribute("version", kSceneVersion);
        if (!name.empty())
            node.SetAttribute("name", name);

        // Depth-first, so a parent is always written before its children and `parent` is a back-reference.
        std::unordered_map<const Entity *, int> index;
        entities.GetRegistry().ForEach(
                [&](Entity *e)
                {
                    int parentIndex = -1;
                    if (const Entity *p = e->GetParent())
                        if (auto it = index.find(p); it != index.end())
                            parentIndex = it->second;

                    index.emplace(e, static_cast<int>(index.size()));

                    XMLNode n = node.AddChild(kEntityNode);
                    n.SetAttribute("parent", parentIndex);
                    SerializeEntity(*e, n);
                });
    }

    void Scene::Deserialize(const XMLNode &node)
    {
        XMLNode root = node;

        // version: absent (-1) = blank/new file, otherwise the file was written by Serialize().
        int version = -1;
        root.GetAttribute("version", version);
        if (version > kSceneVersion)
        {
            // Written by a newer build; refuse without touching the live scene.
            Log::Warning("Scene: file is scene format v{}, this build only reads up to v{}.", version, kSceneVersion);
            lastLoadOk_ = false;
            return;
        }
        if (version >= 0 && version < kSceneVersion)
        {
            Log::Warning("Scene: file is the old scene format v{} (Object/Light nodes); v{} is required. Not loaded.",
                         version, kSceneVersion);
            lastLoadOk_ = false;
            return;
        }
        lastLoadOk_ = true;

        // OpenScene() deserializes into the *live* scene (not via SceneManager::SetScene),
        // so the previous contents must be cleared here.
        sunLight_ = nullptr;
        entities.Clear();

        std::string sceneName;
        root.GetAttribute("name", sceneName);
        if (!sceneName.empty())
            name = sceneName;

        std::vector<Entity *> created;
        for (XMLNode n: root.GetChildren(kEntityNode))
        {
            std::string entityName;
            n.GetAttribute("name", entityName);

            // Parents are written first, so an index that isn't already created is a corrupt file: make it a root.
            int parentIndex = -1;
            n.GetAttribute("parent", parentIndex);
            Entity *parent = parentIndex >= 0 && parentIndex < static_cast<int>(created.size())
                                     ? created[static_cast<size_t>(parentIndex)]
                                     : nullptr;

            Entity *e = parent ? entities.CreateChildEntity<Entity>(parent, entityName)
                               : entities.CreateEntity<Entity>(entityName);
            DeserializeEntity(*e, n);
            created.push_back(e);
        }

        // GPU resources only once the renderer exists; Initialize() handles the rest.
        if (initialized_)
            ResolveMeshes();

        // Only a file with no version attribute (blank / brand new) gets defaults.
        // A saved scene that was deliberately emptied stays empty.
        if (version < 0 && created.empty())
            PopulateDefaults();

        SyncLights();
    }

    bool Scene::SaveXML(const std::string &filename) const
    {
        namespace fs = std::filesystem;

        auto *xml = XMLModule::Get();
        if (!xml)
            return false;

        // Write to a temp file and rename so a crash/failed write can't corrupt the existing scene.
        const fs::path target(filename);
        fs::path tmp = target;
        tmp += ".tmp";

        std::error_code ec;
        if (!xml->Serialize("Scene", *this, tmp.string()))
        {
            fs::remove(tmp, ec);
            return false;
        }

        fs::rename(tmp, target, ec); // replaces an existing target
        if (ec)
        {
            std::error_code ec2;
            fs::remove(tmp, ec2);
            return false;
        }
        return true;
    }

    bool Scene::ReadXML(const std::string &filename)
    {
        auto *xml = XMLModule::Get();
        if (!xml)
            return false;

        lastLoadOk_   = true;
        const bool ok = xml->Deserialize(filename, *this);
        return ok && lastLoadOk_;
    }

    void Scene::ClearSystems() { systems.Clear(); }
    void Scene::ClearEntities() { entities.Clear(); }

    Entity *Scene::GetEntity(const std::string &name) const { return entities.GetEntity(name); }
    Entity *Scene::GetEntity(const EntityId &id) { return entities.FindById(id); } // doesnt like const
    Entity *Scene::CreateEntity() { return entities.CreateEntity(); }
    std::vector<Entity *> Scene::QueryAllEntities() const { return entities.QueryAll(); }

    const ImageDepth *Scene::GetDepthTexture()
    {
        return dynamic_cast<const ImageDepth *>(RenderSystem::Get()->GetAttachment("gbuf_depth"));
    }

    Scene::~Scene()
    {
        ClearSystems();
        ClearEntities();
    }

} // namespace SF::Engine
