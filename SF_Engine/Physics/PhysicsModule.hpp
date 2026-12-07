#pragma once
#include <Scene/SceneManager.hpp>

#include <box3d/box3d.h>

namespace SF::Engine
{
    using namespace std;
    class PhysicsModule : public ModuleRegistrar<PhysicsModule>
    {
        REGISTER_MODULE_EX(PhysicsModule, Stage::Post, StartupStage::ManualStartup);

    public:
        bool Initialize() override
        {
            SceneManager::Get()->AddOnSceneReplaced([this] { Id = b3CreateWorld(&World); });
            return true;
        }
        void Shutdown() override { b3DestroyWorld(Id); }
        void Update() override {}

        b3WorldDef World;
        b3WorldId Id;
    };
} // namespace SF::Engine
