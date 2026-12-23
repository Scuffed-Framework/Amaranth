#include "PhysicsModule.hpp"
#include <Scene/SceneManager.hpp>
namespace Amaranth
{
    bool PhysicsModule::Initialize() { return true; }

    void PhysicsModule::Shutdown()
    {
        for (auto index = 0; index < b3GetWorldCount(); ++index)
        {
            const b3WorldId id = std::get<b3WorldId>(WorldData[index]);
            if (b3World_IsValid(id))
                b3DestroyWorld(id);
        }
    }

    void PhysicsModule::AddWorld(const Scene &scene, const b3WorldDef *world)
    {
        WorldData.emplace_back(b3CreateWorld(world), *world, &scene);
    }

    void PhysicsModule::DestroyWorld(const Scene &scene)
    {
        std::erase_if(WorldData,
                      [&scene](const auto &world)
                      {
                          const auto &[id, def, worldScene] = world;

                          if (worldScene != &scene)
                              return false;

                          b3DestroyWorld(id);
                          return true;
                      });
    }
} // namespace Amaranth
