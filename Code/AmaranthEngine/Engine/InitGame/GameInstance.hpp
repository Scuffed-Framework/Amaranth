#pragma once

#ifdef Success
    #undef Success
#endif

// TODO: when build system is done, implement this.
namespace Amaranth
{
    class Scene;
    class GameInstance
    {
    public:
        virtual ~GameInstance() = default;
        virtual void OnCreate() {}             // called once at engine startup
        virtual void OnDestroy() {}            // called at shutdown
        virtual void OnSceneLoad(Scene *) {}   // hook per load
        virtual void OnSceneUnload(Scene *) {} // hook per unload
    };
} // namespace Amaranth
