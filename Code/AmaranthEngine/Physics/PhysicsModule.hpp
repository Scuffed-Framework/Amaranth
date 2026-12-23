#pragma once

#include <Engine/Module.hpp>
#include <Math/Math.hpp>
#include <box3d/box3d.h>

namespace Amaranth
{
    class PhysicsObject
    {
    protected:
        AMARANTH_RTTI_BASE(PhysicsObject)

    public:
        virtual ~PhysicsObject() = default;

        Vec3 AngularVelocity{0};
        Vec3 LinearVelocity{0};
    };

    using namespace std;
    class PhysicsModule : public ModuleRegistrar<PhysicsModule>
    {
        REGISTER_MODULE_EX(PhysicsModule, Stage::Post, StartupStage::ManualStartup);

    public:
        bool Initialize() override;
        void Shutdown() override;
        void Update() override {}

        void AddWorld(const class Scene &scene, const b3WorldDef *world);
        void DestroyWorld(const class Scene &scene);

        b3WorldDef World{};
        b3WorldId Id{};

        std::vector<std::tuple<b3WorldId, b3WorldDef, const class Scene *>> WorldData;
    };
} // namespace Amaranth
