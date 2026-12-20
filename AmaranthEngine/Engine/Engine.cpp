#include "Engine.hpp"
#include <Assets/ResourceFiles/ArpBoot.hpp>
#include <Rendering/Visuals/Mesh/MeshFactory.hpp>
#include <Configuration/Default/DefaultScene.hpp>
#include <Engine/Project/Project.hpp>
#include <GameScript/ScriptEngine.hpp>
#include <Scene/SceneManager.hpp>
#include <ranges>
#include <string_view>
#include <tracy/Tracy.hpp>
#include "Log/Log.hpp"


#ifdef Always
    #undef Always
#endif

namespace Amaranth
{
    Engine *Engine::Instance = nullptr;

    Engine::Engine(std::string argv0, ModuleFilter &&moduleFilter) :
        argv0(std::move(argv0)), version{Engine_VERSION_MAJOR, Engine_VERSION_MINOR, Engine_VERSION_PATCH},
        fpsLimit(-1.0f), running(true), elapsedUpdate(15.77ms), elapsedRender(-1s)
    {
        Instance = this;
        Log::Init(GetDateTime("Logs/%Y%m%d%H%M%S.txt"));

        // ARP boot comes first: modules (BuildSystem, AssetController, ...) read assets while they initialize.
        // Stays null on a dev run without a manifest; File::OpenAsset then falls back to loose files.
        resourceSystem = ArpMountPackagedBuild(GetExecutablePath().parent_path());

        // Create modules from registry
        for (auto it = Module::Registry().begin(); it != Module::Registry().end(); ++it)
            CreateModule(it, moduleFilter);

        InitializeStage(ModuleStartupStage::PreEngineInitComplete);

        if (auto *rs = RenderSystem::Get())
            rs->PostInit();

        InitializeStage(ModuleStartupStage::OnEngineInit);

        // Builtin primitives are assets: they need the GPU device (RenderSystem) and the AssetController, so this is
        // the first point they can exist. Nothing else may touch BuiltinModelRegistry before this.
        if (RenderSystem::Get() && AssetController::Get())
            MeshFactory::RegisterBuiltins();

        // Nothing game-specific happens here anymore: no GameInstance, no startup scene.
        // The application attaches afterward and decides (see LoadStartupScene).
    }

    Engine::~Engine()
    {
        // The application is owned elsewhere and must already be gone, but never call into it again.
        app = nullptr;

        // Clear layer stack before destroying modules
        layerStack.Clear();

        // Shutdown modules in reverse order
        for (auto &[id, module]: std::views::reverse(modules))
        {
            if (module)
                module->Shutdown();
        }

        // Destroy modules - collect keys first, since DestroyModule erases from the map
        // and iterating + erasing simultaneously invalidates the reverse iterator
        while (!modules.empty())
        {
            const auto id = modules.rbegin()->first;
            DestroyModule(id);
        }

        Log::Shutdown();
        File::SetResourceSystem(nullptr); // before the member ResourceSystem goes away
        Instance = nullptr;
    }

    void Engine::SetApplication(Application *application)
    {
        app = application;
        if (app)
        {
            app->started_ = true;
            InitializeStage(ModuleStartupStage::Normal);
        }
    }

    void Engine::LoadStartupScene(const URL &startUpURL)
    {
        if (startupSceneLoaded)
            return;
        startupSceneLoaded = true;

        gameInstance = std::make_unique<GameInstance>();

        // Load the startup scene, falling back to DefaultScene on any failure.
        // SceneManager::Update() will call Start() on the first frame - don't call it here.
        std::unique_ptr<Scene> startupScene;

        // Only attempt a network/file load if the URL isn't the placeholder default
        const bool isDefaultURL = (startUpURL.scheme == "map" && startUpURL.authority == "startup");
        if (!isDefaultURL)
        {
            try
            {
                SceneLoadResult result = resolver.Load(startUpURL);
                if (result.success)
                {
                    startupScene = std::move(result.scene);
                    Log::Info("Engine: startup scene loaded from '{}'", startUpURL.ToString());
                    if (gameInstance)
                        gameInstance->OnCreate();
                } else
                {
                    Log::Warning("Engine: startup scene load failed ({}), "
                                 "using DefaultScene",
                                 result.error);
                }
            } catch (const std::exception &e)
            {
                Log::Warning("Engine: startup scene exception ({}), "
                             "using DefaultScene",
                             e.what());
            }
        }

        if (!startupScene)
            startupScene = std::make_unique<DefaultScene>();

        // Hand the scene to SceneManager - it owns and updates it from here
        if (auto *sm = SceneManager::Get())
        {
            sm->SetScene(std::move(startupScene));
        }
    }

    int32_t Engine::Run()
    {
        // The application didn't ask for a specific scene: load the default one.
        if (!startupSceneLoaded)
            LoadStartupScene();

        while (running && !(app && app->ShouldClose()))
        {
            elapsedRender.SetInterval(Milliseconds(1.0f / fpsLimit));

            // Always-Update (window/event polling lives in here).
            {
                ZoneScopedN("Stage::Always");
                UpdateStage(Module::Stage::Always);
            }

            if (elapsedUpdate.GetElapsed() != 0)
            {
                ZoneScopedN("Update tick");
                // Resets the timer.
                ups.Update(ClockNow());

                UpdateStage(Module::Stage::Pre);

                layerStack.UpdateLayers();

                if (app)
                    app->OnUpdate();

                UpdateStage(Module::Stage::Normal); // SceneManager
                UpdateStage(Module::Stage::Post);

                deltaUpdate.Update();
            }

            // Renders when needed.
            if (elapsedRender.GetElapsed() != 0)
            {
                ZoneScopedN("Render tick");
                fps.Update(ClockNow());

                UpdateStage(Module::Stage::Render); // RenderSystem

                deltaRender.Update();
            }
            FrameMark;
        }

        RenderSystem::Get()->GetLogicalDevice()->WaitIdle();

        // Give the application its chance to release GPU resources while every module is alive.
        if (app)
            app->OnShutdown();

        return 0;
    }

    void Engine::CreateModule(const RegMap::const_iterator it, const ModuleFilter &filter)
    {
        // Check if module already exists
        if (modules.contains(it->first))
            return;

        // Check if module is filtered out
        if (!filter.Check(it->first))
            return;

        // Recursively create dependencies first
        for (auto requireId: it->second.dependencies)
        {
            auto depIt = Module::Registry().find(requireId);
            if (depIt != Module::Registry().end())
                CreateModule(depIt, filter);
            else
                Log::Warning("Module dependency not found: TypeId {}", requireId);
        }

        // Create the module instance using the factory function

        if (auto module = it->second.createFunc())
        {
            Log::Info("Creating module: {}", it->second.name);
            modules[it->first] = std::move(module);
            creationOrder.push_back(it->first);
        } else
        {
            Log::Error("Failed to create module: {}", it->second.name);
        }
    }

    void Engine::DestroyModule(TypeId id)
    {
        auto it = modules.find(id);
        if (it == modules.end() || !it->second)
            return;

        // Capture stage BEFORE any recursion invalidates the iterator
        auto stage = it->second->GetStage();

        for (const auto &[registrarId, registrar]: Module::Registry())
        {
            auto depIt = std::ranges::find(registrar.dependencies, id);
            if (depIt != registrar.dependencies.end())
                DestroyModule(registrarId);
        }

        // Re-find after recursion since the map may have changed
        it = modules.find(id);
        if (it == modules.end())
            return; // already destroyed by recursive call

        auto &stageVec = moduleStages[stage]; // use captured stage, not it->second
        erase(stageVec, id);

        modules.erase(it);
        erase(creationOrder, id);
        initializedModules.erase(id);
    }

    void Engine::UpdateStage(ModuleStage stage)
    {
        const auto stageIt = moduleStages.find(stage);
        if (stageIt == moduleStages.end())
            return;

        for (auto &moduleId: stageIt->second)
        {
            if (auto modIt = modules.find(moduleId); modIt != modules.end() && modIt->second)
            {
                ZoneScopedN("Module::Update");
                decltype(auto) modName = modIt->second->GetName();
                const std::string_view modNameView(modName);
                ZoneText(modNameView.data(), modNameView.size());
                modIt->second->Update();
            }
        }
    }

    void Engine::InitializeStage(ModuleStartupStage stage)
    {
        for (const TypeId id: creationOrder)
        {
            const auto it = modules.find(id);
            if (it != modules.end() && it->second && it->second->GetStartupStage() == stage)
                InitializeModule(id);
        }
    }

    bool Engine::InitializeModule(TypeId id)
    {
        if (initializedModules.contains(id))
            return true;

        const auto it = modules.find(id);
        if (it == modules.end() || !it->second)
            return false;
        Module &module = *it->second;

        // Pull dependencies forward so a module never initializes before what it requires,
        // even if the dependency is registered for a later stage.
        if (const auto reg = Module::Registry().find(id); reg != Module::Registry().end())
        {
            for (const TypeId dep: reg->second.dependencies)
            {
                if (modules.contains(dep) && !InitializeModule(dep))
                {
                    Log::Error("Module {} not initialized: dependency failed", module.GetName());
                    return false;
                }
            }
        }

        if (!module.Initialize())
        {
            Log::Error("Failed to initialize module: {}", module.GetName());
            return false;
        }

        initializedModules.insert(id);
        moduleStages[module.GetStage()].emplace_back(id); // only initialized modules get updated
        return true;
    }

    void Engine::OnMainWindowReady()
    {
        if (mainWindowReady)
            return;
        mainWindowReady = true;
        InitializeStage(ModuleStartupStage::PostMainWindowInit);
    }
} // namespace Amaranth
